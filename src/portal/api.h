#ifndef PORTAL_API_H
#define PORTAL_API_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "auth.h"
#include "http.h"

#ifdef __cplusplus
extern "C" {
#endif

#define API_MAX_BODY 1024

typedef struct {
    auth_t auth;
    const char *rec_dir;
    const char *now_recording;
    const char *pin; /* NULL = pin_get(), sessions end when the PIN changes */
    uint32_t pin_gen; /* pin_generation() the sessions were made under */
} api_ctx_t;

typedef struct {
    int status;
    const char *content_type; /* NULL = none */
    char extra[512];          /* extra header lines, CRLF-terminated */
    char *body;               /* malloc'd, or NULL */
    size_t body_len;
    int fd; /* >= 0: stream [file_off, file_off + file_len) from fd */
    uint64_t file_off, file_len;
    bool head_only; /* HEAD: header with real Content-Length, no body */
} api_resp_t;

void api_init(api_ctx_t *c, auth_rand_fn rnd, const char *rec_dir, const char *now_recording,
              const char *pin);

/* Maps a parsed /api request onto auth + recordings. body is the request body
 * (not NUL-terminated). Always fills *out; release it with api_resp_free. */
void api_handle(api_ctx_t *c, const http_req_t *req, const char *body, size_t body_len,
                uint32_t now_ms, api_resp_t *out);

/* Response head via http_write_head. Returns bytes written or -1. */
int api_write_head(const api_resp_t *r, char *out, size_t cap);

/* Frees body, closes fd. Idempotent. */
void api_resp_free(api_resp_t *r);

#ifdef __cplusplus
}
#endif

#endif
