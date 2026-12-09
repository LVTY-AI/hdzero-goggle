# Portal bottom navigation bar — design

Date: 2026-12-09 · Size: small change

## Intent

The portal pages can't link to each other: the live view (`/`) and the recordings gallery
(`/recordings`) are separate pages with no way across. Add a bottom tab bar, designed for phones
first, that lets users switch pages and has room for a Settings page later. The most important
client is Android's captive-portal WebView, which has no fullscreen.

## Goals

- Bottom tab bar on every portal page: **Live**, **Recordings**. **Settings** is added once that
  page exists.
- The current page's tab is highlighted.
- Adding a page later means: one HTML file, one entry in the page list, one row in the static file
  table, and one CMake embed line.

## Non-goals

- Keeping the live stream running while the user is on another page (rejected: that is approach C).
- Restyling the gallery itself. That is separate gallery UI work.
- The Settings page itself.

## Anti-goals

- The bar must not permanently cover part of the live video.
- Nothing that breaks in the captive-portal WebView. No ES modules, no newer JS than the current
  pages use (ES5 style, `var`).

## Approaches

- **A. Shared `nav.css` + `nav.js`, plus a static file table in `http.c` (chosen).** One copy of
  the nav code. Settings becomes a table row instead of another hard-coded `if` and enum value.
- B. Copy the nav markup and CSS into each page. No routing work, but three copies drift apart.
- C. A single-page app that keeps the live stream running while the user browses. Requires a
  rewrite merging the two pages' state, and keeps the radio and encoder busy (WiFi is already
  near its ~30 Mbit/s limit). Rejected.

## Design

**Assets.** New `src/portal/www/nav.css` and `nav.js`, embedded with `cmake/embed_file.cmake` the
same way as the existing pages and declared in `page.h`.

**Routing.** Replace the per-file `HTTP_GALLERY_CSS` branch with a static asset route: `http_route`
returns `HTTP_STATIC` for any path found in a table of `{path, content-type, data, len}`
(`/nav.css`, `/nav.js`, `/recordings.css`). `main.cpp` serves the table entry. HTML pages keep
their existing routes. Update `test_http.c`, and `dev_server.c` so it serves the new assets from
disk.

**Page list.** `nav.js` holds `[{href:'/', label:'Live', icon}, {href:'/recordings', label:'Recordings', icon}]`.
It builds `<nav id="tabs">` from that list, marks the entry matching `location.pathname` with
`aria-current="page"`, and appends the nav to `<body>`. Each page adds a stylesheet link and a
`<script src="/nav.js" defer>`. Icons are inline SVG or Unicode, with no icon font.

**Layout (nav.css).** Fixed at the bottom, three equal-width tabs, each at least 48 px tall
including `env(safe-area-inset-bottom)`, with the icon above the label. Uses the gallery palette
(`#48233C` bar, `#36558F` active).

**Gallery.** Bottom padding on `body` equal to the bar's height, so the last row of tiles can be
reached. The full-screen player and the action sheet stack above the bar (higher `z-index`).

**Live view.** The bar sits over the video, semi-transparent. It hides 3 s after the page loads
and 3 s after each tap. A tap anywhere shows it again (the tap still triggers the existing
"tap to play"). Hiding is a class toggle that fades with `opacity`/`transform`. While hidden the
bar has `pointer-events: none`, so the first tap on a hidden bar only shows it and doesn't switch
pages. The `#status` text must not sit under the bar.

**Existing links.** The gallery's "Watch live" links (`/`) stay as they are.

## Left to the builder

- Exact icons, and the fade duration.
- Whether auto-hide is turned on by a `data-autohide` attribute on `<body>` or by checking the
  path in `nav.js`.
