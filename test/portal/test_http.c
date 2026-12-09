#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "http.h"

#define CHECK(c) \
    do { \
        if (!(c)) { \
            fprintf(stderr, "CHECK failed %s:%d: %s\n", __FILE__, __LINE__, #c); \
            exit(1); \
        } \
    } while (0)

#define R(s) (s), (sizeof(s) - 1)

// Output must match exactly with cap == len, and fail with cap == len - 1.
static void check_writer(int n, const char *buf, const char *want, int (*retry)(char *, size_t, void *), void *arg) {
    size_t wl = strlen(want);
    CHECK(n == (int)wl);
    CHECK(memcmp(buf, want, wl) == 0);
    char tmp[512];
    CHECK(retry(tmp, wl, arg) == (int)wl);
    CHECK(retry(tmp, wl - 1, arg) == -1);
    CHECK(retry(tmp, 0, arg) == -1);
}

static int redir(char *o, size_t c, void *a) { return http_write_redirect(o, c, (const char *)a); }
static int page(char *o, size_t c, void *a) { return http_write_page_head(o, c, *(size_t *)a); }
static int live(char *o, size_t c, void *a) { return http_write_live_head(o, c, (const char *)a); }
static int notfound(char *o, size_t c, void *a) { (void)a; return http_write_not_found(o, c); }

int main(void) {
    CHECK(http_route("GET / HTTP/1.1\r\nHost: x\r\n", 25) == HTTP_INCOMPLETE);
    CHECK(http_route(R("GET / HTTP/1.1\r\nHost: a\r\n\r\n")) == HTTP_PAGE);
    CHECK(http_route(R("GET /live HTTP/1.1\r\n\r\n")) == HTTP_LIVE);
    CHECK(http_route(R("GET /live?t=5 HTTP/1.1\r\n\r\n")) == HTTP_LIVE);
    CHECK(http_route(R("GET /?x=1 HTTP/1.1\r\n\r\n")) == HTTP_PAGE);
    CHECK(http_route(R("GET /livex HTTP/1.1\r\n\r\n")) == HTTP_REDIRECT);
    CHECK(http_route(R("GET /generate_204 HTTP/1.1\r\n\r\n")) == HTTP_REDIRECT);
    CHECK(http_route(R("GET /hotspot-detect.html HTTP/1.0\r\n\r\n")) == HTTP_REDIRECT);
    CHECK(http_route(R("HEAD / HTTP/1.1\r\n\r\n")) == HTTP_REDIRECT);
    CHECK(http_route(R("POST /live HTTP/1.1\r\n\r\n")) == HTTP_REDIRECT);
    CHECK(http_route(R("\x16\x03\x01garbage\r\n\r\n")) == HTTP_BAD);
    CHECK(http_route(R("\x16\x03\x01garbage")) == HTTP_BAD);
    CHECK(http_route(R("get / HTTP/1.1\r\n\r\n")) == HTTP_BAD);
    CHECK(http_route(R("GET x HTTP/1.1\r\n\r\n")) == HTTP_BAD);
    CHECK(http_route(R("\r\n\r\n")) == HTTP_BAD);
    CHECK(http_route("", 0) == HTTP_INCOMPLETE);
    CHECK(http_route(R("GET /live")) == HTTP_INCOMPLETE);

    // Oversized header without terminator.
    char big[HTTP_MAX_HEADER + 1];
    memset(big, 'a', sizeof big);
    memcpy(big, "GET / ", 6);
    CHECK(http_route(big, HTTP_MAX_HEADER + 1) == HTTP_BAD);
    CHECK(http_route(big, HTTP_MAX_HEADER) == HTTP_INCOMPLETE);

    // Path with no space/terminator inside the header block.
    CHECK(http_route(R("GET /live\r\n\r\n")) == HTTP_LIVE);

    char out[512];
    int n;
    const char *ip = "192.168.2.122";
    n = http_write_redirect(out, sizeof out, ip);
    check_writer(n, out,
                 "HTTP/1.1 302 Found\r\nLocation: http://192.168.2.122/\r\nCache-Control: no-store\r\n"
                 "Content-Length: 0\r\nConnection: close\r\n\r\n",
                 redir, (void *)ip);

    size_t bl = 1234;
    n = http_write_page_head(out, sizeof out, bl);
    check_writer(n, out,
                 "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nCache-Control: no-store\r\n"
                 "Content-Length: 1234\r\nConnection: close\r\n\r\n",
                 page, &bl);

    const char *codec = "avc1.4d401f";
    n = http_write_live_head(out, sizeof out, codec);
    check_writer(n, out,
                 "HTTP/1.1 200 OK\r\nContent-Type: video/mp4\r\nCache-Control: no-store\r\n"
                 "X-Codec: avc1.4d401f\r\nConnection: close\r\n\r\n",
                 live, (void *)codec);

    // Web-only (client mode) answer for unknown paths.
    n = http_write_not_found(out, sizeof out);
    check_writer(n, out,
                 "HTTP/1.1 404 Not Found\r\nCache-Control: no-store\r\n"
                 "Content-Length: 0\r\nConnection: close\r\n\r\n",
                 notfound, NULL);

    // Absurdly long input is refused, not truncated.
    char longip[1000];
    memset(longip, '1', sizeof longip - 1);
    longip[sizeof longip - 1] = 0;
    CHECK(http_write_redirect(out, sizeof out, longip) == -1);

    // Routes added for the recordings gallery / API.
    CHECK(http_route(R("GET /recordings HTTP/1.1\r\n\r\n")) == HTTP_GALLERY);
    CHECK(http_route(R("GET /recordings?x HTTP/1.1\r\n\r\n")) == HTTP_GALLERY);
    CHECK(http_route(R("HEAD /recordings HTTP/1.1\r\n\r\n")) == HTTP_REDIRECT);
    CHECK(http_route(R("GET /recordingsx HTTP/1.1\r\n\r\n")) == HTTP_REDIRECT);
    CHECK(http_route(R("GET /recordings.css HTTP/1.1\r\n\r\n")) == HTTP_STATIC);
    CHECK(http_route(R("GET /recordings.css?v=2 HTTP/1.1\r\n\r\n")) == HTTP_STATIC);
    CHECK(http_route(R("HEAD /recordings.css HTTP/1.1\r\n\r\n")) == HTTP_REDIRECT);
    CHECK(http_route(R("GET /recordings.cssx HTTP/1.1\r\n\r\n")) == HTTP_REDIRECT);
    CHECK(http_route(R("DELETE /api/recordings/a.mp4 HTTP/1.1\r\n\r\n")) == HTTP_API);
    CHECK(http_route(R("POST /api/auth HTTP/1.1\r\n\r\n")) == HTTP_API);
    CHECK(http_route(R("GET /apix HTTP/1.1\r\n\r\n")) == HTTP_REDIRECT);
    CHECK(http_route(R("GET /recordings/ HTTP/1.1\r\n\r\n")) == HTTP_GALLERY);
    CHECK(http_route(R("GET /recordings/?x=1 HTTP/1.1\r\n\r\n")) == HTTP_GALLERY);
    CHECK(http_route(R("GET /recordings/x HTTP/1.1\r\n\r\n")) == HTTP_REDIRECT);
    CHECK(http_route(R("GET /recordings// HTTP/1.1\r\n\r\n")) == HTTP_REDIRECT);

    // Static asset table (nav bar files, gallery stylesheet).
    CHECK(http_route(R("GET /nav.css HTTP/1.1\r\n\r\n")) == HTTP_STATIC);
    CHECK(http_route(R("GET /nav.js?v=2 HTTP/1.1\r\n\r\n")) == HTTP_STATIC);
    CHECK(http_asset_index(R("GET /nav.js HTTP/1.1\r\n\r\n")) >= 0);
    CHECK(!strcmp(http_assets[http_asset_index(R("GET /nav.js HTTP/1.1\r\n\r\n"))].path, "/nav.js"));
    CHECK(!strcmp(http_assets[http_asset_index(R("GET /nav.js HTTP/1.1\r\n\r\n"))].content_type,
                  "text/javascript; charset=utf-8"));
    CHECK(!strcmp(http_assets[http_asset_index(R("GET /nav.css HTTP/1.1\r\n\r\n"))].content_type,
                  "text/css; charset=utf-8"));
    CHECK(!strcmp(http_assets[http_asset_index(R("GET /recordings.css HTTP/1.1\r\n\r\n"))].path,
                  "/recordings.css"));
    CHECK(http_asset_count == HTTP_ASSET_COUNT);
    for (size_t k = 0; k < http_asset_count; k++)
        CHECK(http_assets[k].path && http_assets[k].path[0] == '/' && http_assets[k].content_type);
    CHECK(http_route(R("GET /nav.jsx HTTP/1.1\r\n\r\n")) == HTTP_REDIRECT);
    CHECK(http_route(R("GET /nav.js/ HTTP/1.1\r\n\r\n")) == HTTP_REDIRECT);
    CHECK(http_route(R("GET /nav HTTP/1.1\r\n\r\n")) == HTTP_REDIRECT);
    CHECK(http_route(R("POST /nav.css HTTP/1.1\r\n\r\n")) == HTTP_REDIRECT);
    CHECK(http_asset_index(R("POST /nav.css HTTP/1.1\r\n\r\n")) == -1);
    CHECK(http_asset_index(R("GET /nav.c")) == -1);
    CHECK(http_asset_index(R("GET / HTTP/1.1\r\n\r\n")) == -1);

    // Request-line summary for the 404 log: "METHOD path", query cut, <=96 path chars.
    char sum[256];
    size_t sl;
    sl = http_request_line_summary(R("GET /foo/bar HTTP/1.1\r\nHost: x\r\n\r\n"), sum, sizeof sum);
    CHECK(sl == 12 && strcmp(sum, "GET /foo/bar") == 0);
    sl = http_request_line_summary(R("GET /foo?a=b&c=d HTTP/1.1\r\n\r\n"), sum, sizeof sum);
    CHECK(strcmp(sum, "GET /foo") == 0 && sl == 8);
    char lg[300];
    memcpy(lg, "GET /", 5);
    memset(lg + 5, 'a', 200);
    memcpy(lg + 205, " HTTP/1.1\r\n\r\n", 13);
    sl = http_request_line_summary(lg, 218, sum, sizeof sum);
    CHECK(sl == 4 + 96 && strlen(sum) == sl);
    CHECK(strncmp(sum, "GET /aaaa", 9) == 0 && sum[sl - 1] == 'a');
    sl = http_request_line_summary(R("GET /a\x01" "b\x7f" "c HTTP/1.1\r\n\r\n"), sum, sizeof sum);
    CHECK(strcmp(sum, "GET /a?b?c") == 0 && sl == 10);
    sl = http_request_line_summary(R("GET /tiny HTTP/1.1\r\n\r\n"), sum, 6);
    CHECK(sl == 5 && strcmp(sum, "GET /") == 0);
    CHECK(http_request_line_summary(R("x"), sum, 0) == 0);

    http_req_t q;
    const char *rq = "POST /api/auth?a=1 HTTP/1.1\r\nHost: x\r\ncontent-length: 14\r\n"
                     "Cookie: a=b; hdz_session=abc\r\nX-HDZ: 1\r\nRange: bytes=0-9\r\n"
                     "Authorization: Bearer tok\r\n\r\n{\"pin\":\"1234\"}";
    CHECK(http_parse_request(rq, strlen(rq), &q) == 0);
    CHECK(q.method == HTTP_POST && strcmp(q.path, "/api/auth") == 0 && strcmp(q.query, "a=1") == 0);
    CHECK(q.content_length == 14 && q.x_hdz);
    CHECK(strcmp(q.cookie, "a=b; hdz_session=abc") == 0);
    CHECK(strcmp(q.authorization, "Bearer tok") == 0 && strcmp(q.range, "bytes=0-9") == 0);
    CHECK(q.header_len == strlen(rq) - 14);
    CHECK(http_parse_request(R("GET /api HTTP/1.1\r\nHost: x\r\n"), &q) == 1);
    CHECK(http_parse_request(R("GET /api HTTP/1.1\r\nX-HDZ: 0\r\n\r\n"), &q) == 0 && !q.x_hdz);
    CHECK(http_parse_request(R("GET /api HTTP/1.1\r\nContent-Length: 1x\r\n\r\n"), &q) == 0 && q.content_length == -2);
    CHECK(http_parse_request(R("PUT /api HTTP/1.1\r\n\r\n"), &q) == 0 && q.method == HTTP_OTHER);
    CHECK(http_parse_request(R("\x16\x03garbage\r\n\r\n"), &q) == -1);

    uint64_t f, l;
    CHECK(http_parse_range("bytes=0-9", 100, &f, &l) == HTTP_RANGE_OK && f == 0 && l == 9);
    CHECK(http_parse_range("bytes=90-", 100, &f, &l) == HTTP_RANGE_OK && f == 90 && l == 99);
    CHECK(http_parse_range("bytes=-10", 100, &f, &l) == HTTP_RANGE_OK && f == 90 && l == 99);
    CHECK(http_parse_range("bytes=50-500", 100, &f, &l) == HTTP_RANGE_OK && l == 99);
    CHECK(http_parse_range("bytes=100-", 100, &f, &l) == HTTP_RANGE_UNSAT);
    CHECK(http_parse_range("bytes=0-1,5-6", 100, &f, &l) == HTTP_RANGE_NONE);
    CHECK(http_parse_range("bytes=9-1", 100, &f, &l) == HTTP_RANGE_NONE);
    CHECK(http_parse_range("", 100, &f, &l) == HTTP_RANGE_NONE);
    CHECK(http_parse_range("bytes=0-", 0, &f, &l) == HTTP_RANGE_UNSAT);

    n = http_write_head(out, sizeof out - 1, 206, "video/mp4", 10, "Content-Range: bytes 0-9/100\r\n");
    out[n > 0 ? n : 0] = 0;
    CHECK(n > 0 && memcmp(out, "HTTP/1.1 206 Partial Content\r\n", 30) == 0);
    CHECK(strstr(out, "Content-Length: 10\r\n") && strstr(out, "Connection: close\r\n\r\n"));
    n = http_write_head(out, sizeof out - 1, 204, NULL, -1, "");
    out[n > 0 ? n : 0] = 0;
    CHECK(n > 0 && !strstr(out, "Content-Length") && !strstr(out, "Content-Type"));
    CHECK(http_write_head(out, 20, 200, "text/plain", 0, "") == -1);

    // 404 log rate limit: at most HTTP_LOG_LIMIT_PER_SEC lines per 1 s window;
    // the first line printed after drops reports how many were dropped.
    {
        http_log_limit_t lim = {0};
        unsigned dropped = 99;
        for (int i = 0; i < HTTP_LOG_LIMIT_PER_SEC; i++) {
            CHECK(http_log_limit(&lim, 1000 + (uint32_t)i, &dropped));
            CHECK(dropped == 0);
        }
        CHECK(!http_log_limit(&lim, 1100, &dropped));
        CHECK(!http_log_limit(&lim, 1999, &dropped));
        CHECK(!http_log_limit(&lim, 1999, &dropped));
        CHECK(http_log_limit(&lim, 2000, &dropped)); // new window
        CHECK(dropped == 3);
        CHECK(http_log_limit(&lim, 2001, &dropped));
        CHECK(dropped == 0);
        // Quiet for a while, no drops: nothing reported.
        CHECK(http_log_limit(&lim, 9000, &dropped) && dropped == 0);
        // Clock wrap: unsigned difference keeps windows working.
        http_log_limit_t w = {0};
        CHECK(http_log_limit(&w, 0xfffffff0u, &dropped) && dropped == 0);
        for (int i = 1; i < HTTP_LOG_LIMIT_PER_SEC; i++)
            CHECK(http_log_limit(&w, 0xfffffff0u, &dropped));
        CHECK(!http_log_limit(&w, 0xfffffff8u, &dropped));
        CHECK(http_log_limit(&w, 0xfffffff0u + 1000u, &dropped) && dropped == 1);
    }

    printf("PASS test_http\n");
    return 0;
}
