# Portal Bottom Navigation Bar Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A bottom tab bar (Live, Recordings) on every portal page, shared through `nav.css`/`nav.js`, auto-hiding over the live video.

**Architecture:** `http.c` gets a static-asset table (path + content type) and an `HTTP_STATIC` route; `main.cpp` maps each table entry to its embedded bytes. `nav.js` builds the `<nav>` from a page list and handles auto-hide; each HTML page links the two files.

**Tech Stack:** C (gnu11) / C++ portal server, CMake `embed_file.cmake`, ES5 JavaScript, CSS. Tests: `test/portal/Makefile` (plain C asserts), headless Chromium against `test/portal/dev_server` for the pages.

**Spec:** `docs/superpowers/specs/2026-12-09-portal-bottom-nav-design.md`

## Global Constraints

- JS is ES5 style like the existing pages: `var`, IIFE, `'use strict'`, no modules, no arrow functions, no template literals.
- No icon font, no external resources: icons are inline SVG or Unicode.
- Bar: fixed bottom, three equal-width slots (only Live and Recordings now; Settings is not shown), ≥48 px tall plus `env(safe-area-inset-bottom)`, icon above label.
- Palette: bar `#48233C`, active `#36558F` (from `recordings.css`).
- Live view auto-hide: 3 s after load and 3 s after each tap; hidden = `opacity`/`transform` fade + `pointer-events: none`.
- Firmware target is Goggle 2: build in `build_goggle2` (`HDZ_GOGGLE2=ON`). Do not deploy to or restart the goggle without asking the user.

## Review Focus

- `GET /nav.js?v=2` (cache-busting query) → served as the asset, like `/recordings.css?v=2` today. Test in Task 1.
- Near-miss paths `/nav.jsx`, `/nav.js/`, `/nav` and non-GET `POST /nav.css` → not assets (REDIRECT), same as other unknown paths. Test in Task 1.
- Gallery PIN screen and "No SD card" state: the bar must stay visible (it hangs off `<body>`, not `#main`, which `showPin()`/`render()` empty), so a locked-out user can get back to Live. Checked in Task 2.
- `/recordings/` (trailing slash, already routed to the gallery) → Recordings tab active. Checked in Task 2.
- Live view: the existing document `click`/`touchend` "tap to play" handlers still fire on every tap (nav.js never calls `stopPropagation`/`preventDefault` on document taps), and a tap on the hidden bar only reveals it. Checked in Task 3.

---

### Task 1: Static asset route

Move `/recordings.css` from its own route into a table, and add `/nav.css` and `/nav.js` to it.

**Files:**
- Modify: `src/portal/http.h` (enum, new table + lookup), `src/portal/http.c:52-67`
- Modify: `src/portal/main.cpp:370-375` (serve `HTTP_STATIC`), `src/portal/page.h`
- Modify: `CMakeLists.txt:286-326` (embed `nav.css`, `nav.js`)
- Create: `src/portal/www/nav.css`, `src/portal/www/nav.js` (placeholders here, each a single comment line; filled in Task 2)
- Modify: `test/portal/dev_server.c` (serve every table asset from `src/portal/www/`, and `/` → `index.html`)
- Test: `test/portal/test_http.c`

**Interfaces:**
- Produces:
  ```c
  // http.h
  typedef enum { ..., HTTP_GALLERY_CSS removed, HTTP_STATIC } http_route_t;
  typedef struct { const char *path; const char *content_type; } http_asset_t;
  extern const http_asset_t http_assets[];   // {"/recordings.css","text/css; charset=utf-8"},
                                             // {"/nav.css","text/css; charset=utf-8"},
                                             // {"/nav.js","text/javascript; charset=utf-8"}
  extern const size_t http_asset_count;
  // Index into http_assets for a GET request line whose path (cut at '?') matches exactly; -1 otherwise.
  int http_asset_index(const char *buf, size_t len);
  ```
  `http_route` returns `HTTP_STATIC` exactly when `http_asset_index` ≥ 0.
- `page.h` gains `portal_nav_css[]/_len`, `portal_nav_js[]/_len` (symbol names passed as `-DNAME` to `embed_file.cmake`, output files `portal_nav_css.c`, `portal_nav_js.c`).
- `main.cpp`: a file-local array of `{const unsigned char *data; const unsigned int *len;}` in the same order as `http_assets`, guarded by a `static_assert` on its element count equal to 3; `HTTP_STATIC` writes `http_write_head(..., 200, http_assets[i].content_type, len, "")`.

- [ ] **Step 1: Write failing tests in `test_http.c`**

Replace the two `HTTP_GALLERY_CSS` checks (lines 103-104) and add a test function `test_static_assets`:

```c
CHECK(http_route(R("GET /recordings.css HTTP/1.1\r\n\r\n")) == HTTP_STATIC);
CHECK(http_route(R("GET /recordings.css?v=2 HTTP/1.1\r\n\r\n")) == HTTP_STATIC);
CHECK(http_route(R("GET /nav.css HTTP/1.1\r\n\r\n")) == HTTP_STATIC);
CHECK(http_route(R("GET /nav.js?v=2 HTTP/1.1\r\n\r\n")) == HTTP_STATIC);
CHECK(http_asset_index(R("GET /nav.js HTTP/1.1\r\n\r\n")) >= 0);
CHECK(!strcmp(http_assets[http_asset_index(R("GET /nav.js HTTP/1.1\r\n\r\n"))].path, "/nav.js"));
CHECK(!strcmp(http_assets[http_asset_index(R("GET /nav.css HTTP/1.1\r\n\r\n"))].content_type, "text/css; charset=utf-8"));
CHECK(http_route(R("GET /nav.jsx HTTP/1.1\r\n\r\n")) == HTTP_REDIRECT);
CHECK(http_route(R("GET /nav.js/ HTTP/1.1\r\n\r\n")) == HTTP_REDIRECT);
CHECK(http_route(R("GET /nav HTTP/1.1\r\n\r\n")) == HTTP_REDIRECT);
CHECK(http_route(R("POST /nav.css HTTP/1.1\r\n\r\n")) == HTTP_REDIRECT);
CHECK(http_asset_index(R("POST /nav.css HTTP/1.1\r\n\r\n")) == -1);
CHECK(http_asset_index(R("GET /nav.c")) == -1);   // incomplete line
```

- [ ] **Step 2: Run, expect compile failure** (`HTTP_STATIC`, `http_asset_index` undeclared)

Run: `make -C test/portal test_http && test/portal/test_http`

- [ ] **Step 3: Implement the table and `http_asset_index` in `http.c`; make `http_route` use it in place of the `/recordings.css` branch; update the route comment in `http.h`**

`http_asset_index` reuses `http_route`'s request-line scan (factor the path-extraction into a static helper both call, rather than duplicating it).

- [ ] **Step 4: Run tests, expect pass**

Run: `make -C test/portal run`
Expected: all tests pass, exit 0.

- [ ] **Step 5: Wire up serving.** Placeholder `nav.css`/`nav.js`, CMake embeds, `page.h`, `main.cpp` `HTTP_STATIC` case (delete `HTTP_GALLERY_CSS` case), `dev_server.c` serves `http_assets[i]` from `<self>/../../src/portal/www<path>` and `HTTP_PAGE` from `index.html`.

- [ ] **Step 6: Verify firmware build and dev server**

Run: `cmake --build build_goggle2 --target portal 2>&1 | tail -3`
Expected: builds with no errors or new warnings.

Run: `make -C test/portal dev_server && (test/portal/dev_server -p 8099 & sleep 1; curl -si localhost:8099/nav.js | head -3; curl -si localhost:8099/recordings.css | sed -n 2p; kill %1)`
Expected: `200` with `Content-Type: text/javascript; charset=utf-8`, then `text/css; charset=utf-8`.

- [ ] **Step 7: Commit**

```bash
git add src/portal/http.h src/portal/http.c src/portal/main.cpp src/portal/page.h CMakeLists.txt \
        src/portal/www/nav.css src/portal/www/nav.js test/portal/test_http.c test/portal/dev_server.c
git commit -m "feat(portal): static asset table, serve nav.css and nav.js"
```

---

### Task 2: Nav bar and gallery integration

**Files:**
- Modify: `src/portal/www/nav.js`, `src/portal/www/nav.css`
- Modify: `src/portal/www/recordings.html` (head links), `src/portal/www/recordings.css` (body padding, overlay z-index)

**Interfaces:**
- Consumes: `/nav.css`, `/nav.js` served by Task 1.
- Produces (DOM contract Task 3 relies on):
  - `<nav id="tabs">` appended to `<body>`, children `<a href>` each containing an icon element and a label `<span>`; current page link has `aria-current="page"`.
  - CSS custom property `--tabs-h` on `:root` = bar height without safe area (`56px`); pages pad with `calc(var(--tabs-h) + env(safe-area-inset-bottom))`.
  - Auto-hide is on when `<body>` has attribute `data-autohide`; hidden state is class `tabs-hidden` on `#tabs`.
  - nav `z-index: 10`; page overlays that must cover it use ≥ 20.

- [ ] **Step 1: Write `nav.js`**

Page list:
```js
var PAGES = [
  { href: '/', label: 'Live', icon: /* inline SVG: filled circle (live dot) */ },
  { href: '/recordings', label: 'Recordings', icon: /* inline SVG: 2x2 grid */ }
];
```
Active match: normalise `location.pathname` by stripping one trailing `/` except for `/` itself, then exact compare with `href`. Script is loaded with `defer`, so build immediately (no DOMContentLoaded). Auto-hide logic belongs here too but is exercised in Task 3: when `document.body.hasAttribute('data-autohide')`, add `tabs-hidden` after 3000 ms; on every document `click`/`touchend` (listener registered passively, no `stopPropagation`/`preventDefault`) remove `tabs-hidden` and restart the 3000 ms timer.

- [ ] **Step 2: Write `nav.css`** per Global Constraints and the Interfaces block. Active tab: `#36558F` background or top indicator + white text; inactive text `#bbb`. `.tabs-hidden { opacity: 0; transform: translateY(100%); pointer-events: none; }` with `transition` on both.

- [ ] **Step 3: Integrate gallery.** `recordings.html` head: `<link rel="stylesheet" href="/nav.css">` and `<script src="/nav.js" defer></script>`. `recordings.css`: `body { padding-bottom: calc(var(--tabs-h) + env(safe-area-inset-bottom) + 24px) }` (keeps the existing 24px); `#player` and `#sheet` `z-index: 20`.

- [ ] **Step 4: Verify with headless Chromium**

Run (dev server on 8099 as in Task 1):
```bash
chromium --headless=new --disable-gpu --dump-dom http://localhost:8099/recordings/ | grep -o '<nav id="tabs">.*</nav>'
chromium --headless=new --disable-gpu --window-size=390,844 --screenshot=/tmp/claude-1000/s/752853672153/scratchpad/gallery.png http://localhost:8099/recordings
```
Expected: nav present, `/recordings` link has `aria-current="page"` (trailing-slash URL). Screenshot: bar at the bottom, last tile row clear of it. With the dev server's PIN on (if it has one) or with SD missing, the screenshot still shows the bar.

Also: open a clip in the player (manual check in desktop Chromium at 390×844 device emulation) — player covers the bar; action sheet covers the bar.

- [ ] **Step 5: Commit**

```bash
git add src/portal/www/nav.js src/portal/www/nav.css src/portal/www/recordings.html src/portal/www/recordings.css
git commit -m "feat(portal): bottom tab bar on the recordings gallery"
```

---

### Task 3: Live view integration

**Files:**
- Modify: `src/portal/www/index.html`

**Interfaces:**
- Consumes: Task 2's DOM contract (`#tabs`, `data-autohide`, `tabs-hidden`, `--tabs-h`).

- [ ] **Step 1: Integrate.** Add the two head links, `<body data-autohide>`. Bar over video: in `index.html`'s style, `#tabs { background: rgb(72 35 60 / 0.75); }`. `#status`: `bottom: calc(var(--tabs-h) + env(safe-area-inset-bottom))` so its text never sits under the bar. Video stays full-screen (no padding).

- [ ] **Step 2: Verify with headless Chromium**

```bash
chromium --headless=new --disable-gpu --dump-dom --virtual-time-budget=1000 http://localhost:8099/ | grep -o '<nav id="tabs"[^>]*>'
chromium --headless=new --disable-gpu --dump-dom --virtual-time-budget=4000 http://localhost:8099/ | grep -o '<nav id="tabs"[^>]*>'
```
Expected: first has no `tabs-hidden`, second has `class="tabs-hidden"`. Dump also shows Live link with `aria-current="page"`.

Manual (desktop Chromium, device emulation 390×844 and landscape 844×390): after 3 s bar fades; tap on video shows it and status/tap-to-play still behaves; tap where the hidden bar was does not navigate; tap Recordings while visible navigates to the gallery, Live tab there navigates back.

- [ ] **Step 3: Full build and tests**

Run: `make -C test/portal run && cmake --build build_goggle2 --target portal 2>&1 | tail -3`
Expected: all tests pass; portal builds clean.

- [ ] **Step 4: Commit**

```bash
git add src/portal/www/index.html
git commit -m "feat(portal): auto-hiding tab bar over the live view"
```

On-goggle check (Android captive-portal WebView and phone browser) is for the user to run; ask before deploying.
