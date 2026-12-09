#include "api.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "pin.h"
#include "recordings.h"

#define PREFIX_REC "/api/recordings"

typedef enum {
    R_NONE,
    R_AUTH,
    R_LOGOUT,
    R_LIST,
    R_CLIP,
    R_THUMB,
    R_PREVIEW,
    R_HOT,
} route_t;

static void resp_init(api_resp_t *r) {
    memset(r, 0, sizeof *r);
    r->fd = -1;
}

static void add_extra(api_resp_t *r, const char *fmt, ...) {
    size_t n = strlen(r->extra);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(r->extra + n, sizeof r->extra - n, fmt, ap);
    va_end(ap);
}

static void set_body(api_resp_t *r, const char *text) {
    size_t n = strlen(text);
    r->body = malloc(n + 1);
    if (!r->body) {
        r->status = 500;
        r->body_len = 0;
        return;
    }
    memcpy(r->body, text, n + 1);
    r->body_len = n;
}

static void fail(api_resp_t *r, int status, const char *code) {
    char buf[64];
    snprintf(buf, sizeof buf, "{\"error\":\"%s\"}", code);
    r->status = status;
    r->content_type = "application/json";
    free(r->body);
    r->body = NULL;
    r->body_len = 0;
    set_body(r, buf);
}

static void fail_rec(api_resp_t *r, rec_status_t s) {
    switch (s) {
    case REC_NOT_FOUND: fail(r, 404, "not_found"); break;
    case REC_BUSY: fail(r, 409, "recording"); break;
    case REC_EXISTS: fail(r, 409, "exists"); break;
    case REC_NO_DIR: fail(r, 503, "no_sd"); break;
    default: fail(r, 500, "io"); break;
    }
}

/* Takes ownership of a malloc'd body. */
static void ok_json(api_resp_t *r, char *json, size_t len) {
    r->status = 200;
    r->content_type = "application/json";
    r->body = json;
    r->body_len = len;
}

/* ---- tiny JSON extractors (flat objects, no escapes) ---- */

/* Returns a pointer to the value of top-level-looking key, or NULL. */
static const char *json_value(const char *s, const char *key) {
    char pat[32];
    snprintf(pat, sizeof pat, "\"%s\"", key);
    size_t pl = strlen(pat);
    for (const char *p = strstr(s, pat); p; p = strstr(p + 1, pat)) {
        const char *b = p;
        while (b > s && isspace((unsigned char)b[-1])) b--;
        if (b == s || (b[-1] != '{' && b[-1] != ',')) continue;
        const char *v = p + pl;
        while (isspace((unsigned char)*v)) v++;
        if (*v != ':') continue;
        v++;
        while (isspace((unsigned char)*v)) v++;
        return v;
    }
    return NULL;
}

static bool json_string(const char *s, const char *key, char *out, size_t cap) {
    const char *v = json_value(s, key);
    if (!v || *v != '"') return false;
    v++;
    const char *e = strchr(v, '"');
    if (!e || (size_t)(e - v) >= cap) return false;
    memcpy(out, v, (size_t)(e - v));
    out[e - v] = 0;
    return true;
}

static bool json_bool(const char *s, const char *key, bool *out) {
    const char *v = json_value(s, key);
    if (!v) return false;
    size_t n = 0;
    while (isalpha((unsigned char)v[n])) n++;
    if (n == 4 && !strncmp(v, "true", 4)) *out = true;
    else if (n == 5 && !strncmp(v, "false", 5)) *out = false;
    else return false;
    return true;
}

/* Copies body into a NUL-terminated buffer; false if it holds NULs or backslashes. */
static bool body_text(const char *body, size_t len, char *buf, size_t cap) {
    if (len >= cap) return false;
    for (size_t i = 0; i < len; i++)
        if (body[i] == 0 || body[i] == '\\') return false;
    if (len) memcpy(buf, body, len);
    buf[len] = 0;
    return true;
}

/* ---- auth plumbing ---- */

static bool extract_token(const http_req_t *req, char *tok, size_t cap) {
    const char *src = NULL;
    size_t n = 0;
    if (!strncmp(req->authorization, "Bearer ", 7)) {
        src = req->authorization + 7;
        n = strlen(src);
    } else {
        const char *p = req->cookie;
        while (*p) {
            while (*p == ' ' || *p == ';') p++;
            const char *end = strchr(p, ';');
            if (!end) end = p + strlen(p);
            if ((size_t)(end - p) > 12 && !strncmp(p, "hdz_session=", 12)) {
                src = p + 12;
                n = (size_t)(end - src);
                break;
            }
            p = end;
        }
    }
    if (!src || n == 0 || n >= cap) return false;
    memcpy(tok, src, n);
    tok[n] = 0;
    return true;
}

static bool authed(api_ctx_t *c, const http_req_t *req, uint32_t now_ms) {
    char tok[AUTH_TOKEN_HEX + 8];
    if (!extract_token(req, tok, sizeof tok)) return false;
    return auth_check(&c->auth, tok, now_ms);
}

/* ---- routing ---- */

static bool ends_with_ci(const char *s, const char *suffix) {
    size_t n = strlen(s), m = strlen(suffix);
    if (n < m) return false;
    for (size_t i = 0; i < m; i++)
        if (tolower((unsigned char)s[n - m + i]) != suffix[i]) return false;
    return true;
}

/* Returns R_NONE for 404; sets *method_ok = false for 405. name receives the clip name. */
static route_t match(const http_req_t *req, char name[REC_NAME_MAX], bool *method_ok) {
    const char *p = req->path;
    http_method_t m = req->method;
    *method_ok = true;
    if (!strcmp(p, "/api/auth")) {
        *method_ok = m == HTTP_POST;
        return R_AUTH;
    }
    if (!strcmp(p, "/api/logout")) {
        *method_ok = m == HTTP_POST;
        return R_LOGOUT;
    }
    if (!strcmp(p, PREFIX_REC)) {
        *method_ok = m == HTTP_GET;
        return R_LIST;
    }
    if (strncmp(p, PREFIX_REC "/", sizeof PREFIX_REC) != 0) return R_NONE;
    const char *seg = p + sizeof PREFIX_REC; /* after the slash */
    const char *slash = strchr(seg, '/');
    size_t n = slash ? (size_t)(slash - seg) : strlen(seg);
    if (n == 0 || n >= REC_NAME_MAX) return R_NONE;
    memcpy(name, seg, n);
    name[n] = 0;
    if (!rec_name_valid(name)) return R_NONE;
    if (!slash) {
        *method_ok = m == HTTP_GET || m == HTTP_HEAD || m == HTTP_DELETE;
        return R_CLIP;
    }
    if (!strcmp(slash, "/thumb")) {
        *method_ok = m == HTTP_GET;
        return R_THUMB;
    }
    if (!strcmp(slash, "/preview")) {
        *method_ok = m == HTTP_GET || m == HTTP_HEAD;
        return R_PREVIEW;
    }
    if (!strcmp(slash, "/hot")) {
        *method_ok = m == HTTP_POST;
        return R_HOT;
    }
    return R_NONE;
}

/* ---- handlers ---- */

static void h_auth(api_ctx_t *c, const char *body, size_t body_len, uint32_t now_ms, api_resp_t *out) {
    char text[API_MAX_BODY + 1], pin_try[64];
    if (!body_text(body, body_len, text, sizeof text) || !json_string(text, "pin", pin_try, sizeof pin_try)) {
        fail(out, 400, "bad_request");
        return;
    }
    char tok[AUTH_TOKEN_HEX + 1];
    switch (auth_login(&c->auth, pin_try, c->pin ? c->pin : pin_get(), now_ms, tok)) {
    case AUTH_OK: {
        char json[64];
        snprintf(json, sizeof json, "{\"token\":\"%s\"}", tok);
        out->status = 200;
        out->content_type = "application/json";
        set_body(out, json);
        add_extra(out, "Set-Cookie: hdz_session=%s; HttpOnly; SameSite=Strict; Path=/; Max-Age=43200\r\n",
                  tok);
        break;
    }
    case AUTH_BAD_PIN: fail(out, 401, "auth"); break;
    case AUTH_LOCKED:
        fail(out, 429, "locked");
        add_extra(out, "Retry-After: %u\r\n", (unsigned)auth_retry_after_s(&c->auth, now_ms));
        break;
    default: fail(out, 503, "unavailable"); break;
    }
}

/* Range-aware file response shared by the clip and preview routes; takes ownership of fd. */
static void serve_file(const http_req_t *req, const char *name, const char *ctype, bool allow_download,
                       int fd, uint64_t size, api_resp_t *out) {
    uint64_t first = 0, last = size ? size - 1 : 0;
    http_range_t rt = http_parse_range(req->range, size, &first, &last);
    out->content_type = ctype;
    add_extra(out, "Accept-Ranges: bytes\r\n");
    if (rt == HTTP_RANGE_UNSAT) {
        close(fd);
        out->status = 416;
        out->content_type = NULL;
        out->extra[0] = 0;
        add_extra(out, "Content-Range: bytes */%llu\r\n", (unsigned long long)size);
        return;
    }
    if (rt == HTTP_RANGE_OK) {
        out->status = 206;
        out->file_off = first;
        out->file_len = last - first + 1;
        add_extra(out, "Content-Range: bytes %llu-%llu/%llu\r\n", (unsigned long long)first,
                  (unsigned long long)last, (unsigned long long)size);
    } else {
        out->status = 200;
        out->file_off = 0;
        out->file_len = size;
    }
    /* download=1 as an exact &-separated pair */
    const char *q = allow_download ? req->query : "";
    while (*q) {
        const char *amp = strchr(q, '&');
        size_t n = amp ? (size_t)(amp - q) : strlen(q);
        if (n == 10 && !strncmp(q, "download=1", 10)) {
            add_extra(out, "Content-Disposition: attachment; filename=\"%s\"\r\n", name);
            break;
        }
        q += n;
        if (*q == '&') q++;
    }
    if (req->method == HTTP_HEAD) {
        close(fd);
        out->head_only = true;
    } else {
        out->fd = fd;
    }
}

static void h_clip(api_ctx_t *c, const http_req_t *req, const char *name, const rec_current_t *cur,
                   api_resp_t *out) {
    if (req->method == HTTP_DELETE) {
        rec_status_t s = rec_delete(c->rec_dir, name, cur);
        if (s != REC_OK) {
            fail_rec(out, s);
            return;
        }
        out->status = 204;
        return;
    }
    int fd = -1;
    uint64_t size = 0;
    rec_status_t s = rec_open_video(c->rec_dir, name, cur, &fd, &size);
    if (s != REC_OK) {
        fail_rec(out, s);
        return;
    }
    serve_file(req, name, ends_with_ci(name, ".ts") ? "video/mp2t" : "video/mp4", true, fd, size, out);
}

static void h_preview(api_ctx_t *c, const http_req_t *req, const char *name, const rec_current_t *cur,
                      api_resp_t *out) {
    int fd = -1;
    uint64_t size = 0;
    rec_status_t s = rec_open_preview(c->rec_dir, name, cur, &fd, &size);
    if (s != REC_OK) {
        fail_rec(out, s);
        return;
    }
    serve_file(req, name, "video/mp4", false, fd, size, out);
}

static void h_thumb(api_ctx_t *c, const char *name, api_resp_t *out) {
    int fd = -1;
    uint64_t size = 0;
    rec_status_t s = rec_open_thumb(c->rec_dir, name, &fd, &size);
    if (s != REC_OK) {
        fail_rec(out, s);
        return;
    }
    out->status = 200;
    out->content_type = "image/jpeg";
    out->fd = fd;
    out->file_off = 0;
    out->file_len = size;
}

static void h_hot(api_ctx_t *c, const char *name, const rec_current_t *cur, const char *body,
                  size_t body_len, api_resp_t *out) {
    char text[API_MAX_BODY + 1];
    bool hot;
    if (!body_text(body, body_len, text, sizeof text) || !json_bool(text, "hot", &hot)) {
        fail(out, 400, "bad_request");
        return;
    }
    char nn[REC_NAME_MAX], json[REC_NAME_MAX + 16];
    rec_status_t s = rec_set_hot(c->rec_dir, name, hot, cur, nn, sizeof nn);
    if (s != REC_OK) {
        fail_rec(out, s);
        return;
    }
    snprintf(json, sizeof json, "{\"file\":\"%s\"}", nn);
    out->status = 200;
    out->content_type = "application/json";
    set_body(out, json);
}

/* ---- public ---- */

void api_init(api_ctx_t *c, auth_rand_fn rnd, const char *rec_dir, const char *now_recording,
              const char *pin) {
    memset(c, 0, sizeof *c);
    auth_init(&c->auth, rnd);
    c->rec_dir = rec_dir;
    c->now_recording = now_recording;
    c->pin = pin;
    if (!pin) {
        pin_get();
        c->pin_gen = pin_generation();
    }
}

static void api_dispatch(api_ctx_t *c, const http_req_t *req, const char *body, size_t body_len,
                         uint32_t now_ms, api_resp_t *out) {
    resp_init(out);
    if (!c->pin) {
        pin_get(); /* picks up a PIN changed on the goggle */
        if (pin_generation() != c->pin_gen) {
            auth_logout_all(&c->auth);
            c->pin_gen = pin_generation();
        }
    }
    char name[REC_NAME_MAX] = "";
    bool method_ok;
    route_t rt = match(req, name, &method_ok);
    if (rt == R_NONE) {
        fail(out, 404, "not_found");
        return;
    }
    if (!method_ok) {
        fail(out, 405, "method");
        return;
    }
    if (req->method != HTTP_GET && req->method != HTTP_HEAD && !req->x_hdz) {
        fail(out, 403, "csrf");
        return;
    }
    if (rt != R_AUTH && !authed(c, req, now_ms)) {
        fail(out, 401, "auth");
        return;
    }
    if (body_len > API_MAX_BODY) {
        fail(out, 413, "too_large");
        return;
    }

    switch (rt) {
    case R_AUTH: h_auth(c, body, body_len, now_ms, out); return;
    case R_LOGOUT: {
        char tok[AUTH_TOKEN_HEX + 8];
        if (extract_token(req, tok, sizeof tok)) auth_logout(&c->auth, tok);
        out->status = 204;
        add_extra(out, "Set-Cookie: hdz_session=; HttpOnly; SameSite=Strict; Path=/; Max-Age=0\r\n");
        return;
    }
    default: break;
    }

    rec_current_t cur;
    memset(&cur, 0, sizeof cur);
    if (rt == R_LIST || rt == R_CLIP || rt == R_PREVIEW || rt == R_HOT) rec_current(c->rec_dir, c->now_recording, &cur);
    switch (rt) {
    case R_LIST: {
        char *json = NULL;
        size_t len = 0;
        rec_status_t s = rec_list_json(c->rec_dir, &cur, &json, &len);
        if (s != REC_OK) fail_rec(out, s);
        else ok_json(out, json, len);
        return;
    }
    case R_CLIP: h_clip(c, req, name, &cur, out); return;
    case R_THUMB: h_thumb(c, name, out); return;
    case R_PREVIEW: h_preview(c, req, name, &cur, out); return;
    case R_HOT: h_hot(c, name, &cur, body, body_len, out); return;
    default: fail(out, 404, "not_found"); return;
    }
}

void api_handle(api_ctx_t *c, const http_req_t *req, const char *body, size_t body_len,
                uint32_t now_ms, api_resp_t *out) {
    api_dispatch(c, req, body, body_len, now_ms, out);
    /* HEAD never carries a body: keep the Content-Length GET would send. */
    if (req->method == HTTP_HEAD && out->body != NULL && !out->head_only) {
        out->file_len = out->body_len;
        out->head_only = true;
        free(out->body);
        out->body = NULL;
        out->body_len = 0;
    }
}

int api_write_head(const api_resp_t *r, char *out, size_t cap) {
    long long len;
    if (r->status == 204) len = -1;
    else if (r->fd >= 0 || r->head_only) len = (long long)r->file_len;
    else len = (long long)r->body_len;
    return http_write_head(out, cap, r->status, r->content_type, len, r->extra);
}

void api_resp_free(api_resp_t *r) {
    free(r->body);
    r->body = NULL;
    r->body_len = 0;
    if (r->fd >= 0) close(r->fd);
    r->fd = -1;
}
