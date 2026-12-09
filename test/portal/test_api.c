#define _GNU_SOURCE
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <minIni.h>

#include "api.h"
#include "pin.h"

#define CHECK(c) \
    do { \
        if (!(c)) { \
            fprintf(stderr, "CHECK failed %s:%d: %s\n", __FILE__, __LINE__, #c); \
            exit(1); \
        } \
    } while (0)

#define PIN "4242"

static char g_dir[512];
static char g_now[600];
static api_ctx_t g_ctx;

static bool det_rnd(uint8_t *buf, size_t n) {
    static uint32_t s = 12345;
    for (size_t i = 0; i < n; i++) {
        s = s * 1103515245u + 12345u;
        buf[i] = (uint8_t)(s >> 16);
    }
    return true;
}

static void fresh(void) {
    const char *tmp = getenv("TMPDIR");
    snprintf(g_dir, sizeof g_dir, "%s/apiXXXXXX", tmp && *tmp ? tmp : "/tmp");
    CHECK(mkdtemp(g_dir) != NULL);
    snprintf(g_now, sizeof g_now, "%s/now_recording", g_dir);
    api_init(&g_ctx, det_rnd, g_dir, g_now, PIN);
}

static void cleanup(void) {
    char cmd[600];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", g_dir); /* mkdtemp dir we created */
    CHECK(system(cmd) == 0);
}

static void touch(const char *name, size_t bytes) {
    char p[700];
    snprintf(p, sizeof p, "%s/%s", g_dir, name);
    FILE *f = fopen(p, "wb");
    CHECK(f);
    for (size_t i = 0; i < bytes; i++) fputc('x', f);
    fclose(f);
}

static void put(const char *path, const char *text) {
    FILE *f = fopen(path, "wb");
    CHECK(f);
    fputs(text, f);
    fclose(f);
}

static bool exists(const char *name) {
    char p[700];
    struct stat st;
    snprintf(p, sizeof p, "%s/%s", g_dir, name);
    return stat(p, &st) == 0;
}

/* hdrs: "" or CRLF-terminated header lines */
static api_resp_t call(const char *method, const char *path, const char *hdrs, const char *body,
                       uint32_t now) {
    char raw[4096];
    size_t bl = body ? strlen(body) : 0;
    int n = snprintf(raw, sizeof raw, "%s %s HTTP/1.1\r\nHost: x\r\n%sContent-Length: %zu\r\n\r\n%s",
                     method, path, hdrs, bl, body ? body : "");
    CHECK(n > 0 && (size_t)n < sizeof raw);
    http_req_t rq;
    CHECK(http_parse_request(raw, (size_t)n, &rq) == 0);
    api_resp_t r;
    api_handle(&g_ctx, &rq, raw + rq.header_len, (size_t)n - rq.header_len, now, &r);
    return r;
}

static bool has(const char *s, const char *sub) { return s && strstr(s, sub) != NULL; }

static bool body_is(const api_resp_t *r, const char *s) {
    return r->body && r->body_len == strlen(s) && memcmp(r->body, s, r->body_len) == 0;
}

static void login(char tok[AUTH_TOKEN_HEX + 1]) {
    api_resp_t r = call("POST", "/api/auth", "X-HDZ: 1\r\n", "{\"pin\":\"" PIN "\"}", 1000);
    CHECK(r.status == 200);
    const char *p = strstr(r.body, "\"token\":\"");
    CHECK(p);
    memcpy(tok, p + 9, AUTH_TOKEN_HEX);
    tok[AUTH_TOKEN_HEX] = 0;
    api_resp_free(&r);
}

static void hdr_bearer(char *out, size_t cap, const char *tok, const char *extra) {
    snprintf(out, cap, "Authorization: Bearer %s\r\n%s", tok, extra);
}

static void test_auth_flow(void) {
    fresh();
    api_resp_t r = call("POST", "/api/auth", "", "{\"pin\":\"" PIN "\"}", 1000);
    CHECK(r.status == 403 && body_is(&r, "{\"error\":\"csrf\"}"));
    api_resp_free(&r);
    r = call("POST", "/api/auth", "X-HDZ: 1\r\n", "{\"pin\":\"0000\"}", 1000);
    CHECK(r.status == 401 && body_is(&r, "{\"error\":\"auth\"}"));
    CHECK(has(r.content_type, "application/json"));
    api_resp_free(&r);
    r = call("POST", "/api/auth", "X-HDZ: 1\r\n", "{\"nopin\":1}", 1000);
    CHECK(r.status == 400 && body_is(&r, "{\"error\":\"bad_request\"}"));
    api_resp_free(&r);
    r = call("POST", "/api/auth", "X-HDZ: 1\r\n", "{ \"pin\" : \"" PIN "\" }", 1000);
    CHECK(r.status == 200);
    CHECK(has(r.extra, "Set-Cookie: hdz_session="));
    CHECK(has(r.extra, "HttpOnly; SameSite=Strict; Path=/; Max-Age=43200"));
    const char *p = strstr(r.body, "\"token\":\"");
    CHECK(p);
    char tok[AUTH_TOKEN_HEX + 1];
    memcpy(tok, p + 9, AUTH_TOKEN_HEX);
    tok[AUTH_TOKEN_HEX] = 0;
    CHECK(has(r.extra, tok));
    char head[1024];
    CHECK(api_write_head(&r, head, sizeof head) > 0);
    api_resp_free(&r);
    cleanup();
    printf("PASS test_auth_flow\n");
}

static void test_lockout_429(void) {
    fresh();
    for (int i = 0; i < 5; i++) {
        api_resp_t r = call("POST", "/api/auth", "X-HDZ: 1\r\n", "{\"pin\":\"1\"}", 1000);
        CHECK(r.status == 401);
        api_resp_free(&r);
    }
    api_resp_t r = call("POST", "/api/auth", "X-HDZ: 1\r\n", "{\"pin\":\"" PIN "\"}", 1000);
    CHECK(r.status == 429 && body_is(&r, "{\"error\":\"locked\"}"));
    CHECK(has(r.extra, "Retry-After: 60\r\n"));
    api_resp_free(&r);
    cleanup();
    printf("PASS test_lockout_429\n");
}

static void test_requires_auth(void) {
    fresh();
    char tok[AUTH_TOKEN_HEX + 1], h[512];
    login(tok);
    api_resp_t r = call("GET", "/api/recordings", "", NULL, 2000);
    CHECK(r.status == 401 && body_is(&r, "{\"error\":\"auth\"}"));
    api_resp_free(&r);
    snprintf(h, sizeof h, "Cookie: x=1; hdz_session=%s\r\n", tok);
    r = call("GET", "/api/recordings", h, NULL, 2000);
    CHECK(r.status == 200);
    api_resp_free(&r);
    hdr_bearer(h, sizeof h, tok, "");
    r = call("GET", "/api/recordings", h, NULL, 2000);
    CHECK(r.status == 200);
    api_resp_free(&r);
    snprintf(h, sizeof h, "Cookie: hdz_session2=%s\r\n", tok);
    r = call("GET", "/api/recordings", h, NULL, 2000);
    CHECK(r.status == 401);
    api_resp_free(&r);
    cleanup();
    printf("PASS test_requires_auth\n");
}

static void test_csrf(void) {
    fresh();
    char tok[AUTH_TOKEN_HEX + 1], h[512];
    login(tok);
    touch("hdz_0001.mp4", 10);
    hdr_bearer(h, sizeof h, tok, "");
    api_resp_t r = call("DELETE", "/api/recordings/hdz_0001.mp4", h, NULL, 2000);
    CHECK(r.status == 403 && body_is(&r, "{\"error\":\"csrf\"}"));
    api_resp_free(&r);
    CHECK(exists("hdz_0001.mp4"));
    cleanup();
    printf("PASS test_csrf\n");
}

static void test_list_no_sd(void) {
    fresh();
    api_init(&g_ctx, det_rnd, "/hdz-nonexistent-xyz/DCIM/100HDZRO", g_now, PIN);
    char tok[AUTH_TOKEN_HEX + 1], h[512];
    login(tok);
    hdr_bearer(h, sizeof h, tok, "");
    api_resp_t r = call("GET", "/api/recordings", h, NULL, 2000);
    CHECK(r.status == 503 && body_is(&r, "{\"error\":\"no_sd\"}"));
    api_resp_free(&r);
    cleanup();
    printf("PASS test_list_no_sd\n");
}

static void test_download_full_and_range(void) {
    fresh();
    char tok[AUTH_TOKEN_HEX + 1], h[512], h2[600];
    login(tok);
    touch("hdz_0001.mp4", 100);
    touch("hdz_0002.TS", 50);
    hdr_bearer(h, sizeof h, tok, "");
    api_resp_t r = call("GET", "/api/recordings/hdz_0001.mp4", h, NULL, 2000);
    CHECK(r.status == 200 && r.fd >= 0 && r.file_off == 0 && r.file_len == 100);
    CHECK(has(r.extra, "Accept-Ranges: bytes"));
    CHECK(r.content_type && strcmp(r.content_type, "video/mp4") == 0);
    CHECK(!has(r.extra, "Content-Disposition"));
    char head[1024];
    int n = api_write_head(&r, head, sizeof head);
    CHECK(n > 0 && memmem(head, (size_t)n, "Content-Length: 100\r\n", 21));
    api_resp_free(&r);

    hdr_bearer(h2, sizeof h2, tok, "Range: bytes=10-19\r\n");
    r = call("GET", "/api/recordings/hdz_0001.mp4", h2, NULL, 2000);
    CHECK(r.status == 206 && r.file_off == 10 && r.file_len == 10 && r.fd >= 0);
    CHECK(has(r.extra, "Content-Range: bytes 10-19/100"));
    api_resp_free(&r);

    hdr_bearer(h2, sizeof h2, tok, "Range: bytes=200-\r\n");
    r = call("GET", "/api/recordings/hdz_0001.mp4", h2, NULL, 2000);
    CHECK(r.status == 416 && r.fd < 0);
    CHECK(has(r.extra, "Content-Range: bytes */100"));
    n = api_write_head(&r, head, sizeof head);
    CHECK(n > 0);
    api_resp_free(&r);

    r = call("GET", "/api/recordings/hdz_0001.mp4?download=1", h, NULL, 2000);
    CHECK(r.status == 200);
    CHECK(has(r.extra, "Content-Disposition: attachment; filename=\"hdz_0001.mp4\""));
    api_resp_free(&r);
    r = call("GET", "/api/recordings/hdz_0001.mp4?x=1&download=1", h, NULL, 2000);
    CHECK(has(r.extra, "Content-Disposition: attachment"));
    api_resp_free(&r);
    r = call("GET", "/api/recordings/hdz_0001.mp4?xdownload=1", h, NULL, 2000);
    CHECK(!has(r.extra, "Content-Disposition"));
    api_resp_free(&r);

    r = call("GET", "/api/recordings/hdz_0002.TS", h, NULL, 2000);
    CHECK(r.status == 200 && r.content_type && strcmp(r.content_type, "video/mp2t") == 0);
    api_resp_free(&r);
    cleanup();
    printf("PASS test_download_full_and_range\n");
}

static void test_head(void) {
    fresh();
    char tok[AUTH_TOKEN_HEX + 1], h[512];
    login(tok);
    touch("hdz_0001.mp4", 100);
    hdr_bearer(h, sizeof h, tok, "");
    api_resp_t r = call("HEAD", "/api/recordings/hdz_0001.mp4", h, NULL, 2000);
    CHECK(r.status == 200 && r.head_only && r.fd < 0);
    char head[1024];
    int n = api_write_head(&r, head, sizeof head);
    CHECK(n > 0 && memmem(head, (size_t)n, "Content-Length: 100\r\n", 21));
    api_resp_free(&r);
    cleanup();
    printf("PASS test_head\n");
}

static void test_hostile_paths(void) {
    fresh();
    char tok[AUTH_TOKEN_HEX + 1], h[512];
    login(tok);
    touch("x.mp4", 10);
    hdr_bearer(h, sizeof h, tok, "");
    const char *paths[] = {"/api/recordings/..%2f..%2fetc%2fpasswd", "/api/recordings/../x.mp4",
                           "/api/recordings/a/b.mp4", "/api/recordings/",
                           "/api/recordings/x.mp4/other", "/api/recordings//x.mp4",
                           "/api/recordings/.hidden.mp4"};
    for (size_t i = 0; i < sizeof paths / sizeof *paths; i++) {
        api_resp_t r = call("GET", paths[i], h, NULL, 2000);
        CHECK(r.status == 404 && r.fd < 0);
        CHECK(body_is(&r, "{\"error\":\"not_found\"}"));
        api_resp_free(&r);
    }
    cleanup();
    printf("PASS test_hostile_paths\n");
}

static void test_recording_locked(void) {
    fresh();
    char tok[AUTH_TOKEN_HEX + 1], h[512], hx[512];
    login(tok);
    touch("hdz_0001.mp4", 100);
    touch("hdz_0001.jpg", 20);
    put(g_now, "hdz_0001.mp4\n");
    hdr_bearer(h, sizeof h, tok, "");
    hdr_bearer(hx, sizeof hx, tok, "X-HDZ: 1\r\n");
    api_resp_t r = call("GET", "/api/recordings/hdz_0001.mp4", h, NULL, 2000);
    CHECK(r.status == 409 && body_is(&r, "{\"error\":\"recording\"}") && r.fd < 0);
    api_resp_free(&r);
    r = call("DELETE", "/api/recordings/hdz_0001.mp4", hx, NULL, 2000);
    CHECK(r.status == 409 && body_is(&r, "{\"error\":\"recording\"}"));
    api_resp_free(&r);
    CHECK(exists("hdz_0001.mp4"));
    r = call("POST", "/api/recordings/hdz_0001.mp4/hot", hx, "{\"hot\":true}", 2000);
    CHECK(r.status == 409 && body_is(&r, "{\"error\":\"recording\"}"));
    api_resp_free(&r);
    r = call("GET", "/api/recordings/hdz_0001.mp4/thumb", h, NULL, 2000);
    CHECK(r.status == 200 && r.fd >= 0 && r.file_len == 20);
    CHECK(r.content_type && strcmp(r.content_type, "image/jpeg") == 0);
    api_resp_free(&r);
    cleanup();
    printf("PASS test_recording_locked\n");
}

static void test_head_errors_no_body(void) {
    fresh();
    char tok[AUTH_TOKEN_HEX + 1], h[512];
    login(tok);
    touch("hdz_0001.mp4", 100);
    put(g_now, "hdz_0001.mp4\n");
    hdr_bearer(h, sizeof h, tok, "");
    api_resp_t r = call("HEAD", "/api/recordings/hdz_0009.mp4", h, NULL, 2000);
    CHECK(r.status == 404 && r.body == NULL && r.body_len == 0 && r.head_only);
    char head[512];
    CHECK(api_write_head(&r, head, sizeof head) > 0);
    CHECK(has(head, "Content-Length: 21\r\n"));
    api_resp_free(&r);
    r = call("HEAD", "/api/recordings/hdz_0001.mp4", h, NULL, 2000);
    CHECK(r.status == 409 && r.body == NULL && r.body_len == 0 && r.head_only && r.fd < 0);
    api_resp_free(&r);
    r = call("HEAD", "/api/recordings/hdz_0001.mp4", "", NULL, 2000);
    CHECK(r.status == 401 && r.body == NULL && r.head_only);
    api_resp_free(&r);
    cleanup();
    printf("PASS test_head_errors_no_body\n");
}

static void test_hot_and_delete(void) {
    fresh();
    char tok[AUTH_TOKEN_HEX + 1], hx[512];
    login(tok);
    touch("hdz_0001.mp4", 100);
    hdr_bearer(hx, sizeof hx, tok, "X-HDZ: 1\r\n");
    api_resp_t r = call("POST", "/api/recordings/hdz_0001.mp4/hot", hx, "{\"hot\":true}", 2000);
    CHECK(r.status == 200 && body_is(&r, "{\"file\":\"hot_hdz_0001.mp4\"}"));
    api_resp_free(&r);
    CHECK(exists("hot_hdz_0001.mp4") && !exists("hdz_0001.mp4"));
    r = call("POST", "/api/recordings/hot_hdz_0001.mp4/hot", hx, "{\"hot\":\"yes\"}", 2000);
    CHECK(r.status == 400 && body_is(&r, "{\"error\":\"bad_request\"}"));
    api_resp_free(&r);
    r = call("POST", "/api/recordings/hot_hdz_0001.mp4/hot", hx, "", 2000);
    CHECK(r.status == 400);
    api_resp_free(&r);
    r = call("DELETE", "/api/recordings/hot_hdz_0001.mp4", hx, NULL, 2000);
    CHECK(r.status == 204 && r.body == NULL);
    char head[1024];
    int n = api_write_head(&r, head, sizeof head);
    CHECK(n > 0 && !memmem(head, (size_t)n, "Content-Type", 12) &&
          !memmem(head, (size_t)n, "Content-Length", 14));
    api_resp_free(&r);
    CHECK(!exists("hot_hdz_0001.mp4"));
    r = call("DELETE", "/api/recordings/hot_hdz_0001.mp4", hx, NULL, 2000);
    CHECK(r.status == 404);
    api_resp_free(&r);
    cleanup();
    printf("PASS test_hot_and_delete\n");
}

static void test_logout(void) {
    fresh();
    char tok[AUTH_TOKEN_HEX + 1], h[512], hx[512];
    login(tok);
    hdr_bearer(h, sizeof h, tok, "");
    hdr_bearer(hx, sizeof hx, tok, "X-HDZ: 1\r\n");
    api_resp_t r = call("POST", "/api/logout", hx, NULL, 2000);
    CHECK(r.status == 204);
    CHECK(has(r.extra, "Set-Cookie: hdz_session=; HttpOnly; SameSite=Strict; Path=/; Max-Age=0"));
    api_resp_free(&r);
    r = call("GET", "/api/recordings", h, NULL, 2000);
    CHECK(r.status == 401);
    api_resp_free(&r);
    cleanup();
    printf("PASS test_logout\n");
}

static void test_unknown_and_method(void) {
    fresh();
    char tok[AUTH_TOKEN_HEX + 1], hx[512];
    login(tok);
    api_resp_t r = call("GET", "/api/nope", "", NULL, 2000);
    CHECK(r.status == 404 && body_is(&r, "{\"error\":\"not_found\"}"));
    api_resp_free(&r);
    r = call("PUT", "/api/recordings", "", NULL, 2000);
    CHECK(r.status == 405 && body_is(&r, "{\"error\":\"method\"}"));
    api_resp_free(&r);
    hdr_bearer(hx, sizeof hx, tok, "X-HDZ: 1\r\n");
    r = call("POST", "/api/recordings", hx, NULL, 2000);
    CHECK(r.status == 405);
    api_resp_free(&r);
    r = call("GET", "/api/auth", "", NULL, 2000);
    CHECK(r.status == 405);
    api_resp_free(&r);
    cleanup();
    printf("PASS test_unknown_and_method\n");
}

static void test_too_large(void) {
    fresh();
    char big[API_MAX_BODY + 64];
    memset(big, ' ', sizeof big);
    big[sizeof big - 1] = 0;
    api_resp_t r = call("POST", "/api/auth", "X-HDZ: 1\r\n", big, 1000);
    CHECK(r.status == 413 && body_is(&r, "{\"error\":\"too_large\"}"));
    api_resp_free(&r);
    cleanup();
    printf("PASS test_too_large\n");
}

static void test_resp_free_closes_fd(void) {
    fresh();
    char tok[AUTH_TOKEN_HEX + 1], h[512];
    login(tok);
    touch("hdz_0001.mp4", 100);
    hdr_bearer(h, sizeof h, tok, "");
    api_resp_t r = call("GET", "/api/recordings/hdz_0001.mp4", h, NULL, 2000);
    CHECK(r.fd >= 0);
    int fd = r.fd;
    api_resp_free(&r);
    CHECK(fcntl(fd, F_GETFD) == -1);
    CHECK(r.fd < 0);
    api_resp_free(&r);
    cleanup();
    printf("PASS test_resp_free_closes_fd\n");
}

static void test_preview_route(void) {
    fresh();
    char tok[AUTH_TOKEN_HEX + 1], h[512], h2[600], hx[512];
    login(tok);
    touch("hdz_0001.mp4", 100);
    touch("hdz_0001.preview", 60);
    touch("hdz_0002.mp4", 10);
    hdr_bearer(h, sizeof h, tok, "");
    hdr_bearer(hx, sizeof hx, tok, "X-HDZ: 1\r\n");
    api_resp_t r = call("GET", "/api/recordings/hdz_0001.mp4/preview", h, NULL, 2000);
    CHECK(r.status == 200 && r.fd >= 0 && r.file_off == 0 && r.file_len == 60);
    CHECK(r.content_type && strcmp(r.content_type, "video/mp4") == 0);
    CHECK(has(r.extra, "Accept-Ranges: bytes"));
    api_resp_free(&r);

    hdr_bearer(h2, sizeof h2, tok, "Range: bytes=10-19\r\n");
    r = call("GET", "/api/recordings/hdz_0001.mp4/preview", h2, NULL, 2000);
    CHECK(r.status == 206 && r.file_off == 10 && r.file_len == 10 && r.fd >= 0);
    CHECK(has(r.extra, "Content-Range: bytes 10-19/60"));
    api_resp_free(&r);

    r = call("GET", "/api/recordings/hdz_0002.mp4/preview", h, NULL, 2000);
    CHECK(r.status == 404 && body_is(&r, "{\"error\":\"not_found\"}"));
    api_resp_free(&r);

    r = call("GET", "/api/recordings/hdz_0001.mp4/preview", "", NULL, 2000);
    CHECK(r.status == 401);
    api_resp_free(&r);

    r = call("POST", "/api/recordings/hdz_0001.mp4/preview", hx, NULL, 2000);
    CHECK(r.status == 405);
    api_resp_free(&r);
    cleanup();
    printf("PASS test_preview_route\n");
}

static api_resp_t auth_with(const char *pin, uint32_t now) {
    char body[128];
    snprintf(body, sizeof body, "{\"pin\":\"%s\"}", pin);
    return call("POST", "/api/auth", "X-HDZ: 1\r\n", body, now);
}

static void token_of(const api_resp_t *r, char tok[AUTH_TOKEN_HEX + 1]) {
    const char *p = strstr(r->body, "\"token\":\"");
    CHECK(p);
    memcpy(tok, p + 9, AUTH_TOKEN_HEX);
    tok[AUTH_TOKEN_HEX] = 0;
}

/* Production path (pin override NULL): PIN comes from setting.ini via pin_get(). */
static void test_pin_change_drops_sessions(void) {
    fresh();
    char ini[700], tok[AUTH_TOKEN_HEX + 1], h[512];
    snprintf(ini, sizeof ini, "%s/setting.ini", g_dir);
    CHECK(ini_puts("portal", "pin", "Abc123", ini));
    pin_init(ini);
    api_init(&g_ctx, det_rnd, g_dir, g_now, NULL);

    api_resp_t r = auth_with("Abc123", 1000);
    CHECK(r.status == 200);
    token_of(&r, tok);
    api_resp_free(&r);
    snprintf(h, sizeof h, "Cookie: hdz_session=%s\r\n", tok);

    /* unrelated setting saved: session survives */
    CHECK(ini_puts("wifi", "ssid", "x", ini));
    r = call("GET", "/api/recordings", h, NULL, 1100);
    CHECK(r.status == 200);
    api_resp_free(&r);

    /* PIN changed: old session ends, old PIN fails, new PIN works */
    CHECK(ini_puts("portal", "pin", "Xyz789", ini));
    r = call("GET", "/api/recordings", h, NULL, 1200);
    CHECK(r.status == 401);
    api_resp_free(&r);
    r = auth_with("Abc123", 1300);
    CHECK(r.status == 401);
    api_resp_free(&r);
    r = auth_with("Xyz789", 1400);
    CHECK(r.status == 200);
    api_resp_free(&r);

    /* PIN removed: nothing logs in, not even an empty PIN */
    CHECK(ini_puts("portal", "pin", "", ini));
    r = auth_with("", 1500);
    CHECK(r.status == 401);
    api_resp_free(&r);
    r = auth_with("Xyz789", 1600);
    CHECK(r.status == 401);
    api_resp_free(&r);

    cleanup();
    printf("PASS test_pin_change_drops_sessions\n");
}

int main(void) {
    test_auth_flow();
    test_lockout_429();
    test_requires_auth();
    test_csrf();
    test_list_no_sd();
    test_download_full_and_range();
    test_head();
    test_preview_route();
    test_hostile_paths();
    test_recording_locked();
    test_head_errors_no_body();
    test_hot_and_delete();
    test_logout();
    test_unknown_and_method();
    test_too_large();
    test_resp_free_closes_fd();
    test_pin_change_drops_sessions();
    printf("PASS test_api\n");
    return 0;
}
