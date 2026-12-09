// Dev aid: host-side server for the portal pages. Blocking, one
// connection at a time. Serves GET / (index.html, no live feed), /recordings
// (recordings.html) and every http_assets file from src/portal/www
// (read per request, so page edits need no rebuild) and /api/* through
// api_handle; everything else 404. Env: HDZ_REC_DIR, HDZ_NOW_RECORDING.
//   make dev_server && HDZ_REC_DIR=/tmp/rec ./dev_server -p 8080
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "api.h"
#include "auth.h"
#include "http.h"
#include "pin.h"

#define WWW_DIR "../../src/portal/www"
#define REQ_CAP   (HTTP_MAX_HEADER + API_MAX_BODY + 1)

static char g_www[4096 + 64];

static uint32_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static int write_all(int fd, const void *buf, size_t len) {
    const char *p = buf;
    while (len > 0) {
        ssize_t n = send(fd, p, len, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

static void send_simple(int fd, int status, const char *type, const char *body, size_t len) {
    char head[1024];
    int n = http_write_head(head, sizeof head, status, type, (long long)len, "");
    if (n > 0 && write_all(fd, head, (size_t)n) == 0 && len > 0)
        write_all(fd, body, len);
}

static void send_error(int fd, int status, const char *code) {
    char body[64];
    int n = snprintf(body, sizeof body, "{\"error\":\"%s\"}", code);
    send_simple(fd, status, "application/json", body, (size_t)n);
}

// Read from disk on every request, so edits show up on reload.
static void serve_file(int fd, const char *path, const char *content_type) {
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        send_error(fd, 500, "io");
        return;
    }
    char *buf = NULL;
    size_t len = 0, cap = 0;
    for (;;) {
        if (len == cap) {
            cap = cap ? cap * 2 : 65536;
            char *nb = realloc(buf, cap);
            if (nb == NULL)
                break;
            buf = nb;
        }
        size_t n = fread(buf + len, 1, cap - len, f);
        if (n == 0)
            break;
        len += n;
    }
    fclose(f);
    send_simple(fd, 200, content_type, buf, len);
    free(buf);
}

// Serves <www>/<name>; name starts with '/'.
static void serve_www(int fd, const char *name, const char *content_type) {
    char path[sizeof g_www + 64];
    snprintf(path, sizeof path, "%s%s", g_www, name);
    serve_file(fd, path, content_type);
}

static void serve_api(int fd, api_ctx_t *api, const http_req_t *req, const char *body, size_t body_len) {
    api_resp_t resp;
    api_handle(api, req, body, body_len, now_ms(), &resp);
    char head[1024];
    int n = api_write_head(&resp, head, sizeof head);
    if (n < 0) {
        api_resp_free(&resp);
        send_error(fd, 500, "io");
        return;
    }
    if (write_all(fd, head, (size_t)n) < 0)
        goto out;
    if (resp.body_len > 0 && write_all(fd, resp.body, resp.body_len) < 0)
        goto out;
    if (resp.fd >= 0 && !resp.head_only) {
        if (lseek(resp.fd, (off_t)resp.file_off, SEEK_SET) < 0)
            goto out;
        uint64_t left = resp.file_len;
        char chunk[32 * 1024];
        while (left > 0) {
            size_t want = left < sizeof chunk ? (size_t)left : sizeof chunk;
            ssize_t r = read(resp.fd, chunk, want);
            if (r < 0 && errno == EINTR)
                continue;
            if (r <= 0 || write_all(fd, chunk, (size_t)r) < 0)
                break;
            left -= (uint64_t)r;
        }
    }
out:
    api_resp_free(&resp);
}

static void handle(int fd, api_ctx_t *api) {
    char req_buf[REQ_CAP];
    size_t len = 0;
    http_req_t req;
    http_route_t route;
    for (;;) {
        ssize_t n = recv(fd, req_buf + len, sizeof req_buf - len, 0);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return;
        len += (size_t)n;
        route = http_route(req_buf, len);
        if (route == HTTP_INCOMPLETE && len < sizeof req_buf)
            continue;
        if (route == HTTP_INCOMPLETE || route == HTTP_BAD)
            return;
        if (route != HTTP_API)
            break;
        int pr = http_parse_request(req_buf, len, &req);
        if (pr < 0) {
            send_error(fd, 400, "bad_request");
            return;
        }
        if (pr == 1)
            continue;
        if (req.content_length == -2) {
            send_error(fd, 400, "bad_request");
            return;
        }
        if (req.content_length > API_MAX_BODY) {
            send_error(fd, 413, "too_large");
            return;
        }
        size_t blen = req.content_length > 0 ? (size_t)req.content_length : 0;
        if (len >= req.header_len + blen) {
            serve_api(fd, api, &req, req_buf + req.header_len, blen);
            return;
        }
        if (len == sizeof req_buf)
            return;
    }
    if (route == HTTP_GALLERY)
        serve_www(fd, "/recordings.html", "text/html; charset=utf-8");
    else if (route == HTTP_PAGE)
        serve_www(fd, "/index.html", "text/html; charset=utf-8");
    else if (route == HTTP_STATIC) {
        int a = http_asset_index(req_buf, len);
        serve_www(fd, http_assets[a].path, http_assets[a].content_type);
    }
    else
        send_error(fd, 404, "not_found");
}

int main(int argc, char *argv[]) {
    int port = 8080, opt;
    while ((opt = getopt(argc, argv, "p:")) != -1) {
        if (opt == 'p')
            port = atoi(optarg);
        else {
            fprintf(stderr, "usage: %s [-p <port>]\n", argv[0]);
            return 2;
        }
    }
    signal(SIGPIPE, SIG_IGN);

    // Resolve the page relative to this binary's directory (test/portal).
    char self[4096];
    ssize_t sl = readlink("/proc/self/exe", self, sizeof self - 1);
    if (sl > 0) {
        self[sl] = 0;
        char *slash = strrchr(self, '/');
        if (slash)
            *slash = 0;
        snprintf(g_www, sizeof g_www, "%s/%s", self, WWW_DIR);
    } else {
        snprintf(g_www, sizeof g_www, "%s", WWW_DIR);
    }

    const char *rec_dir = getenv("HDZ_REC_DIR") ? getenv("HDZ_REC_DIR") : "/mnt/extsd/DCIM/100HDZRO";
    const char *now_rec = getenv("HDZ_NOW_RECORDING") ? getenv("HDZ_NOW_RECORDING") : "/tmp/now_recording";
    static api_ctx_t api;
    const char *setting_ini = getenv("HDZ_SETTING_INI");
    pin_init(setting_ini ? setting_ini : PIN_DEFAULT_INI);
    api_init(&api, auth_urandom, rec_dir, now_rec, NULL);

    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (lfd < 0 || bind(lfd, (struct sockaddr *)&a, sizeof a) < 0 || listen(lfd, 8) < 0) {
        perror("dev_server: listen");
        return 1;
    }
    printf("dev_server: http://127.0.0.1:%d/recordings  rec_dir=%s\n", port, rec_dir);
    fflush(stdout);
    for (;;) {
        int fd = accept(lfd, NULL, NULL);
        if (fd < 0)
            continue;
        handle(fd, &api);
        close(fd);
    }
}
