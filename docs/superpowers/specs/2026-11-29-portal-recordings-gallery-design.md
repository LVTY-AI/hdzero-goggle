# Portal recordings gallery — design

Date: 2026-11-29
Status: approved
Builds on: `2026-11-07-captive-portal-live-view-design.md`
Background research: `docs/research/2026-11-29-portal-rest-api-research.md` (untracked)

## Intent

The pilot wants to browse, watch, download and manage the goggle's DVR recordings
from a phone, over the goggle's WiFi, without pulling the SD card. This is the
first slice of a larger goal: a smartphone app that shows the live stream, manages
recordings and changes goggle settings. The gallery is built as a **JSON API plus a
plain web page** that is the API's first client; the future phone app will use the
same API.

Recordings are more sensitive than the live feed, so this slice also introduces
authentication, which every later non-live feature (settings, etc.) will reuse.

## Usage context

- Primary: phone joined to the goggle's own AP (already configured), or goggle in
  client (STA) mode on the pilot's network, phone on the same network. A real
  browser tab, opened by typing/bookmarking the goggle's IP.
- Captive-portal popup is a side case. Its mini-browser cannot download files;
  nothing special is built for it beyond the page working for viewing.

## Goals

- `GET /recordings` serves a gallery page: PIN login, then a list of clips with
  thumbnails, size, date, hot flag and star markers.
- Download any clip (full file, resumable).
- Play a clip in the browser where the browser can decode it (see constraints).
- Delete a clip (video + thumbnail + star file).
- Mark / unmark a clip as hot.
- Show SD card free / total space.
- PIN-based authentication for everything except the live feed.

## Non-goals

- Settings, record start/stop, SD format/repair, firmware — later slices (they need
  a command channel into the main app; see research doc).
- Any change to the main goggle app (`HDZGOGGLE`) or the `record` process.
- Transcoding / remuxing on the goggle (TS → MP4, H.265 → H.264).
- Generated / displayed PIN on the goggle screen (prod feature, later). This slice
  uses a hardcoded PIN behind one function.
- TLS.
- Bulk operations (multi-select delete/download), upload, rename to arbitrary names.
- Native phone app.

## Anti-goals

- **`/live` and `/` must stay unauthenticated** — the live feed is for quick sharing
  with strangers. Adding auth there is a regression.
- No recording data, thumbnail, filename or SD stat may be reachable without a valid
  session — including via path tricks (`..`, `/`, encoded slashes, symlinks).
- Must never delete or rename the clip currently being recorded.
- Must not degrade `/live` for connected viewers while someone downloads. (If it
  does on hardware, the fallback is a file-I/O worker thread — see Approaches.)
- Must not crash or wedge the portal on malformed / hostile requests (the portal is
  reachable by anyone on the network).

## Constraints (from the codebase)

- **Server:** `portal` (`src/portal/main.cpp`), single-threaded on the live555
  `BasicTaskScheduler`, port 80, max 32 connections, `Connection: close` per
  request, 15 s idle timeout for non-live connections.
- **HTTP parsing:** `src/portal/http.c` reads only the request line; GET only; three
  routes (`/`, `/live`, everything else → redirect or 404). Has unit tests in
  `test/portal/test_http.c` (host-built via `test/portal/Makefile`).
- **Page embedding:** `src/portal/www/index.html` is embedded at build time via
  `cmake/embed_file.cmake` into `portal_page_html[]`. A second page uses the same
  mechanism.
- **Recordings directory:** `/mnt/extsd/DCIM/100HDZRO/` (`REC_diskPATH` +
  `REC_packPATH`, `src/record/record_definitions.h`). Per clip:
  - video: `<base>.mp4` or `<base>.ts`, `<base>` = `hdz_NNNN` or `hdz_NNNN-<label>`
    (ELRS naming) or date-based; hot clips are prefixed `hot_`
  - thumbnail: `<base>.jpg` (320×180 JPEG)
  - stars: `<base>.<ext>.star.txt`, one line per star, format `%u:%02u star` (m:ss)
- **Currently recording:** `/tmp/now_recording` exists while `record` is
  recording and is removed on stop (`src/record/main.c`). It names the clip
  written at record start but is **not refreshed on segment rollover** (every
  `packDuration`, default 10 min; see the comment on `record_rollingCurrentClip`).
  So the portal treats a clip as "recording" when either (a) it is named in
  `/tmp/now_recording`, or (b) `/tmp/now_recording` exists and the clip is the
  video file with the newest mtime. *(Planning-time correction, my call: the
  record process stays unchanged.)*
- **Goggle UI parity:** listing/hot/delete in `src/ui/page_playback.c`
  (`walk_sdcard`, `mark_video_file`, `delete_video_file`). The UI skips files
  < 5 MB, sorts hot clips first then by name, and only marks hot (no unmark).
  Its hot rename is `<base>` → `hot_<base>` for all three files.
- **Codecs:** HDZero 720p60 and analog recordings are **H.265** (~24 Mbps at normal
  bitrate); HDZero 1080p30/24 and 540p90 are **H.264** (~34 Mbps). Container is MP4
  or TS per user setting (`src/core/dvr.c`, `dvr_update_record_conf`).
  Consequences: TS does not play in any phone browser; H.265 MP4 plays in iOS
  Safari and in Android Chrome only on devices with a hardware HEVC decoder.
  Bitrates likely exceed real goggle WiFi throughput, so in-browser playback may
  buffer. **Download is the reliable path; playback is best-effort.**
- **Rolling recording** (`src/record/rolling.c`) can delete the oldest clips at any
  time; any listing may be stale.
- **AP security:** hostapd is written with `wpa=3`, `wpa_pairwise=TKIP`
  (`src/ui/page_wifi.c`). Out of scope here, noted as a follow-up (switch to CCMP).

## Approaches considered

| | Approach | Trade-off |
|---|---|---|
| **A (chosen)** | Extend the portal's existing event loop: real request parser, API routes, auth, non-blocking chunked file streaming through the same send path `/live` uses. | One process, one port, same-origin page + API, reuses working connection code. Needs a real HTTP parser. Slow SD reads could briefly stall `/live`. |
| B | A + worker thread(s) for SD file I/O. | Isolates `/live` from slow card reads; introduces threads and locking into a lock-free codebase. **Kept as the fallback if A stutters on hardware.** |
| C | Busybox `httpd` 1.27.2 (bundled) + CGI on a second port. | Range/static serving for free; but Basic auth only (PIN resent every request), cross-origin with the portal, shell CGI for delete/rename, another daemon to manage. Rejected. |

User picked **A**.

## Design

### Authentication

- **PIN:** for this slice a hardcoded constant (6 digits), returned by a single
  `pin_get()` function so the prod version (goggle-generated, shown on screen,
  persisted) only replaces that function.
- **Login:** `POST /api/auth` with the PIN → on success the server creates a
  random session token (≥128 bits from `/dev/urandom`) and returns it both as a
  cookie and in the JSON body (the body is for the future phone app).
- **Cookie:** `HttpOnly; SameSite=Strict; Path=/`. No `Secure` (no TLS).
- **Authenticated requests** carry either the cookie or
  `Authorization: Bearer <token>`.
- **CSRF:** state-changing requests (`DELETE`, `POST` other than `/api/auth`) also
  require a custom request header (e.g. `X-HDZ: 1`), which a cross-site form cannot
  send. Together with `SameSite=Strict` this is sufficient.
- **Sessions:** held in memory only; lost on portal restart (WiFi off/on, reboot) —
  acceptable, user just re-enters the PIN. Small fixed table; when full, evict the
  least recently used. Sessions expire after a period of inactivity.
- **Brute-force limit:** after a small number of consecutive wrong PINs, reject all
  login attempts (correct or not) for a cooldown period, answering `429` with
  `Retry-After`. Global, not per client (cheap and adequate for a 6-digit PIN on a
  personal device).
- **Logout:** `POST /api/logout` drops the session.
- **Unauthenticated access** to any `/api/*` route other than `/api/auth` → `401`
  JSON. `/`, `/live`, `/recordings` (the page shell, contains no data) stay open.
- **Accepted risk:** no TLS, so anyone sniffing the same network can capture the
  PIN at login or a token afterwards. On the goggle's AP this is limited by WPA; in
  client mode it is the pilot's network. Not NSA-grade, by design.

### API

All JSON responses are `application/json`. Clips are identified by their **video
filename** (e.g. `hot_hdz_0012.mp4`), passed as a single path segment.

| Method & path | Purpose | Responses |
|---|---|---|
| `POST /api/auth` | body `{"pin":"123456"}` → session | 200 `{"token":…}` + Set-Cookie; 401 wrong PIN; 429 locked out |
| `POST /api/logout` | end session | 204 |
| `GET /api/recordings` | list clips + storage | 200 (below); 503 if SD not mounted |
| `GET /api/recordings/<file>` | video bytes, `Range` supported | 200 / 206 / 416; `?download=1` adds `Content-Disposition: attachment` |
| `GET /api/recordings/<file>/thumb` | thumbnail JPEG | 200; 404 if none |
| `DELETE /api/recordings/<file>` | delete video + thumb + stars | 204; 409 if currently recording; 404 |
| `POST /api/recordings/<file>/hot` | body `{"hot":true\|false}` → rename | 200 `{"file":"<new name>"}`; 409 if recording or target name exists; 404 |

List response shape:

```json
{
  "storage": { "free_bytes": 0, "total_bytes": 0 },
  "recordings": [
    {
      "file": "hot_hdz_0012.mp4",
      "ext": "mp4",
      "size": 123456789,
      "mtime": 1764432000,
      "hot": true,
      "stars": [83, 140],
      "has_thumb": true,
      "recording": false
    }
  ]
}
```

- `stars` = seconds from the start, parsed from the `.star.txt` file.
- `recording` = rule above (named in `/tmp/now_recording`, or newest clip while it exists).
- Order: hot first, then by name (same as goggle UI).
- Include clips < 5 MB too (the goggle UI hides them; the phone shows them, marked
  by size, so the user can clean them up).

**Filename validation** (every `<file>`): single segment, no `/` or `\` (also after
percent-decoding), no leading `.`, characters limited to `[A-Za-z0-9._-]`, extension
`mp4` or `ts` (case-insensitive), length-capped; the resolved path must be a regular
file (not a symlink) directly inside the recordings directory. Anything else → 404.

**Hot / unhot** (unhot: user decision): mark = rename `<base>` → `hot_<base>` for video, `.jpg` and
`.star.txt`; unmark = strip the prefix. Refuse with 409 if any target name already
exists (the recorder may have reused the index after an earlier mark). Video file is
renamed first; missing siblings are skipped. Unmark is always allowed by the API;
the **page** asks for confirmation with a warning that unmarked clips can be deleted
automatically by rolling recording when the card fills (`rolling.c` skips only
`hot_` files).

**Delete:** unlink the three files explicitly by name (not a glob).

**Clip being recorded** *(my call)*: listed, with `recording: true`; thumbnail
allowed; **download / play / delete / hot all refused with 409**. An MP4 still being
written has no `moov` box and its size keeps changing, so a download would not play.
The page shows it locked with a "REC" badge and a **"Watch live"** action that
opens the live viewer (user decision). It links to `/` — the viewer page — not the raw
`/live` stream, which a browser tab can't play on its own.

**HEAD** *(my call)*: `HEAD` is supported on `/api/recordings/<file>` (same headers,
no body). Download managers and some players send it. Every other non-GET request
outside `/api/*` keeps today's behaviour (redirect / 404), so the existing
`test_http.c` assertions (`HEAD /`, `POST /live` → redirect) still hold.

**Goggle playback page open at the same time** *(my call)*: accepted, no detection.
`page_playback_enter()` rescans the card on every entry. While the page is open,
its cached list can go stale after a portal delete or rename. Its own `mv`/`rm` then
fail without crashing. Leaving and re-entering the page fixes it.

**Dates** *(my call)*: the server sends `mtime` as-is. The page shows the date and
time only when the year is ≥ 2020. Otherwise (clock never set) it shows no date,
and the file name carries the order.

### HTTP layer changes

- Replace the request-line-only router with a parser that extracts method, path,
  query, and the headers needed (`Range`, `Content-Length`, `Content-Type`,
  `Cookie`, `Authorization`, `X-HDZ`), and reads a small request body (cap a few
  KB; JSON bodies are tiny).
- Existing behaviour for `/`, `/live` and the captive-portal redirect / 404 must be
  preserved exactly (existing tests keep passing).
- File responses stream from an open fd in chunks, driven by socket writability,
  so one download never blocks the event loop on a full socket. The idle timeout
  must not kill active downloads (only idle ones).
- `Range`: single range only (`bytes=a-b`, `a-`, `-n`); multi-range → serve 200 full.
- Shape the file-send path so it can be throttled and give way to `/live` *(my
  call)*. If `/live` stutters during a download on hardware, the first fix is a
  per-download rate cap or sending `/live` first. Moving file reads to a worker
  thread (approach B) comes only if that is not enough. "Stutter" means a viewer
  sees visible freezes or growing delay while one full-speed download runs.
- Keep `Connection: close` (simple; browsers open parallel connections for
  thumbnails — the 32-connection cap is enough for a gallery page).

### Gallery page (`/recordings`)

- One self-contained HTML file with inline CSS + JS, no framework, no build step,
  embedded like `index.html`. Vanilla `fetch`.
- States: PIN entry → list → (optional) player.
- List: grid/list of cards — thumbnail, name, size, date, hot badge, star count,
  "recording" lock. Storage bar at top. Actions per clip: Play, Download, Hot
  toggle, Delete (with confirm).
- Player: `<video src="/api/recordings/<file>">` with star markers as jump buttons
  below it. If the video errors (TS, unsupported HEVC), show "This browser can't
  play this clip — download it instead" with the download button.
- On `401` anywhere → back to PIN entry.
- Mobile-first layout; dark theme to match the viewer page.

Text sketch:

```
┌──────────────────────────────┐
│ Recordings      12.3/29.7 GB │
├──────────────────────────────┤
│ [thumb] ★ hot_hdz_0012.mp4   │
│         812 MB · 29 Nov 14:02│
│         ★2  [▶] [⇩] [♨] [🗑] │
├──────────────────────────────┤
│ [thumb]   hdz_0013.ts  ● REC │
│         1.2 GB · 29 Nov 14:20│
│         [Watch live]         │
└──────────────────────────────┘
```

### Testing

- Host unit tests (extend `test/portal/`): HTTP parser (methods, headers, Range
  forms, body limits, malformed input), filename validator (traversal / encoding
  attempts), star-file parser, session table (create, lookup, expiry, eviction),
  lockout logic, JSON list builder against a fixture directory.
- Emulator / host run: portal against a fixture recordings dir (path overridable
  for tests, like `HDZ_MEDIA_DIR` in `page_playback.c`).
- On hardware: download a large clip while a second phone watches `/live`; check
  `/live` does not stutter (decides A vs B). Test hot/unhot and delete while the
  goggle UI is closed and while recording.

## Left to the builder

- Exact PIN value, session table size, inactivity timeout, lockout count and
  cooldown, chunk size, body size cap.
- Code organisation inside `src/portal/` (new modules for auth, recordings, JSON).
- How the recordings directory path is overridden for tests.
- Page visual details within the sketch above.

## Follow-ups (not in this slice)

- Goggle-generated PIN shown on screen + persisted; "forget all sessions" action.
- Switch hostapd to `wpa_pairwise=CCMP`.
- Main-app command channel → record start/stop, star, settings, SD format.
- Remux TS → MP4 on the phone app side for playback.
