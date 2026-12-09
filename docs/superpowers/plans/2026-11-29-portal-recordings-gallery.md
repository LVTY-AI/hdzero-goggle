# Portal Recordings Gallery Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A PIN-protected JSON API plus a `/recordings` web page on the goggle portal to list, play, download, delete and hot-mark DVR clips, while `/` and `/live` stay open.

**Architecture:** Approach A from the spec. The existing single-threaded `portal` (live555 scheduler, port 80) gets a full request parser (`http.c`), and three new pure-C modules: `auth` (PIN → session tokens, lockout), `recordings` (filesystem ops on the clip directory) and `api` (routes → response descriptor). `main.cpp` reads request bodies, sends heap JSON bodies, and streams files in chunks from an fd, driven by socket writability. The gallery is one embedded HTML file, like `index.html`.

**Tech Stack:** C (gnu11) for the new modules, C++ `main.cpp`, live555 `BasicTaskScheduler`, host unit tests via `test/portal/Makefile` (cc), CMake + `cmake/embed_file.cmake` for the target build, vanilla HTML/CSS/JS.

**Spec:** `docs/superpowers/specs/2026-11-29-portal-recordings-gallery-design.md`

## Global Constraints

- `/` and `/live` stay unauthenticated; their behaviour, and the captive redirect / 404 for everything outside `/api/*` and `GET /recordings`, is unchanged. Existing `test/portal/test_http.c` assertions keep passing unmodified (`HEAD /` and `POST /live` → `HTTP_REDIRECT`).
- No change to `HDZGOGGLE` (`src/core`, `src/ui`) or `record` (`src/record`). Recording constants (`REC_*`) are re-declared in the portal, not included from `src/record`.
- Recordings directory default `/mnt/extsd/DCIM/100HDZRO`; current-clip file default `/tmp/now_recording`. Env overrides `HDZ_REC_DIR`, `HDZ_NOW_RECORDING`.
- Clip = video `<base>.mp4|.ts`, thumb `<base>.jpg`, stars `<base>.<ext>.star.txt` (lines `%u:%02u star`), hot prefix `hot_`.
- "Recording" clip = named in `/tmp/now_recording` (basename), OR `/tmp/now_recording` exists and the clip is the video with the newest mtime. Download, play, delete and hot on it → 409; thumb allowed.
- Filename validation: one segment, `[A-Za-z0-9._-]`, no leading `.`, length 1–63, extension `mp4`/`ts` (case-insensitive), must be a regular file (not a symlink) directly in the directory. Anything else → 404.
- Auth: hardcoded PIN behind `pin_get()`; token = 16 bytes from `/dev/urandom` as 32 lowercase hex chars; cookie `hdz_session=<token>; HttpOnly; SameSite=Strict; Path=/; Max-Age=43200` (no `Secure`); also accepted as `Authorization: Bearer <token>`; sessions in memory only.
- Session table 8 entries, LRU eviction when full; idle expiry 12 h; 5 consecutive wrong PINs → every login refused for 60 s with `429` + `Retry-After`. Global, not per client.
- Every non-GET/HEAD `/api/*` request (including `POST /api/auth`) requires header `X-HDZ: 1`, otherwise `403`.
- Range: single range only (`bytes=a-b`, `a-`, `-n`); malformed or multi-range → full `200`; unsatisfiable → `416` with `Content-Range: bytes */<size>`.
- `HEAD` supported on `/api/recordings/<file>`.
- Responses keep `Connection: close` and `Cache-Control: no-store`.
- Request body cap 1024 bytes → `413` beyond it.
- Error bodies are `{"error":"<code>"}`, code ∈ `auth, locked, csrf, not_found, recording, exists, bad_request, no_sd, too_large, method, io, unavailable`.

## Review Focus

1. **Stale `/tmp/now_recording` after a 10-minute segment rollover**: the clip actually being written must still be locked (newest-mtime rule). Test in Task 3: `test_current_after_rollover`.
2. **Hostile paths on a network-reachable port** (`..`, `%2e%2e`, `a/b`, symlink to `/etc/passwd`, `.hidden.mp4`, 200-char names): all 404, never any file outside the directory. Tests in Tasks 3 and 4.
3. **SD card absent or unmounted** (directory missing): list → `503 no_sd`, the portal keeps serving `/live`. Test in Task 4: `test_list_no_sd`.
4. **Download interrupted half-way** (phone locks screen, browser aborts): connection closes, fd closed, no leak after many aborts. Manual check in Task 5 step 6 (fd count stays flat).
5. **Unhot into a name the recorder has since reused** (`hot_hdz_0003.mp4` → `hdz_0003.mp4` already exists): `409 exists`, nothing renamed, including siblings. Test in Task 3: `test_unhot_target_exists`.

---

## File Structure

| File | Responsibility |
|---|---|
| `src/portal/http.c/.h` (modify) | Route classification (+ `HTTP_GALLERY`, `HTTP_API`), full request parser, Range parser, `http_write_head` generic writer |
| `src/portal/auth.c/.h` (create) | Session table, PIN check, lockout, token generation via injected RNG |
| `src/portal/pin.c/.h` (create) | `pin_get()` — the single place the hardcoded PIN lives |
| `src/portal/recordings.c/.h` (create) | Name validation, star parsing, current-clip detection, list JSON, delete, hot rename, open video/thumb |
| `src/portal/api.c/.h` (create) | Route `/api/*` requests to auth/recordings, build `api_resp_t`, write its header |
| `src/portal/main.cpp` (modify) | Body reading, owned heap bodies, file streaming state, idle-timeout refresh, gallery page, env config |
| `src/portal/www/recordings.html` (create) | Gallery page |
| `src/portal/page.h` (modify) | Declare `portal_gallery_html[]` |
| `CMakeLists.txt` (modify) | Embed `recordings.html` |
| `test/portal/test_http.c` (modify), `test_auth.c`, `test_recordings.c`, `test_api.c` (create) | Host unit tests |
| `test/portal/dev_server.c` (create) | Host-only blocking server around `api_handle` for page development and curl checks |
| `test/portal/Makefile` (modify) | New test and dev-server rules |

---

### Task 1: HTTP request parser, Range, generic response writer

**Files:**
- Modify: `src/portal/http.h`, `src/portal/http.c`
- Test: `test/portal/test_http.c`

**Interfaces:**
- Produces:
  ```c
  typedef enum { HTTP_INCOMPLETE, HTTP_PAGE, HTTP_LIVE, HTTP_REDIRECT, HTTP_BAD,
                 HTTP_GALLERY, HTTP_API } http_route_t;           // new values appended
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
  int http_parse_request(const char *buf, size_t len, http_req_t *req); // 0 ok, 1 incomplete, -1 bad
  typedef enum { HTTP_RANGE_NONE, HTTP_RANGE_OK, HTTP_RANGE_UNSAT } http_range_t;
  http_range_t http_parse_range(const char *value, uint64_t size, uint64_t *first, uint64_t *last);
  int http_write_head(char *out, size_t cap, int status, const char *content_type,
                      long long content_length, const char *extra); // extra: "" or CRLF-terminated lines
  ```
  `http_route`: `GET /recordings` (exact, query allowed) → `HTTP_GALLERY`; any method with path `/api` or starting `/api/` → `HTTP_API`; all else unchanged. `http_write_head` emits `HTTP/1.1 <status> <reason>`, `Content-Type` if non-NULL, `Content-Length` if ≥ 0, `Cache-Control: no-store`, `extra`, `Connection: close`, blank line; it uses a 1024-byte scratch (not the 512 of `write_fmt`) and returns -1 if it doesn't fit. Reasons: 200 OK, 204 No Content, 206 Partial Content, 400 Bad Request, 401 Unauthorized, 403 Forbidden, 404 Not Found, 405 Method Not Allowed, 409 Conflict, 413 Payload Too Large, 416 Range Not Satisfiable, 429 Too Many Requests, 500 Internal Server Error, 503 Service Unavailable.

- [ ] **Step 1: Write failing tests** in `test/portal/test_http.c` (keep every existing CHECK):

```c
CHECK(http_route(R("GET /recordings HTTP/1.1\r\n\r\n")) == HTTP_GALLERY);
CHECK(http_route(R("GET /recordings?x HTTP/1.1\r\n\r\n")) == HTTP_GALLERY);
CHECK(http_route(R("HEAD /recordings HTTP/1.1\r\n\r\n")) == HTTP_REDIRECT);
CHECK(http_route(R("GET /recordingsx HTTP/1.1\r\n\r\n")) == HTTP_REDIRECT);
CHECK(http_route(R("DELETE /api/recordings/a.mp4 HTTP/1.1\r\n\r\n")) == HTTP_API);
CHECK(http_route(R("POST /api/auth HTTP/1.1\r\n\r\n")) == HTTP_API);
CHECK(http_route(R("GET /apix HTTP/1.1\r\n\r\n")) == HTTP_REDIRECT);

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

n = http_write_head(out, sizeof out, 206, "video/mp4", 10, "Content-Range: bytes 0-9/100\r\n");
CHECK(n > 0 && memcmp(out, "HTTP/1.1 206 Partial Content\r\n", 30) == 0);
CHECK(strstr(out, "Content-Length: 10\r\n") && strstr(out, "Connection: close\r\n\r\n"));
n = http_write_head(out, sizeof out, 204, NULL, -1, "");
CHECK(n > 0 && !strstr(out, "Content-Length") && !strstr(out, "Content-Type"));
CHECK(http_write_head(out, 20, 200, "text/plain", 0, "") == -1);
```
(`out` NUL-terminate before `strstr`: write with `sizeof out - 1` and set `out[n] = 0`.)

- [ ] **Step 2: Run** `make -C test/portal test_http && test/portal/test_http` — Expected: compile error (undeclared `HTTP_GALLERY`, `http_parse_request`).
- [ ] **Step 3: Implement** in `src/portal/http.c`. Header names case-insensitive; header lines without `:` → -1; values trimmed of leading/trailing spaces; oversize value → field left `""`. `Content-Length` > `LONG_MAX/2` → -2. Range: `strtoull` on digits only, reject signs/spaces.
- [ ] **Step 4: Run** `make -C test/portal run` — Expected: all `PASS` lines, including the unchanged old asserts.
- [ ] **Step 5: Commit** `feat(portal): request parser, range parser, generic head writer`.

---

### Task 2: Auth sessions and PIN

**Files:**
- Create: `src/portal/auth.h`, `src/portal/auth.c`, `src/portal/pin.h`, `src/portal/pin.c`
- Test: `test/portal/test_auth.c`; Modify: `test/portal/Makefile` (add `test_auth` to `TESTS` + rule)

**Interfaces:**
- Produces:
  ```c
  #define AUTH_TOKEN_HEX    32
  #define AUTH_MAX_SESSIONS 8
  #define AUTH_IDLE_MS      (12u * 3600u * 1000u)
  #define AUTH_MAX_FAILS    5
  #define AUTH_LOCKOUT_MS   60000u
  typedef bool (*auth_rand_fn)(uint8_t *buf, size_t n);   // false = RNG failure
  typedef struct { /* sessions[AUTH_MAX_SESSIONS] {token, last_ms, used}, fails, locked_until, rnd */ } auth_t;
  typedef enum { AUTH_OK, AUTH_BAD_PIN, AUTH_LOCKED, AUTH_ERROR } auth_result_t;
  void auth_init(auth_t *a, auth_rand_fn rnd);
  auth_result_t auth_login(auth_t *a, const char *pin_try, const char *pin, uint32_t now_ms,
                           char token[AUTH_TOKEN_HEX + 1]);
  uint32_t auth_retry_after_s(const auth_t *a, uint32_t now_ms);   // 0 if not locked; rounds up
  bool auth_check(auth_t *a, const char *token, uint32_t now_ms);  // refreshes last_ms on success
  void auth_logout(auth_t *a, const char *token);
  bool auth_urandom(uint8_t *buf, size_t n);                        // reads /dev/urandom
  const char *pin_get(void);                                        // pin.c: returns "246810"
  ```
  Time comparisons use `(uint32_t)(now - then)` so the 49-day wrap is harmless. PIN and token compares are constant-time over the stored length (and false on length mismatch). Lockout: the 5th consecutive wrong PIN sets `locked_until = now + AUTH_LOCKOUT_MS`; while locked every call returns `AUTH_LOCKED` without counting; once expired, the fail count restarts at 0; a correct PIN resets it.

- [ ] **Step 1: Write failing tests** `test/portal/test_auth.c` with a deterministic RNG (`fake_rand` fills an incrementing byte counter; a `fail_rand` returns false):
  - `test_login_ok`: `auth_login(&a, "246810", "246810", 0, tok) == AUTH_OK`, `strlen(tok) == 32`, all chars in `[0-9a-f]`, `auth_check(&a, tok, 1)` true.
  - `test_wrong_pin`: `"246811"` → `AUTH_BAD_PIN`; `""` → `AUTH_BAD_PIN`; `"2468100"` → `AUTH_BAD_PIN`.
  - `test_lockout`: 5 wrong → 5th returns `AUTH_BAD_PIN`, 6th (even correct PIN) at `now+1` → `AUTH_LOCKED`; `auth_retry_after_s(&a, now+1) == 60`; at `now + 60000` correct PIN → `AUTH_OK`.
  - `test_fail_reset_on_success`: 4 wrong, 1 right, 4 wrong → still `AUTH_BAD_PIN` (not locked).
  - `test_idle_expiry`: login at 0; `auth_check(tok, AUTH_IDLE_MS - 1)` true; it refreshes, so check at `2*AUTH_IDLE_MS - 2` true; check at `3*AUTH_IDLE_MS` false.
  - `test_lru_eviction`: 9 logins at times 0..8, after `auth_check(first, 8)` → the second token (least recently used) is gone, first still valid.
  - `test_logout`: after `auth_logout`, `auth_check` false; logout of unknown token is harmless.
  - `test_bad_tokens`: `auth_check(NULL)`, `""`, a 31-char prefix of a valid token, the token with one char flipped → false.
  - `test_rng_failure`: `auth_init(&a, fail_rand)` → login returns `AUTH_ERROR`, no session created.
  - `test_wraparound`: login at `0xFFFFFF00`, check at `0x00000100` → true.
- [ ] **Step 2: Run** `make -C test/portal test_auth` — Expected: fails to compile (`auth.h` missing).
- [ ] **Step 3: Implement** `auth.c` and `pin.c` per the interface above.
- [ ] **Step 4: Run** `make -C test/portal run` — Expected: `PASS test_auth` plus all earlier.
- [ ] **Step 5: Commit** `feat(portal): PIN sessions with lockout`.

---

### Task 3: Recordings filesystem module

**Files:**
- Create: `src/portal/recordings.h`, `src/portal/recordings.c`
- Test: `test/portal/test_recordings.c`; Modify: `test/portal/Makefile`

**Interfaces:**
- Produces:
  ```c
  #define REC_NAME_MAX  64
  #define REC_HOT_PREFIX "hot_"
  #define REC_STAR_SUFFIX ".star.txt"
  #define REC_MAX_STARS 64
  typedef struct { char named[REC_NAME_MAX]; char newest[REC_NAME_MAX]; } rec_current_t; // "" = none
  typedef enum { REC_OK, REC_NOT_FOUND, REC_BUSY, REC_EXISTS, REC_IO, REC_NO_DIR } rec_status_t;
  bool rec_name_valid(const char *name);
  int  rec_parse_stars(const char *text, size_t len, int *secs, int max);        // returns count
  void rec_current(const char *dir, const char *now_path, rec_current_t *cur);
  bool rec_is_current(const rec_current_t *cur, const char *name);
  rec_status_t rec_list_json(const char *dir, const rec_current_t *cur, char **json, size_t *len); // malloc'd
  rec_status_t rec_delete(const char *dir, const char *name, const rec_current_t *cur);
  rec_status_t rec_set_hot(const char *dir, const char *name, bool hot, const rec_current_t *cur,
                           char *new_name, size_t cap);
  rec_status_t rec_open_video(const char *dir, const char *name, const rec_current_t *cur,
                              int *fd, uint64_t *size);
  rec_status_t rec_open_thumb(const char *dir, const char *name, int *fd, uint64_t *size);
  ```
  - `rec_current`: if `now_path` missing → both empty. Else `named` = basename of its first line (trimmed); `newest` = valid video with the largest mtime (ties: larger name).
  - Open: `open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC)` then `fstat` must be `S_ISREG`, else `REC_NOT_FOUND`. Video open on a current clip → `REC_BUSY`. Thumb: `<base>.jpg` for a valid video name; the video itself must exist as a regular file (`lstat`), else `REC_NOT_FOUND`.
  - List JSON exactly as the spec's shape: `{"storage":{"free_bytes":N,"total_bytes":N},"recordings":[…]}` with keys in spec order; `storage` from `statvfs(dir)` (`f_bavail*f_frsize`, `f_blocks*f_frsize`); entries are valid regular video files only, ordered hot first then `strcmp`; `stars` from the sibling star file (missing → `[]`); `has_thumb` = sibling `.jpg` is a regular file. Names are validated, so no JSON escaping is needed. Missing dir → `REC_NO_DIR`.
  - Hot: target `hot_<name>` or name with prefix stripped; already in requested state → `REC_OK`, `new_name = name`. Before renaming anything, `lstat` all three target names: any exists → `REC_EXISTS`. Rename video first; then `.jpg` and `.star.txt` if present (the star file follows the new video name: `<newbase>.<ext>.star.txt`).
  - Delete: unlink `<name>`, `<base>.jpg`, `<name>.star.txt` by exact name; missing siblings ignored; missing video → `REC_NOT_FOUND`.

- [ ] **Step 1: Write failing tests** `test/portal/test_recordings.c`. A helper builds a fresh `mkdtemp` dir with `touch(dir, name, bytes)` and `set_mtime(dir, name, t)`.
  - `test_name_valid`: true for `hdz_0001.mp4`, `hot_hdz_0012-Race-1.TS`, `20261129-140211.mp4`, a 63-char valid name; false for `""`, `.hdz.mp4`, `a/b.mp4`, `..`, `../x.mp4`, `%2e%2e.mp4`, `a b.mp4`, `hdz.jpg`, `hdz.mp4.star.txt`, `hdz`, a 64-char name, `hdz.mp4\n`.
  - `test_parse_stars`: `"0:05 star\n1:23 star\n"` → `{5, 83}`; `"bad\n2:00 star"` (no trailing newline) → `{120}`; `"1:75 star\n"` skipped; more than `max` lines → `max`.
  - `test_list_basic`: files `hdz_0002.mp4` (mtime 200), `hot_hdz_0001.ts`, `hdz_0002.jpg`, `hdz_0002.mp4.star.txt` = `"0:10 star\n"`, `notes.txt`, `.hidden.mp4` → JSON contains, in order, `"file":"hot_hdz_0001.ts"` then `"file":"hdz_0002.mp4"`; the second has `"hot":false`, `"stars":[10]`, `"has_thumb":true`, `"mtime":200`; no `notes.txt`, no `.hidden`; contains `"storage":{"free_bytes":`.
  - `test_list_symlink_skipped`: symlink `evil.mp4 -> /etc/passwd` not listed; `rec_open_video` on it → `REC_NOT_FOUND`.
  - `test_list_no_dir`: nonexistent dir → `REC_NO_DIR`.
  - `test_current_named`: now file content `"/mnt/extsd/DCIM/100HDZRO/hdz_0003.mp4"` → `named == "hdz_0003.mp4"`.
  - `test_current_after_rollover`: now file names `hdz_0003.mp4`; dir has `hdz_0003.mp4` (mtime 100) and `hdz_0004.mp4` (mtime 700) → `rec_is_current` true for both; `hdz_0002.mp4` false. Without a now file → all false.
  - `test_delete`: deletes video, jpg, star; leaves `hdz_00010.mp4` (prefix-sharing name) untouched; on a current clip → `REC_BUSY` and files remain; missing → `REC_NOT_FOUND`.
  - `test_hot_roundtrip`: mark `hdz_0002.mp4` → `new_name == "hot_hdz_0002.mp4"` and `hot_hdz_0002.jpg`, `hot_hdz_0002.mp4.star.txt` exist; unmark → back to originals; marking an already-hot clip → `REC_OK`, same name.
  - `test_unhot_target_exists`: `hot_hdz_0003.mp4`, `hot_hdz_0003.jpg`, plus existing `hdz_0003.jpg` → `REC_EXISTS`, all three files unchanged.
  - `test_hot_busy`: current clip → `REC_BUSY`.
  - `test_open_video`: returns an fd and the right size; on current → `REC_BUSY`; `rec_open_thumb` on current → `REC_OK`; thumb missing → `REC_NOT_FOUND`.
- [ ] **Step 2: Run** `make -C test/portal test_recordings` — Expected: fails to compile.
- [ ] **Step 3: Implement** `recordings.c` per the interface.
- [ ] **Step 4: Run** `make -C test/portal run` — Expected: `PASS test_recordings` plus all earlier.
- [ ] **Step 5: Commit** `feat(portal): recordings filesystem ops`.

---

### Task 4: API dispatcher

**Files:**
- Create: `src/portal/api.h`, `src/portal/api.c`
- Test: `test/portal/test_api.c`; Modify: `test/portal/Makefile` (links `http.c auth.c pin.c recordings.c api.c`)

**Interfaces:**
- Consumes: Task 1 `http_req_t`, `http_parse_range`, `http_write_head`; Task 2 `auth_*`, `pin_get`; Task 3 `rec_*`.
- Produces:
  ```c
  #define API_MAX_BODY 1024
  typedef struct {
      auth_t auth;
      const char *rec_dir;
      const char *now_recording;
      const char *pin;
  } api_ctx_t;
  typedef struct {
      int status;
      const char *content_type;   // NULL = none
      char extra[512];            // extra header lines, CRLF-terminated
      char *body; size_t body_len;// malloc'd, or NULL
      int fd;                     // >= 0: stream [file_off, file_off+file_len) from fd
      uint64_t file_off, file_len;
      bool head_only;             // HEAD: header with real Content-Length, no body
  } api_resp_t;
  void api_init(api_ctx_t *c, auth_rand_fn rnd, const char *rec_dir, const char *now_recording, const char *pin);
  void api_handle(api_ctx_t *c, const http_req_t *req, const char *body, size_t body_len,
                  uint32_t now_ms, api_resp_t *out);
  int  api_write_head(const api_resp_t *r, char *out, size_t cap);   // via http_write_head
  void api_resp_free(api_resp_t *r);                                 // frees body, closes fd, idempotent
  ```
  Routes (anything else under `/api` → 404 `not_found`; known path, wrong method → 405 `method`):

  | Route | Auth | Result |
  |---|---|---|
  | `POST /api/auth` body `{"pin":"…"}` | none, needs `X-HDZ` | 200 `{"token":"…"}` + `Set-Cookie`; 401 `auth`; 429 `locked` + `Retry-After: <s>`; 400 `bad_request` (no pin string); 503 `unavailable` on `AUTH_ERROR` |
  | `POST /api/logout` | yes | 204 + `Set-Cookie: hdz_session=; HttpOnly; SameSite=Strict; Path=/; Max-Age=0` |
  | `GET /api/recordings` | yes | 200 list JSON; 503 `no_sd` |
  | `GET\|HEAD /api/recordings/<f>` | yes | 200/206/416 `video/mp4` or `video/mp2t`; `Accept-Ranges: bytes`; 206 adds `Content-Range: bytes a-b/size`; query `download=1` adds `Content-Disposition: attachment; filename="<f>"`; 409 `recording`; 404 |
  | `GET /api/recordings/<f>/thumb` | yes | 200 `image/jpeg`; 404 |
  | `DELETE /api/recordings/<f>` | yes | 204; 409 `recording`; 404 |
  | `POST /api/recordings/<f>/hot` body `{"hot":true\|false}` | yes | 200 `{"file":"<new>"}`; 409 `recording` / `exists`; 404; 400 |

  Order of checks: route match → CSRF (`X-HDZ` on non-GET/HEAD, 403 `csrf`) → auth (401 `auth`, except `/api/auth`) → handler. Token comes from `Authorization: Bearer <t>` first, else the `hdz_session` cookie (parse `;`-separated pairs, exact key). `rec_current` is computed once per request. Body JSON: tiny extractors for one string key and one bool key, tolerant of whitespace; anything else → 400. `download=1` is matched as an exact `&`-separated pair in `req->query`.

- [ ] **Step 1: Write failing tests** `test/portal/test_api.c`. Helper `call(ctx, raw_request, now)` runs `http_parse_request`, passes the body bytes after `header_len`, and returns the `api_resp_t`; helper `login(ctx)` returns a token. Fixture dir as in Task 3.
  - `test_auth_flow`: no `X-HDZ` → 403; wrong pin → 401; right pin → 200, `extra` contains `Set-Cookie: hdz_session=` and `HttpOnly; SameSite=Strict; Path=/; Max-Age=43200`, body has the same token.
  - `test_lockout_429`: 5 wrong then 1 → 429, `extra` contains `Retry-After: 60`.
  - `test_requires_auth`: `GET /api/recordings` without token → 401 `{"error":"auth"}`; with cookie `x=1; hdz_session=<t>` → 200; with `Authorization: Bearer <t>` → 200; with `hdz_session2=<t>` only → 401.
  - `test_csrf`: authed `DELETE` without `X-HDZ` → 403, file still there.
  - `test_list_no_sd`: ctx with nonexistent dir → 503 `{"error":"no_sd"}`.
  - `test_download_full_and_range`: 100-byte `hdz_0001.mp4`: GET → 200, `fd >= 0`, `file_off 0`, `file_len 100`, `Accept-Ranges: bytes`; `Range: bytes=10-19` → 206, `file_off 10`, `file_len 10`, `Content-Range: bytes 10-19/100`; `bytes=200-` → 416 with `Content-Range: bytes */100`, `fd < 0`; `?download=1` → `Content-Disposition: attachment; filename="hdz_0001.mp4"`; `.ts` → `video/mp2t`.
  - `test_head`: `HEAD` → 200, `head_only`, header has `Content-Length: 100`.
  - `test_hostile_paths`: authed GET of `/api/recordings/..%2f..%2fetc%2fpasswd`, `/api/recordings/../x.mp4`, `/api/recordings/a/b.mp4`, `/api/recordings/` → all 404 and `fd < 0`.
  - `test_recording_locked`: now file names `hdz_0001.mp4` → GET, DELETE, hot → 409 `recording`; thumb → 200.
  - `test_hot_and_delete`: hot `{"hot":true}` → 200 `{"file":"hot_hdz_0001.mp4"}`; `{"hot":"yes"}` → 400; DELETE new name → 204, file gone.
  - `test_logout`: after logout, same token → 401; `extra` contains `Max-Age=0`.
  - `test_unknown_and_method`: `GET /api/nope` → 404; `PUT /api/recordings` → 405; `POST /api/recordings` → 405.
  - `test_resp_free_closes_fd`: after `api_resp_free`, `fcntl(fd, F_GETFD) == -1`; calling it twice is safe.
- [ ] **Step 2: Run** `make -C test/portal test_api` — Expected: fails to compile.
- [ ] **Step 3: Implement** `api.c` per the interface.
- [ ] **Step 4: Run** `make -C test/portal run` — Expected: `PASS test_api` plus all earlier.
- [ ] **Step 5: Commit** `feat(portal): recordings REST API`.

---

### Task 5: Wire API and file streaming into the portal

**Files:**
- Modify: `src/portal/main.cpp`, `src/portal/page.h`, `CMakeLists.txt` (portal section, ~line 285)
- Create: `src/portal/www/recordings.html` (placeholder `<!doctype html><title>Recordings</title>` so the build links; Task 6 fills it)

**Interfaces:**
- Consumes: Task 1 `http_route` → `HTTP_GALLERY` / `HTTP_API`, `http_parse_request`; Task 4 `api_*`.
- Produces: `extern const unsigned char portal_gallery_html[]; extern const unsigned int portal_gallery_html_len;` in `page.h`, embedded from `src/portal/www/recordings.html` by a second `add_custom_command` (`-DNAME=portal_gallery_html`, output `portal_gallery.c`, added to `add_executable(portal …)`).

Changes in `main.cpp`:
- `Conn.req` grows to `HTTP_MAX_HEADER + API_MAX_BODY + 1`; `Conn.head` to 1024.
- New fields: `bool body_owned` (free `body` on close), `int file_fd = -1`, `uint64_t file_left`, `uint8_t *chunk` (lazily `malloc(FILE_CHUNK)` for file responses only), `size_t chunk_len, chunk_off`.
- `#define FILE_CHUNK (32 * 1024)`.
- `HTTP_GALLERY` → like `HTTP_PAGE` with `portal_gallery_html`.
- `HTTP_API` → `http_parse_request`; `-1` → close; `content_length == -2` → 400; `> API_MAX_BODY` → 413 `too_large`; keep `CONN_READING` until `req_len >= header_len + max(content_length, 0)`; then `api_handle(&g_api, &req, c->req + header_len, content_length, now_ms(), &resp)`; `api_write_head` into `c->head`; body → `c->body`/`body_owned`; `fd >= 0 && !head_only` → `lseek(fd, file_off)`, `file_left = file_len`, state `CONN_SENDING`. When the head doesn't fit, send 500 instead.
- `conn_flush` for `CONN_SENDING`: after the head and any `body`, while `file_left > 0 || chunk_off < chunk_len`: when the chunk is drained, `read()` up to `download_budget(c, min(FILE_CHUNK, file_left))` bytes; a read error or a 0 return before `file_left == 0` → close. Send as now; a would-block return re-arms write interest. Done → close.
- `static size_t download_budget(Conn *c, size_t want)` returns `want`. It is the throttle hook from the spec; leave a one-line comment naming its purpose.
- `conn_close`: `api_resp`-owned resources released (free owned body, close `file_fd`, free `chunk`).
- Idle timeout: refresh `c->since_ms = now_ms()` whenever `send_some` returns > 0 for a non-live connection, so active downloads survive past 15 s and stalled ones still drop.
- `main()`: `api_init(&g_api, auth_urandom, getenv("HDZ_REC_DIR") ?: "/mnt/extsd/DCIM/100HDZRO", getenv("HDZ_NOW_RECORDING") ?: "/tmp/now_recording", pin_get())`.

- [ ] **Step 1: Add the dev server** `test/portal/dev_server.c`: blocking, one connection at a time, `-p <port>` (default 8080) and the same env vars. It serves `GET /recordings` from `../../src/portal/www/recordings.html` read at request time (so page edits need no rebuild) and `/api/*` through `api_handle` + `api_write_head`, copying file ranges with `read`/`write`; everything else 404. Makefile target `dev_server` (not in `TESTS`).
- [ ] **Step 2: Verify the API end to end with the dev server**:
  ```bash
  mkdir -p /tmp/rec && head -c 1000000 /dev/urandom > /tmp/rec/hdz_0001.mp4
  make -C test/portal dev_server && HDZ_REC_DIR=/tmp/rec HDZ_NOW_RECORDING=/tmp/none test/portal/dev_server -p 8080 &
  curl -si localhost:8080/api/recordings | head -1                          # HTTP/1.1 401
  curl -si -H 'X-HDZ: 1' -d '{"pin":"246810"}' localhost:8080/api/auth       # 200 + Set-Cookie
  T=$(curl -s -H 'X-HDZ: 1' -d '{"pin":"246810"}' localhost:8080/api/auth | sed 's/.*"token":"\([0-9a-f]*\)".*/\1/')
  curl -s -H "Authorization: Bearer $T" -r 0-99 localhost:8080/api/recordings/hdz_0001.mp4 | wc -c   # 100
  curl -s -H "Authorization: Bearer $T" localhost:8080/api/recordings/hdz_0001.mp4 | cmp - /tmp/rec/hdz_0001.mp4 && echo SAME
  ```
  Expected: 401, 200 with cookie, `100`, `SAME`.
- [ ] **Step 3: Integrate into `main.cpp`** as described above, plus the CMake embed and `page.h`.
- [ ] **Step 4: Build for target** — the repo's usual goggle build (see `README.md`), target `portal`. Expected: links with no warnings in the new files. `make -C test/portal run` still all PASS.
- [ ] **Step 5: On the goggle** (portal running, client mode): repeat the Step 2 curls against `http://<goggle-ip>/` on a real clip; also `curl -s http://<goggle-ip>/ | head -1` and `/live` still work without auth; `curl -si http://<goggle-ip>/generate_204` still 404 in client mode.
- [ ] **Step 6: Abort check** — start and kill (`Ctrl-C`) 20 downloads mid-file, then `ls /proc/$(pidof portal)/fd | wc -l` equals the count before. Download one clip fully while a second device watches `/` — note whether the live view freezes (Review Focus 4; result decides whether `download_budget` needs a cap, see spec).
- [ ] **Step 7: Commit** `feat(portal): serve recordings API and gallery page`.

---

### Task 6: Gallery page

**Files:**
- Modify: `src/portal/www/recordings.html` (full page, inline CSS + JS, no external resources)

**Interfaces:**
- Consumes: the Task 4 API. All non-GET requests send `X-HDZ: 1`. Auth via the cookie (`fetch` with default `credentials: "same-origin"`).

Behaviour (copy and layout follow the spec's sketch and "Gallery page" section):
- On load `GET /api/recordings`; 401 → PIN form (numeric input, `inputmode="numeric"`, `autocomplete="one-time-code"`); 429 → "Too many tries — wait N s" from `Retry-After`; success → list.
- Header: "Recordings" + storage `used/total GB` from `storage`.
- Card per clip: thumbnail `<img loading="lazy" src="/api/recordings/<f>/thumb">` (hidden on error), name, size (MB/GB), date only when `new Date(mtime*1000).getFullYear() >= 2020`, hot badge, star count.
- Actions: Play, Download (`<a href="/api/recordings/<f>?download=1">`), Hot toggle, Delete (`confirm("Delete <f>?")`). Unmark asks `confirm("Unmark <f>? Unmarked clips can be deleted automatically when the card fills.")`.
- `recording: true` cards: "REC" badge, only a "Watch live" link to `/`.
- Player: `<video controls playsinline src="/api/recordings/<f>">`, star buttons that set `currentTime`, `error` event → "This browser can't play this clip — download it instead" + download link. `.ts` clips skip straight to that message.
- Any 401 response → back to the PIN form. 409 `exists` on unmark → "A clip with that name already exists". After delete/hot, reload the list.
- Dark theme, mobile-first, matching `index.html` colours.

- [ ] **Step 1: Build the page** against the dev server (`HDZ_REC_DIR` with a few real clips, thumbs and a star file copied from a goggle SD card, plus one fake `.ts`).
- [ ] **Step 2: Check in a phone-sized desktop browser window** (`http://localhost:8080/recordings`): wrong PIN message, lockout message after 5 tries, list renders, an H.264 MP4 plays and star buttons seek, `.ts` shows the download message, download saves the right file, hot/unhot and the unmark warning work, delete removes the card, a `now_recording` fixture shows REC + Watch live and no other actions.
- [ ] **Step 3: Rebuild for target, check on a phone** against the goggle on its AP and in client mode (Android Chrome; iOS Safari if available): the same checklist, plus `/` still plays live without a PIN.
- [ ] **Step 4: Commit** `feat(portal): recordings gallery page`.
