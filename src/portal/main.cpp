// portal: live-view web server for the goggle's WiFi, plus captive portal in
// AP mode. With -i <ip> (AP mode) it also answers every DNS name with <ip> and
// redirects unknown paths there; without -i (client mode) it serves only the
// viewer and 404s everything else. Serves the viewer page and remuxes rtspLive's H.264 stream into fMP4 for
// /live viewers, plus the recordings gallery (GET /recordings) and its /api.
// Single-threaded on the live555 scheduler.
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <string>
#include <vector>

#include <BasicUsageEnvironment.hh>

#include "rtsp_source.hh"

extern "C" {
#include "api.h"
#include "auth.h"
#include "dns.h"
#include "fanout.h"
#include "fmp4.h"
#include "h264.h"
#include "http.h"
#include "minIni.h"
#include "page.h"
#include "pin.h"
#include "session.h"
}

#define CONF_FILE       "/data/confs/record.conf"
#define DEFAULT_PORT    8554
#define DEFAULT_NAME    "hdzero"
#define TICK_US         250000
#define MAX_CONNS       32
#define REQUEST_IDLE_MS 15000           // non-/live connections are dropped after this
#define MAX_AU_BYTES    (4 * 1024 * 1024)
#define FRAME_DURATION  3000            // 90 kHz ticks; initial / fallback frame duration
#define MAX_FRAME_DELTA 90000           // RTP timestamp step > 1 s is treated as a discontinuity
#define FILE_CHUNK      (32 * 1024)     // SD read size for file responses
#define DEFAULT_REC_DIR "/mnt/extsd/DCIM/100HDZRO"
#define DEFAULT_NOW_REC "/tmp/now_recording"

enum ConnState { CONN_READING, CONN_SENDING, CONN_LIVE };

struct Conn {
    int fd;
    ConnState state;
    // http_route returns BAD once an unterminated header exceeds HTTP_MAX_HEADER;
    // the rest holds an /api request body (at most API_MAX_BODY).
    char req[HTTP_MAX_HEADER + API_MAX_BODY + 1];
    size_t req_len;
    char head[1024];
    size_t head_len, head_off;
    bool head_pending; // live viewer waiting for the first init (codec unknown yet)
    const uint8_t *body; // static page data, or api body when body_owned
    bool body_owned;     // free(body) on close
    size_t body_len, body_off;
    int file_fd;         // >= 0: stream file_left more bytes from here after body
    uint64_t file_left;
    uint8_t *chunk;      // FILE_CHUNK buffer, file responses only
    size_t chunk_len, chunk_off;
    bool want_write;
    uint32_t since_ms;
};

static UsageEnvironment *g_env;
static char g_ip_str[INET_ADDRSTRLEN];
static uint32_t g_ip; // network byte order
static bool g_captive; // -i given: DNS hijack + redirects (AP mode)
static http_log_limit_t g_404_log; // client-mode 404 log lines, capped per second
static std::string g_url;
static Conn *g_conns[MAX_CONNS];
static fanout_t *g_fanout;
static session_t g_session;
static RtspSource *g_rtsp;
static api_ctx_t g_api;

// Stream state
static std::vector<uint8_t> g_sps, g_pps;           // latest seen
static std::vector<uint8_t> g_init_sps, g_init_pps; // used for the current init segment
static char g_codec[16]; // from the current init's SPS
static bool g_have_init; // fanout has an init segment
static std::vector<uint8_t> g_au;
static std::vector<size_t> g_au_nal_end; // end offset of each NAL in g_au
static uint32_t g_au_rtp;  // RTP timestamp of the AU being assembled
static bool g_have_base;   // g_prev_rtp / g_last_dt / g_last_dur valid for this session
static uint32_t g_prev_rtp; // RTP timestamp of the last pushed AU
static uint64_t g_last_dt;
static uint32_t g_last_dur;
static uint32_t g_seq;
static std::vector<uint8_t> g_frag;

static uint32_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static bool set_nonblock(int fd) {
    int fl = fcntl(fd, F_GETFL, 0);
    return fl >= 0 && fcntl(fd, F_SETFL, fl | O_NONBLOCK) == 0 && fcntl(fd, F_SETFD, FD_CLOEXEC) == 0;
}

// ---------------------------------------------------------------- HTTP

static void conn_io(void *cd, int mask);

static void conn_interest(Conn *c, bool want_write) {
    int set = SOCKET_EXCEPTION;
    if (c->state != CONN_SENDING)
        set |= SOCKET_READABLE;
    if (want_write)
        set |= SOCKET_WRITABLE;
    c->want_write = want_write;
    g_env->taskScheduler().setBackgroundHandling(c->fd, set, conn_io, c);
}

static void conn_close(Conn *c) {
    g_env->taskScheduler().disableBackgroundHandling(c->fd);
    if (c->state == CONN_LIVE)
        fanout_remove(g_fanout, c->fd);
    close(c->fd);
    if (c->body_owned)
        free((void *)c->body);
    if (c->file_fd >= 0)
        close(c->file_fd);
    free(c->chunk);
    for (int i = 0; i < MAX_CONNS; i++)
        if (g_conns[i] == c)
            g_conns[i] = NULL;
    delete c;
}

// Sends as much as the socket takes. Returns bytes sent (0 = would block), -1 on error.
static ssize_t send_some(int fd, const void *buf, size_t len) {
    for (;;) {
        ssize_t n = send(fd, buf, len, MSG_NOSIGNAL);
        if (n >= 0)
            return n;
        if (errno == EINTR)
            continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK)
            return 0;
        return -1;
    }
}

// Throttle hook for file downloads: how many bytes c may read from the SD now
// (spec: cap here if downloads starve /live). 0 = not now: the download pauses
// until tick() re-arms it. Currently unlimited.
static size_t download_budget(Conn *c, size_t want) {
    return want;
}

// Socket progress keeps a request connection alive past REQUEST_IDLE_MS.
static ssize_t send_progress(Conn *c, const void *buf, size_t len) {
    ssize_t n = send_some(c->fd, buf, len);
    if (n > 0 && c->state != CONN_LIVE)
        c->since_ms = now_ms();
    return n;
}

// Writes pending head/body (and fanout data for live). Returns false if the
// connection was closed.
static bool conn_flush(Conn *c) {
    if (c->head_pending)
        return true; // nothing may be sent before the live head
    while (c->head_off < c->head_len) {
        ssize_t n = send_progress(c, c->head + c->head_off, c->head_len - c->head_off);
        if (n < 0) {
            conn_close(c);
            return false;
        }
        if (n == 0) {
            conn_interest(c, true);
            return true;
        }
        c->head_off += n;
    }

    if (c->state == CONN_SENDING) {
        while (c->body_off < c->body_len) {
            ssize_t n = send_progress(c, c->body + c->body_off, c->body_len - c->body_off);
            if (n < 0) {
                conn_close(c);
                return false;
            }
            if (n == 0) {
                conn_interest(c, true);
                return true;
            }
            c->body_off += n;
        }
        // At most one SD read per callback, so the scheduler round-robins
        // downloads with /live viewers, RTSP ingest and DNS.
        bool did_read = false;
        while (c->file_fd >= 0 && (c->file_left > 0 || c->chunk_off < c->chunk_len)) {
            if (c->chunk_off == c->chunk_len) {
                if (did_read) {
                    if (!c->want_write)
                        conn_interest(c, true);
                    return true; // yield; continue on the next writable callback
                }
                if (c->chunk == NULL && (c->chunk = (uint8_t *)malloc(FILE_CHUNK)) == NULL) {
                    conn_close(c);
                    return false;
                }
                size_t want = c->file_left < FILE_CHUNK ? (size_t)c->file_left : FILE_CHUNK;
                want = download_budget(c, want);
                if (want == 0) {
                    if (c->want_write)
                        conn_interest(c, false); // paused; tick() re-arms
                    return true;
                }
                ssize_t r;
                do
                    r = read(c->file_fd, c->chunk, want); // bounded, blocking SD read
                while (r < 0 && errno == EINTR);
                if (r <= 0) {
                    printf("http: download %d ended early (%s)\n", c->fd,
                           r < 0 ? strerror(errno) : "file shorter than expected");
                    conn_close(c);
                    return false;
                }
                did_read = true;
                c->chunk_len = (size_t)r;
                c->chunk_off = 0;
                c->file_left -= (uint64_t)r;
            }
            ssize_t n = send_progress(c, c->chunk + c->chunk_off, c->chunk_len - c->chunk_off);
            if (n < 0) {
                conn_close(c);
                return false;
            }
            if (n == 0) {
                if (!c->want_write)
                    conn_interest(c, true);
                return true;
            }
            c->chunk_off += (size_t)n;
        }
        conn_close(c); // response complete (Connection: close)
        return false;
    }

    // CONN_LIVE
    for (;;) {
        if (fanout_should_close(g_fanout, c->fd)) {
            conn_close(c);
            return false;
        }
        const uint8_t *data;
        size_t len = fanout_peek(g_fanout, c->fd, &data);
        if (len == 0) {
            if (c->want_write)
                conn_interest(c, false);
            return true;
        }
        ssize_t n = send_some(c->fd, data, len); // live: no idle refresh needed
        if (n < 0) {
            conn_close(c);
            return false;
        }
        if (n == 0) {
            if (!c->want_write)
                conn_interest(c, true);
            return true;
        }
        fanout_consume(g_fanout, c->fd, (size_t)n);
    }
}

// Queues a JSON error reply generated by the event loop itself (not the api).
// Replaces any queued body. Returns the head length or -1.
static int write_error(Conn *c, int status, const char *code) {
    if (c->body_owned)
        free((void *)c->body);
    c->body = NULL;
    c->body_len = 0;
    c->body_owned = false;
    char *body = (char *)malloc(64);
    if (body == NULL)
        return -1;
    int bl = snprintf(body, 64, "{\"error\":\"%s\"}", code);
    c->body = (const uint8_t *)body;
    c->body_owned = true;
    if (bl < 0 || bl >= 64)
        return -1;
    c->body_len = (size_t)bl;
    return http_write_head(c->head, sizeof(c->head), status, "application/json", bl, "");
}

// /api request: wait for the full body, run the api, queue its response.
// Returns the head length, -1 to close, or -2 to keep reading.
static int conn_api(Conn *c) {
    http_req_t req;
    int pr = http_parse_request(c->req, c->req_len, &req);
    if (pr == 1)
        return -2;
    // header_len bound keeps header + capped body inside c->req.
    if (pr < 0 || req.content_length == -2 || req.header_len > HTTP_MAX_HEADER + 1)
        return write_error(c, 400, "bad_request");
    if (req.content_length > API_MAX_BODY)
        return write_error(c, 413, "too_large");
    size_t blen = req.content_length > 0 ? (size_t)req.content_length : 0;
    if (c->req_len < req.header_len + blen)
        return -2; // fits: header_len + blen <= sizeof(c->req)

    api_resp_t resp;
    api_handle(&g_api, &req, c->req + req.header_len, blen, now_ms(), &resp);
    int n = api_write_head(&resp, c->head, sizeof(c->head));
    if (n < 0) {
        api_resp_free(&resp);
        return write_error(c, 500, "io");
    }
    if (resp.body != NULL) {
        c->body = (const uint8_t *)resp.body;
        c->body_len = resp.body_len;
        c->body_owned = true;
        resp.body = NULL; // ownership moved to c
        resp.body_len = 0;
    }
    if (resp.fd >= 0 && !resp.head_only && resp.file_len > 0) {
        if (lseek(resp.fd, (off_t)resp.file_off, SEEK_SET) == (off_t)-1) {
            api_resp_free(&resp);
            return write_error(c, 500, "io"); // nothing sent yet
        }
        c->file_fd = resp.fd;
        c->file_left = resp.file_len;
        resp.fd = -1; // ownership moved to c
    }
    api_resp_free(&resp);
    return n;
}

// Embedded bytes for each http_assets entry, in the same order.
static const struct {
    const unsigned char *data;
    const unsigned int *len;
} g_asset_bytes[] = {
    {portal_gallery_css, &portal_gallery_css_len}, // /recordings.css
    {portal_nav_css, &portal_nav_css_len},         // /nav.css
    {portal_nav_js, &portal_nav_js_len},           // /nav.js
};
static_assert(sizeof g_asset_bytes / sizeof g_asset_bytes[0] == HTTP_ASSET_COUNT,
              "one entry per http_assets row");

// Returns false if the connection was closed.
static bool conn_route(Conn *c) {
    http_route_t r = http_route(c->req, c->req_len);
    if (r == HTTP_INCOMPLETE && c->req_len == sizeof(c->req))
        r = HTTP_BAD;
    int n;
    switch (r) {
    case HTTP_INCOMPLETE:
        return true;
    case HTTP_BAD:
        conn_close(c);
        return false;
    case HTTP_PAGE:
        n = http_write_page_head(c->head, sizeof(c->head), portal_page_html_len);
        c->body = portal_page_html;
        c->body_len = portal_page_html_len;
        c->state = CONN_SENDING;
        break;
    case HTTP_GALLERY:
        n = http_write_page_head(c->head, sizeof(c->head), portal_gallery_html_len);
        c->body = portal_gallery_html;
        c->body_len = portal_gallery_html_len;
        c->state = CONN_SENDING;
        break;
    case HTTP_STATIC: {
        int a = http_asset_index(c->req, c->req_len);
        if (a < 0) { // unreachable: http_route said STATIC
            conn_close(c);
            return false;
        }
        n = http_write_head(c->head, sizeof(c->head), 200, http_assets[a].content_type,
                            (long long)*g_asset_bytes[a].len, "");
        c->body = g_asset_bytes[a].data;
        c->body_len = *g_asset_bytes[a].len;
        c->state = CONN_SENDING;
        break;
    }
    case HTTP_API:
        n = conn_api(c);
        if (n == -2) {
            if (c->req_len == sizeof(c->req)) { // unreachable: header and body capped in conn_api
                conn_close(c);
                return false;
            }
            return true;
        }
        c->state = CONN_SENDING;
        break;
    case HTTP_REDIRECT:
        if (!g_captive) {
            unsigned dropped;
            if (http_log_limit(&g_404_log, now_ms(), &dropped)) {
                char sum[128];
                http_request_line_summary(c->req, c->req_len, sum, sizeof sum);
                if (dropped > 0)
                    printf("http: 404 %s (+%u suppressed)\n", sum, dropped);
                else
                    printf("http: 404 %s\n", sum);
                fflush(stdout);
            }
        }
        n = g_captive ? http_write_redirect(c->head, sizeof(c->head), g_ip_str)
                      : http_write_not_found(c->head, sizeof(c->head));
        c->state = CONN_SENDING;
        break;
    case HTTP_LIVE:
        if (!fanout_add(g_fanout, c->fd)) {
            printf("http: refusing viewer, %d connected\n", fanout_count(g_fanout));
            conn_close(c);
            return false;
        }
        c->state = CONN_LIVE;
        printf("http: viewer %d connected (%d total)\n", c->fd, fanout_count(g_fanout));
        if (!g_have_init) {
            // Counted as a viewer (so the RTSP session opens), but the head
            // carries the codec, so it waits for the first init segment.
            c->head_pending = true;
            return true;
        }
        n = http_write_live_head(c->head, sizeof(c->head), g_codec);
        break;
    default:
        conn_close(c);
        return false;
    }
    if (n < 0) {
        conn_close(c);
        return false;
    }
    c->head_len = (size_t)n;
    c->head_off = 0;
    if (c->state == CONN_SENDING)
        conn_interest(c, false); // stop read interest while responding
    return conn_flush(c);
}

// Returns false if the connection was closed.
static bool conn_read(Conn *c) {
    for (;;) {
        char tmp[1024];
        char *dst = tmp;
        size_t cap = sizeof(tmp);
        if (c->state == CONN_READING) {
            dst = c->req + c->req_len;
            cap = sizeof(c->req) - c->req_len;
            if (cap == 0)
                break;
        }
        ssize_t n = recv(c->fd, dst, cap, 0);
        if (n == 0) {
            if (c->state == CONN_LIVE)
                printf("http: viewer %d left\n", c->fd);
            conn_close(c);
            return false;
        }
        if (n < 0) {
            if (errno == EINTR)
                continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                break;
            conn_close(c);
            return false;
        }
        if (c->state == CONN_READING)
            c->req_len += (size_t)n;
        // CONN_LIVE: request body / pipelined bytes are ignored
    }
    if (c->state == CONN_READING)
        return conn_route(c);
    return true;
}

static void conn_io(void *cd, int mask) {
    Conn *c = (Conn *)cd;
    if (mask & SOCKET_EXCEPTION) {
        conn_close(c);
        return;
    }
    if ((mask & SOCKET_READABLE) && !conn_read(c))
        return;
    if ((mask & SOCKET_WRITABLE) && c->state != CONN_READING)
        conn_flush(c);
}

static void http_accept(void *cd, int) {
    int lfd = (int)(intptr_t)cd;
    for (;;) {
        int fd = accept(lfd, NULL, NULL);
        if (fd < 0) {
            if (errno == EINTR || errno == ECONNABORTED)
                continue;
            if (errno != EAGAIN && errno != EWOULDBLOCK)
                printf("http: accept: %s\n", strerror(errno));
            return;
        }
        int slot = -1;
        for (int i = 0; i < MAX_CONNS && slot < 0; i++)
            if (g_conns[i] == NULL)
                slot = i;
        if (slot < 0 || !set_nonblock(fd)) {
            close(fd);
            continue;
        }
        Conn *c = new Conn();
        c->fd = fd;
        c->file_fd = -1;
        c->state = CONN_READING;
        c->since_ms = now_ms();
        g_conns[slot] = c;
        conn_interest(c, false);
    }
}

// Close viewers fanout dropped; give waiting viewers their head once an init
// exists; arm write interest for those with data to send.
static void viewers_kick(void) {
    for (int i = 0; i < MAX_CONNS; i++) {
        Conn *c = g_conns[i];
        if (c == NULL || c->state != CONN_LIVE)
            continue;
        if (fanout_should_close(g_fanout, c->fd)) {
            printf("http: closing viewer %d (new stream format or too slow)\n", c->fd);
            conn_close(c);
            continue;
        }
        if (c->head_pending) {
            if (!g_have_init)
                continue;
            int n = http_write_live_head(c->head, sizeof(c->head), g_codec);
            if (n < 0) {
                conn_close(c);
                continue;
            }
            c->head_len = (size_t)n;
            c->head_off = 0;
            c->head_pending = false;
            conn_interest(c, true);
            continue;
        }
        const uint8_t *data;
        if (!c->want_write && fanout_peek(g_fanout, c->fd, &data) > 0)
            conn_interest(c, true);
    }
}

// ---------------------------------------------------------------- DNS

static void dns_io(void *cd, int) {
    int fd = (int)(intptr_t)cd;
    for (;;) {
        uint8_t q[1500], out[1500];
        struct sockaddr_in from;
        socklen_t fl = sizeof(from);
        ssize_t n = recvfrom(fd, q, sizeof(q), 0, (struct sockaddr *)&from, &fl);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return; // EAGAIN or transient error
        }
        int r = dns_build_reply(q, (size_t)n, g_ip, out, sizeof(out));
        if (r > 0)
            sendto(fd, out, (size_t)r, MSG_NOSIGNAL, (struct sockaddr *)&from, fl);
    }
}

// ---------------------------------------------------------------- stream

static void au_reset(void) {
    g_au.clear();
    g_au_nal_end.clear();
}

static void stream_reset(void) {
    au_reset();
    g_have_base = false;
    g_sps.clear();
    g_pps.clear();
    // New viewers must wait for the next session's real SPS instead of being
    // served the previous session's codec string. The fanout keeps its old init
    // bytes; an identical re-set keeps clients, a different one closes them.
    g_have_init = false;
    g_init_sps.clear();
    g_init_pps.clear();
}

// Makes sure the fanout init matches this session's SPS/PPS. False = drop AUs.
// SPS/PPS are cleared per session, so nothing is pushed until the new session
// has delivered both; an unchanged init keeps existing viewers open.
static bool ensure_init(void) {
    if (g_sps.empty() || g_pps.empty())
        return false;
    if (g_have_init && g_sps == g_init_sps && g_pps == g_init_pps)
        return true;
    h264_sps_info_t info;
    if (h264_parse_sps(g_sps.data(), g_sps.size(), &info) != 0) {
        printf("stream: unparsable SPS (%zu bytes)\n", g_sps.size());
        g_sps.clear();
        return false;
    }
    uint8_t init[1024];
    int n = fmp4_write_init(init, sizeof(init), g_sps.data(), g_sps.size(), g_pps.data(), g_pps.size(),
                            info.width, info.height);
    if (n <= 0) {
        printf("stream: init segment failed\n");
        g_sps.clear();
        return false;
    }
    fanout_set_init(g_fanout, init, (size_t)n);
    g_init_sps = g_sps;
    g_init_pps = g_pps;
    g_have_init = true;
    snprintf(g_codec, sizeof(g_codec), "%s", info.codec);
    printf("stream: %dx%d %s\n", info.width, info.height, info.codec);
    viewers_kick();
    return true;
}

static void au_close(void) {
    if (g_au_nal_end.empty())
        return;
    if (!ensure_init()) {
        au_reset();
        return;
    }
    std::vector<h264_nal_t> nals(g_au_nal_end.size());
    size_t start = 0;
    for (size_t i = 0; i < nals.size(); i++) {
        nals[i].data = g_au.data() + start;
        nals[i].len = g_au_nal_end[i] - start;
        start = g_au_nal_end[i];
    }

    // decode time: accumulated RTP timestamp deltas (90 kHz) since the first
    // AU of this session. A step <= 0 or > 1 s (discontinuity) reuses the
    // previous frame duration. The sample duration is the last step.
    uint64_t dt = 0;
    uint32_t dur = FRAME_DURATION;
    if (g_have_base) {
        int32_t delta = (int32_t)(g_au_rtp - g_prev_rtp);
        dur = (delta > 0 && delta <= MAX_FRAME_DELTA) ? (uint32_t)delta : g_last_dur;
        dt = g_last_dt + dur;
    }

    size_t cap = g_au.size() + 4 * nals.size() + 512;
    if (g_frag.size() < cap)
        g_frag.resize(cap);
    int n = fmp4_write_fragment(g_frag.data(), g_frag.size(), g_seq + 1, dt, dur, nals.data(), nals.size());
    if (n > 0) {
        g_have_base = true;
        g_prev_rtp = g_au_rtp;
        g_last_dt = dt;
        g_last_dur = dur;
        g_seq++;
        fanout_push(g_fanout, g_frag.data(), (size_t)n, fmp4_is_keyframe(nals.data(), nals.size()));
        viewers_kick();
    }
    au_reset();
}

static void on_nal(void *, const uint8_t *nal, size_t len, uint32_t rtp_ts, bool marker) {
    int type = nal[0] & 0x1f;
    if (type == 7 || type == 8) {
        (type == 7 ? g_sps : g_pps).assign(nal, nal + len);
        return;
    }
    if (!g_au_nal_end.empty() && rtp_ts != g_au_rtp) // AU boundary: RTP timestamp change or marker
        au_close();
    if (g_sps.empty() || g_pps.empty()) // no fragments before SPS+PPS are known
        return;
    if (g_au.size() + len > MAX_AU_BYTES) {
        printf("stream: access unit too large, dropped\n");
        au_reset();
        return;
    }
    g_au_rtp = rtp_ts;
    g_au.insert(g_au.end(), nal, nal + len);
    g_au_nal_end.push_back(g_au.size());
    if (marker)
        au_close();
}

static void rtsp_drop(void) {
    RtspSource::close(g_rtsp);
    g_rtsp = NULL;
    stream_reset();
}

// The next session restarts decode time at 0 and needs a fresh keyframe, which
// a connected MSE viewer cannot follow; close live viewers so the page
// reconnects with a clean timeline (it shows "Waiting for video" meanwhile).
static void on_lost(void *) {
    rtsp_drop();
    session_lost(&g_session, now_ms());
    for (int i = 0; i < MAX_CONNS; i++)
        if (g_conns[i] != NULL && g_conns[i]->state == CONN_LIVE)
            conn_close(g_conns[i]);
}

// ---------------------------------------------------------------- tick

static void tick(void *) {
    uint32_t now = now_ms();
    switch (session_update(&g_session, fanout_count(g_fanout), now)) {
    case SESSION_CONNECT: {
        RtspSourceCallbacks cb = {on_nal, on_lost, NULL};
        stream_reset();
        g_rtsp = RtspSource::open(*g_env, g_url.c_str(), cb);
        if (g_rtsp == NULL)
            session_lost(&g_session, now);
        break;
    }
    case SESSION_DISCONNECT:
        printf("rtsp: no viewers, closing\n");
        rtsp_drop();
        break;
    default:
        break;
    }

    for (int i = 0; i < MAX_CONNS; i++) {
        Conn *c = g_conns[i];
        if (c == NULL || c->state == CONN_LIVE)
            continue;
        if (now - c->since_ms > REQUEST_IDLE_MS)
            conn_close(c);
        else if (c->state == CONN_SENDING && c->file_fd >= 0 && !c->want_write)
            conn_interest(c, true); // resume a download paused by download_budget()
    }
    g_env->taskScheduler().scheduleDelayedTask(TICK_US, tick, NULL);
}

// ---------------------------------------------------------------- setup

static int listen_socket(int type, uint16_t port) {
    int fd = socket(AF_INET, type, 0);
    if (fd < 0)
        return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, (struct sockaddr *)&a, sizeof(a)) < 0 || !set_nonblock(fd) ||
        (type == SOCK_STREAM && listen(fd, 16) < 0)) {
        int e = errno;
        close(fd);
        errno = e;
        return -1;
    }
    return fd;
}

static void usage(const char *argv0) {
    fprintf(stderr, "usage: %s [-i <goggle-ipv4>]   (-i enables the captive portal)\n", argv0);
    exit(2);
}

int main(int argc, char *argv[]) {
    int opt;
    const char *ip = NULL;
    while ((opt = getopt(argc, argv, "i:")) != -1) {
        if (opt == 'i')
            ip = optarg;
        else
            usage(argv[0]);
    }
    if (optind != argc)
        usage(argv[0]);
    if (ip != NULL) {
        struct in_addr addr;
        if (inet_pton(AF_INET, ip, &addr) != 1)
            usage(argv[0]);
        g_captive = true;
        g_ip = addr.s_addr;
        inet_ntop(AF_INET, &addr, g_ip_str, sizeof(g_ip_str));
    }

    setvbuf(stdout, NULL, _IOLBF, 0);
    signal(SIGPIPE, SIG_IGN);

    char name[64];
    long port = ini_getl("live", "port", DEFAULT_PORT, CONF_FILE);
    ini_gets("live", "name", DEFAULT_NAME, name, sizeof(name), CONF_FILE);
    if (port <= 0 || port > 65535)
        port = DEFAULT_PORT;
    if (name[0] == '\0')
        snprintf(name, sizeof(name), "%s", DEFAULT_NAME);
    g_url = "rtsp://127.0.0.1:" + std::to_string(port) + "/" + name;

    TaskScheduler *sched = BasicTaskScheduler::createNew();
    g_env = BasicUsageEnvironment::createNew(*sched);
    g_fanout = fanout_create(FANOUT_MAX_QUEUED);
    if (g_fanout == NULL) {
        printf("portal: out of memory\n");
        return 1;
    }
    session_init(&g_session);
    const char *rec_dir = getenv("HDZ_REC_DIR");
    const char *now_rec = getenv("HDZ_NOW_RECORDING");
    const char *setting_ini = getenv("HDZ_SETTING_INI");
    pin_init(setting_ini ? setting_ini : PIN_DEFAULT_INI);
    api_init(&g_api, auth_urandom, rec_dir ? rec_dir : DEFAULT_REC_DIR, now_rec ? now_rec : DEFAULT_NOW_REC,
             NULL);

    int dns = -1;
    if (g_captive) {
        dns = listen_socket(SOCK_DGRAM, 53);
        if (dns < 0) {
            printf("portal: dns :53: %s\n", strerror(errno));
            return 1;
        }
    }
    int http = listen_socket(SOCK_STREAM, 80);
    if (http < 0) {
        printf("portal: http :80: %s\n", strerror(errno));
        return 1;
    }
    if (dns >= 0)
        sched->turnOnBackgroundReadHandling(dns, dns_io, (void *)(intptr_t)dns);
    sched->turnOnBackgroundReadHandling(http, http_accept, (void *)(intptr_t)http);
    sched->scheduleDelayedTask(TICK_US, tick, NULL);

    if (g_captive)
        printf("portal: captive portal on, ip %s, source %s\n", g_ip_str, g_url.c_str());
    else
        printf("portal: web viewer only, source %s\n", g_url.c_str());
    g_env->taskScheduler().doEventLoop(); // does not return
    return 0;
}
