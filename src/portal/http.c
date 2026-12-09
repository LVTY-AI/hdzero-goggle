#include "http.h"

#include <stdarg.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_METHOD 16

static int has_terminator(const char *buf, size_t len) {
    for (size_t i = 0; i + 4 <= len; i++) {
        if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n')
            return 1;
    }
    return 0;
}

static int is_upper(char c) { return c >= 'A' && c <= 'Z'; }

// Parses the request line: method [A-Z]+, one space, path from '/' to '?', space or a
// control char. Returns 1 with the method length and path span, or 0 with *err set
// to HTTP_INCOMPLETE or HTTP_BAD.
static int request_line(const char *buf, size_t len, size_t *mlen_out, size_t *ps_out,
                        size_t *plen_out, http_route_t *err) {
    int complete = has_terminator(buf, len);
    if (!complete && len > HTTP_MAX_HEADER) {
        *err = HTTP_BAD;
        return 0;
    }

    // Method token: [A-Z]+ followed by a space.
    size_t i = 0;
    while (i < len && i < MAX_METHOD && is_upper(buf[i]))
        i++;
    if (i == 0) {
        *err = len == 0 ? HTTP_INCOMPLETE : HTTP_BAD;
        return 0;
    }
    if (i == len) {
        *err = complete ? HTTP_BAD : HTTP_INCOMPLETE;
        return 0;
    }
    if (buf[i] != ' ') {
        *err = HTTP_BAD;
        return 0;
    }
    size_t mlen = i;
    i++; // space

    if (i == len) {
        *err = complete ? HTTP_BAD : HTTP_INCOMPLETE;
        return 0;
    }
    if (buf[i] != '/') {
        *err = HTTP_BAD;
        return 0;
    }

    // Path runs to '?', space, or any control char / end of data.
    size_t ps = i;
    while (i < len && buf[i] != '?' && buf[i] != ' ' && (unsigned char)buf[i] > 0x20)
        i++;
    if (!complete) {
        *err = HTTP_INCOMPLETE;
        return 0;
    }
    size_t plen = i - ps;
    *mlen_out = mlen;
    *ps_out = ps;
    *plen_out = plen;
    return 1;
}

const http_asset_t http_assets[] = {
    {"/recordings.css", "text/css; charset=utf-8"},
    {"/nav.css", "text/css; charset=utf-8"},
    {"/nav.js", "text/javascript; charset=utf-8"},
};
const size_t http_asset_count = sizeof http_assets / sizeof http_assets[0];
_Static_assert(sizeof http_assets / sizeof http_assets[0] == HTTP_ASSET_COUNT,
               "HTTP_ASSET_COUNT must match the table (and main.cpp g_asset_bytes)");

int http_asset_index(const char *buf, size_t len) {
    size_t mlen, ps, plen;
    http_route_t err;
    if (!request_line(buf, len, &mlen, &ps, &plen, &err))
        return -1;
    if (mlen != 3 || memcmp(buf, "GET", 3) != 0)
        return -1;
    for (size_t k = 0; k < http_asset_count; k++) {
        if (strlen(http_assets[k].path) == plen && memcmp(buf + ps, http_assets[k].path, plen) == 0)
            return (int)k;
    }
    return -1;
}

http_route_t http_route(const char *buf, size_t len) {
    size_t mlen, ps, plen;
    http_route_t err;
    if (!request_line(buf, len, &mlen, &ps, &plen, &err))
        return err;
    if (plen == 4 && memcmp(buf + ps, "/api", 4) == 0)
        return HTTP_API;
    if (plen > 4 && memcmp(buf + ps, "/api/", 5) == 0)
        return HTTP_API;
    if (mlen != 3 || memcmp(buf, "GET", 3) != 0)
        return HTTP_REDIRECT;
    if ((plen == 11 && memcmp(buf + ps, "/recordings", 11) == 0) ||
        (plen == 12 && memcmp(buf + ps, "/recordings/", 12) == 0))
        return HTTP_GALLERY;
    if (http_asset_index(buf, len) >= 0)
        return HTTP_STATIC;
    if (plen == 1)
        return HTTP_PAGE;
    if (plen == 5 && memcmp(buf + ps, "/live", 5) == 0)
        return HTTP_LIVE;
    return HTTP_REDIRECT;
}

size_t http_request_line_summary(const char *buf, size_t len, char *out, size_t cap) {
    if (cap == 0)
        return 0;
    size_t o = 0, i = 0;
    int in_path = 0;
    size_t plen = 0;
    while (i < len && o + 1 < cap) {
        unsigned char ch = (unsigned char)buf[i];
        if (ch == '\r' || ch == '\n')
            break;
        if (!in_path) {
            if (ch == ' ') {
                in_path = 1;
                out[o++] = ' ';
                i++;
                continue;
            }
        } else if (ch == '?' || ch == ' ' || plen >= 96) {
            break;
        } else {
            plen++;
        }
        out[o++] = (ch < 0x20 || ch >= 0x7f) ? '?' : (char)ch;
        i++;
    }
    out[o] = 0;
    return o;
}

// Formats into a bounded scratch buffer, then copies to out; no NUL needed in out.
static int write_fmt(char *out, size_t cap, const char *fmt, ...) {
    char tmp[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= sizeof tmp || (size_t)n > cap)
        return -1;
    memcpy(out, tmp, (size_t)n);
    return n;
}

static int safe_token(const char *s, size_t max) {
    if (!s)
        return 0;
    size_t n = 0;
    for (; s[n]; n++) {
        if (n >= max || (unsigned char)s[n] <= 0x20 || (unsigned char)s[n] >= 0x7f)
            return 0;
    }
    return n > 0;
}

int http_write_redirect(char *out, size_t cap, const char *ip) {
    if (!safe_token(ip, 64))
        return -1;
    return write_fmt(out, cap,
                     "HTTP/1.1 302 Found\r\nLocation: http://%s/\r\nCache-Control: no-store\r\n"
                     "Content-Length: 0\r\nConnection: close\r\n\r\n",
                     ip);
}

int http_write_not_found(char *out, size_t cap) {
    return write_fmt(out, cap,
                     "HTTP/1.1 404 Not Found\r\nCache-Control: no-store\r\n"
                     "Content-Length: 0\r\nConnection: close\r\n\r\n");
}

int http_write_page_head(char *out, size_t cap, size_t body_len) {
    return write_fmt(out, cap,
                     "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nCache-Control: no-store\r\n"
                     "Content-Length: %zu\r\nConnection: close\r\n\r\n",
                     body_len);
}

int http_write_live_head(char *out, size_t cap, const char *codec) {
    if (!safe_token(codec, 64))
        return -1;
    return write_fmt(out, cap,
                     "HTTP/1.1 200 OK\r\nContent-Type: video/mp4\r\nCache-Control: no-store\r\n"
                     "X-Codec: %s\r\nConnection: close\r\n\r\n",
                     codec);
}

static char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

static int name_is(const char *n, size_t nlen, const char *want) {
    size_t wl = strlen(want);
    if (nlen != wl)
        return 0;
    for (size_t i = 0; i < nlen; i++)
        if (lower(n[i]) != want[i])
            return 0;
    return 1;
}

// Copies v[0..vlen) into dst; leaves "" if it does not fit.
static void set_field(char *dst, size_t cap, const char *v, size_t vlen) {
    if (vlen >= cap) {
        dst[0] = 0;
        return;
    }
    memcpy(dst, v, vlen);
    dst[vlen] = 0;
}

int http_parse_request(const char *buf, size_t len, http_req_t *req) {
    memset(req, 0, sizeof *req);
    req->content_length = -1;

    size_t hl = 0;
    for (size_t i = 0; i + 4 <= len; i++) {
        if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n') {
            hl = i + 4;
            break;
        }
    }
    if (!hl)
        return len > HTTP_MAX_HEADER ? -1 : 1;
    if (hl > HTTP_MAX_HEADER)
        return -1;
    req->header_len = hl;

    // Request line: METHOD SP /path[?query] SP ...
    size_t i = 0;
    while (i < hl && i < MAX_METHOD && is_upper(buf[i]))
        i++;
    if (i == 0 || i >= hl || buf[i] != ' ')
        return -1;
    if (i == 3 && memcmp(buf, "GET", 3) == 0)
        req->method = HTTP_GET;
    else if (i == 4 && memcmp(buf, "HEAD", 4) == 0)
        req->method = HTTP_HEAD;
    else if (i == 4 && memcmp(buf, "POST", 4) == 0)
        req->method = HTTP_POST;
    else if (i == 6 && memcmp(buf, "DELETE", 6) == 0)
        req->method = HTTP_DELETE;
    else
        req->method = HTTP_OTHER;
    i++;
    if (i >= hl || buf[i] != '/')
        return -1;
    size_t ps = i;
    while (i < hl && buf[i] != '?' && (unsigned char)buf[i] > 0x20)
        i++;
    if (i - ps >= sizeof req->path)
        return -1;
    memcpy(req->path, buf + ps, i - ps);
    req->path[i - ps] = 0;
    if (i < hl && buf[i] == '?') {
        size_t qs = ++i;
        while (i < hl && (unsigned char)buf[i] > 0x20)
            i++;
        set_field(req->query, sizeof req->query, buf + qs, i - qs);
    }
    if (i >= hl || buf[i] != ' ')
        return -1;
    while (i < hl && buf[i] != '\n')
        i++;
    if (i >= hl || buf[i - 1] != '\r')
        return -1;
    i++; // past the request line's LF

    // Header lines up to the blank line (the last 2 bytes of the header).
    while (i + 2 < hl) {
        size_t ls = i, le = i;
        while (le + 1 < hl && !(buf[le] == '\r' && buf[le + 1] == '\n'))
            le++;
        if (le + 1 >= hl)
            return -1;
        size_t colon = ls;
        while (colon < le && buf[colon] != ':')
            colon++;
        if (colon == le || colon == ls)
            return -1;
        size_t vs = colon + 1, ve = le;
        while (vs < ve && (buf[vs] == ' ' || buf[vs] == '\t'))
            vs++;
        while (ve > vs && (buf[ve - 1] == ' ' || buf[ve - 1] == '\t'))
            ve--;
        const char *n = buf + ls, *v = buf + vs;
        size_t nl = colon - ls, vl = ve - vs;

        if (name_is(n, nl, "range"))
            set_field(req->range, sizeof req->range, v, vl);
        else if (name_is(n, nl, "cookie"))
            set_field(req->cookie, sizeof req->cookie, v, vl);
        else if (name_is(n, nl, "authorization"))
            set_field(req->authorization, sizeof req->authorization, v, vl);
        else if (name_is(n, nl, "x-hdz"))
            req->x_hdz = (vl == 1 && v[0] == '1');
        else if (name_is(n, nl, "content-length")) {
            long cl = 0;
            int ok = vl > 0;
            for (size_t k = 0; k < vl && ok; k++) {
                int d = v[k] - '0';
                if (d < 0 || d > 9 || cl > (LONG_MAX / 2 - d) / 10)
                    ok = 0;
                else
                    cl = cl * 10 + d;
            }
            req->content_length = ok ? cl : -2;
        }
        i = le + 2;
    }
    return 0;
}

// Parses a non-empty all-digit string [s, s+n) into *out; 0 on failure.
static int parse_u64(const char *s, size_t n, uint64_t *out) {
    if (n == 0 || n > 19)
        return 0;
    uint64_t v = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9')
            return 0;
        v = v * 10 + (uint64_t)(s[i] - '0');
    }
    *out = v;
    return 1;
}

http_range_t http_parse_range(const char *value, uint64_t size, uint64_t *first, uint64_t *last) {
    if (!value || strncmp(value, "bytes=", 6) != 0)
        return HTTP_RANGE_NONE;
    const char *s = value + 6;
    const char *dash = strchr(s, '-');
    if (!dash)
        return HTTP_RANGE_NONE;
    size_t al = (size_t)(dash - s), bl = strlen(dash + 1);
    uint64_t a, b;
    if (al == 0) { // suffix: -n
        if (!parse_u64(dash + 1, bl, &b))
            return HTTP_RANGE_NONE;
        if (b == 0 || size == 0)
            return HTTP_RANGE_UNSAT;
        *first = b >= size ? 0 : size - b;
        *last = size - 1;
        return HTTP_RANGE_OK;
    }
    if (!parse_u64(s, al, &a))
        return HTTP_RANGE_NONE;
    if (bl == 0) {
        b = UINT64_MAX;
    } else if (!parse_u64(dash + 1, bl, &b) || b < a) {
        return HTTP_RANGE_NONE;
    }
    if (a >= size)
        return HTTP_RANGE_UNSAT;
    *first = a;
    *last = b >= size ? size - 1 : b;
    return HTTP_RANGE_OK;
}

static const char *reason(int status) {
    switch (status) {
    case 200: return "OK";
    case 204: return "No Content";
    case 206: return "Partial Content";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 409: return "Conflict";
    case 413: return "Payload Too Large";
    case 416: return "Range Not Satisfiable";
    case 429: return "Too Many Requests";
    case 500: return "Internal Server Error";
    case 503: return "Service Unavailable";
    default: return "Unknown";
    }
}

int http_write_head(char *out, size_t cap, int status, const char *content_type,
                    long long content_length, const char *extra) {
    char tmp[1024];
    size_t n = 0;
    int w = snprintf(tmp, sizeof tmp, "HTTP/1.1 %d %s\r\n", status, reason(status));
    if (w < 0 || (size_t)w >= sizeof tmp)
        return -1;
    n = (size_t)w;
    if (content_type) {
        w = snprintf(tmp + n, sizeof tmp - n, "Content-Type: %s\r\n", content_type);
        if (w < 0 || (size_t)w >= sizeof tmp - n)
            return -1;
        n += (size_t)w;
    }
    if (content_length >= 0) {
        w = snprintf(tmp + n, sizeof tmp - n, "Content-Length: %lld\r\n", content_length);
        if (w < 0 || (size_t)w >= sizeof tmp - n)
            return -1;
        n += (size_t)w;
    }
    w = snprintf(tmp + n, sizeof tmp - n, "Cache-Control: no-store\r\n%sConnection: close\r\n\r\n",
                 extra ? extra : "");
    if (w < 0 || (size_t)w >= sizeof tmp - n)
        return -1;
    n += (size_t)w;
    if (n > cap)
        return -1;
    memcpy(out, tmp, n);
    return (int)n;
}

bool http_log_limit(http_log_limit_t *l, uint32_t now_ms, unsigned *dropped) {
    if (!l->started || (uint32_t)(now_ms - l->window_start) >= 1000u) {
        l->started = true;
        l->window_start = now_ms;
        l->count = 0;
    }
    if (l->count >= HTTP_LOG_LIMIT_PER_SEC) {
        l->suppressed++;
        return false;
    }
    l->count++;
    *dropped = l->suppressed;
    l->suppressed = 0;
    return true;
}
