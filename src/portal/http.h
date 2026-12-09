#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HTTP_MAX_HEADER 4096

typedef enum { HTTP_INCOMPLETE, HTTP_PAGE, HTTP_LIVE, HTTP_REDIRECT, HTTP_BAD,
               HTTP_GALLERY, HTTP_API, HTTP_STATIC } http_route_t;

// Routes a request from the first len bytes of buf. Only the request line is
// examined. HTTP_INCOMPLETE = header not terminated yet (read more);
// HTTP_BAD = not HTTP or header larger than HTTP_MAX_HEADER (drop the
// connection). GET /recordings (or /recordings/) -> GALLERY, GET of a path in http_assets -> STATIC,
// any method on /api or /api/... -> API,
// GET / -> PAGE, GET /live -> LIVE, anything else -> REDIRECT (the caller
// answers 404 instead when the captive portal is off, i.e. client mode).
// Never reads past len; tolerates arbitrary binary input.
http_route_t http_route(const char *buf, size_t len);

// Static files served as-is (embedded at build time; main.cpp maps each entry to its bytes).
typedef struct {
    const char *path;
    const char *content_type;
} http_asset_t;
#define HTTP_ASSET_COUNT 3 // main.cpp holds the bytes for each row, sized by this too
extern const http_asset_t http_assets[];
extern const size_t http_asset_count;

// Index into http_assets for a complete GET request whose path (cut at '?') matches an
// entry exactly; -1 otherwise. Never reads past len.
int http_asset_index(const char *buf, size_t len);

// One-line log summary of a request: "METHOD path" from the request line, path
// cut at '?' or the first space, at most 96 path chars, bytes <0x20 or >=0x7f
// replaced by '?'. NUL-terminates when cap > 0; returns the length written
// (excluding the NUL), truncated to cap - 1. Never reads past len.
size_t http_request_line_summary(const char *buf, size_t len, char *out, size_t cap);

// Rate limit for per-request log lines: at most HTTP_LOG_LIMIT_PER_SEC lines in
// each 1000 ms window (started by the first line after the previous window
// ended). Returns true if a line may be printed at now_ms; then *dropped is the
// number of lines refused since the last printed one (0 if none). Zero-init.
#define HTTP_LOG_LIMIT_PER_SEC 5
typedef struct {
    uint32_t window_start;
    unsigned count;      // lines printed in the current window
    unsigned suppressed; // lines refused since the last printed line
    bool started;
} http_log_limit_t;
bool http_log_limit(http_log_limit_t *l, uint32_t now_ms, unsigned *dropped);

// Response header builders (not NUL-terminated). Return the length written,
// or -1 if it does not fit in cap (or an argument is unreasonably long).
int http_write_redirect(char *out, size_t cap, const char *ip);
int http_write_not_found(char *out, size_t cap);
int http_write_page_head(char *out, size_t cap, size_t body_len);
int http_write_live_head(char *out, size_t cap, const char *codec);

typedef enum { HTTP_GET, HTTP_HEAD, HTTP_POST, HTTP_DELETE, HTTP_OTHER } http_method_t;

typedef struct {
    http_method_t method;
    char path[128];          // raw, no query, NOT percent-decoded
    char query[64];          // raw text after '?', "" if absent or too long
    char range[64];          // header values; "" if absent or too long
    char cookie[256];
    char authorization[128];
    bool x_hdz;              // header "X-HDZ: 1" present
    long content_length;     // -1 if absent; -2 if malformed
    size_t header_len;       // bytes up to and including the blank line
} http_req_t;

// Parses the request line and the headers we care about. 0 ok, 1 incomplete
// (header not terminated yet), -1 bad. Never reads past len.
int http_parse_request(const char *buf, size_t len, http_req_t *req);

typedef enum { HTTP_RANGE_NONE, HTTP_RANGE_OK, HTTP_RANGE_UNSAT } http_range_t;

// Single "bytes=a-b" / "a-" / "-n" range against a resource of size bytes.
// NONE = absent, malformed or multi-range (serve the full body).
http_range_t http_parse_range(const char *value, uint64_t size, uint64_t *first, uint64_t *last);

// Generic response head. extra is "" or CRLF-terminated header lines.
// content_type NULL / content_length < 0 omit those headers. Returns -1 if it
// does not fit in cap (1024-byte scratch limit).
int http_write_head(char *out, size_t cap, int status, const char *content_type,
                    long long content_length, const char *extra);
