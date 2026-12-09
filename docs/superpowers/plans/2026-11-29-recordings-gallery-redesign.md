# Recordings Gallery Redesign Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Replace the list-style recordings gallery with the mockup's tile grid, tap-to-select/play, ⋮ bottom-sheet actions and a full-screen player.

**Architecture:** Rewrite `src/portal/www/recordings.html` (inline vanilla JS) and `src/portal/www/recordings.css` in place. One shared sheet element and one player overlay, created once and reused. API, PIN flow, storage bar and error copy are unchanged.

**Tech Stack:** Plain HTML/CSS/ES5-style JS (existing page style: IIFE, `'use strict'`, `el()`/`btn()` helpers). Host dev server `test/portal/dev_server` for checking.

**Spec:** `docs/superpowers/specs/2026-11-29-recordings-gallery-redesign-design.md`

## Global Constraints

- No libraries, no external resources; page is embedded in firmware via `cmake/embed_file.cmake`.
- Keep existing API usage exactly: `X-HDZ: 1` on non-GET, `/api/recordings`, `/api/recordings/<f>`, `/<f>/thumb`, `/<f>/hot` (POST `{hot}`), DELETE `/<f>`, `?download=1`.
- Keep existing copy: PIN form, "Too many tries — wait N s", "Wrong PIN", "No SD card", "No recordings", "Connection problem", "Failed (N)", 409 messages, unmark confirm text, `Delete <f>?` confirm.
- Palette: bg `#2a1417`, `#36558F` (selection), `#E50415` (REC/delete), `#40376E` (tile border), `#48233C` (bars, 60% alpha).
- Tiles `aspect-ratio: 16/9`. Grid `repeat(auto-fill, minmax(150px, 1fr))` → 2 cols at 360px phone width; body cap widened to `1200px`.

## Review Focus

1. Long file names (`hot_hdz_000123_very_long.mp4`) in a 2-col phone tile: name must ellipsis on one line, not push meta off the tile.
2. Tapping ⋮ must not also select the tile or open the player (event propagation).
3. Player open → Android back closes player, stays on page; ✕ then back must not leave a dangling history entry that closes nothing twice (✕ calls `history.back()` when it pushed state).
4. Action from sheet (hot/delete) → list reloads → sheet must be closed and selection cleared, not pointing at a removed tile.
5. Re-render (after mutate or PIN re-auth) while the player is open: player keeps playing, untouched; reload must not reset it.

---

## File Structure

| File | Responsibility |
|------|----------------|
| `src/portal/www/recordings.css` (rewrite) | Header/bar/msg/PIN form kept; grid, tile, overlay, sheet, player styles; old `.card/.thumb/.info/.badge/.acts/#player/#stars` rules removed |
| `src/portal/www/recordings.html` (rewrite markup + JS render part) | `#grid`, `#sheet`, `#player` containers; `tile()`, selection, `openSheet()`, `openPlayer()` |
| `src/portal/www/test.html` (delete) | Mockup, superseded |

Checking setup used by every task:
```bash
cd test/portal && make dev_server
mkdir -p /tmp/rec   # copy a few real .mp4 + thumbs + star files from an SD card, one fake .ts, one hot_ clip, one long name
HDZ_REC_DIR=/tmp/rec HDZ_NOW_RECORDING=<one clip name> ./dev_server -p 8080
```
Open `http://localhost:8080/recordings` in Chromium devtools device mode (360×800) and at desktop width.

---

### Task 1: Tile grid and selection

**Files:**
- Modify: `src/portal/www/recordings.css`, `src/portal/www/recordings.html`
- Delete: `src/portal/www/test.html`

**Interfaces:**
- Produces (in the IIFE): `tile(c) -> HTMLElement` (`.recording`, `dataset.file = c.file`); `select(t)` (toggles `.selected`, one at a time; `select(null)` clears); `activate(c)` — called on tap of selected tile / ▶; Task 1 stub: `say('Play ' + c.file)`; `menu(c)` — called by ⋮; Task 1 stub: no-op. `render(j)` fills `#grid` (`.container` class).

Tile markup (from mockup, class names kept):
```
.recording[.selected]
  .thumbnail (div, background-image from url(f)+'/thumb' if c.has_thumb)
  .topbar: .indicator.hot "♨" (if c.hot) · .indicator.star "★N" (if c.stars.length) · .indicator.rec "REC" (if c.recording)
  button.more-menu "⋮" (aria-label "Actions for <f>"), absolute top-right, ≥40px hit area
  .play overlay (shown only when .selected): "▶" / "Download to play" for .ts / "Watch live" for recording
  .bottombar: .name (one line, ellipsis) · .meta (size · when)
```

- [ ] **Step 1: Rewrite CSS** — drop old list rules and the old `.hot` badge clash (indicator `.hot` stays), add `.container` grid per Global Constraints, `.recording` with `aspect-ratio:16/9`, `.thumbnail` `position:absolute; inset:0`, `.play` centered overlay hidden unless `.recording.selected`, `.more-menu`, `.indicator.rec` in `#E50415`.
- [ ] **Step 2: Rewrite `render`/`card` → `tile`** with tap logic: tap on unselected → `select(t)`; tap on selected or `.play` → `activate(c)`; ⋮ → `e.stopPropagation(); menu(c)`. `activate` for recording → `location.href='/'`; for `.ts` → navigate to `url(f)+'?download=1'`; else Task 3 player (stub now). Tap outside any tile → `select(null)`. Delete `test.html`.
- [ ] **Step 3: Check** at 360px and 1280px: 2 cols on phone, 4+ on desktop; tiles 16:9; missing thumb shows plain tile; long name ellipsizes (Review Focus 1); ♨/★N/REC indicators only when applicable; first tap selects with blue border + ▶, second tap shows stub message; tapping another tile moves selection; ⋮ does not select (Review Focus 2); PIN form, wrong PIN and storage bar still work.
- [ ] **Step 4: Commit** `feat(portal): gallery tile grid with tap-to-select`

### Task 2: Actions bottom sheet

**Files:**
- Modify: `src/portal/www/recordings.css`, `src/portal/www/recordings.html`

**Interfaces:**
- Consumes: `menu(c)` hook, `mutate(p, method, body)` (existing), `link()`, `btn()`, `select()`.
- Produces: `openSheet(c)`, `closeSheet()`. Single `#sheet` (backdrop `#sheet` + panel `.panel`) in markup, `hidden` by default.

- [ ] **Step 1: Markup + CSS** — `<div id="sheet" hidden><div class="panel"></div></div>` after `#grid`. Backdrop fixed full-screen `rgb(0 0 0/50%)`; panel fixed bottom, full width, `max-width:480px`, centered, top radius `0.66rem`, bg `#48233C`, `padding-bottom: env(safe-area-inset-bottom)`, slide-up transition. Buttons full-width, ≥48px tall.
- [ ] **Step 2: `openSheet(c)`** — panel content: header = file name; then for `c.recording`: only "Watch live" (`link('Watch live','/')`); else Download (`link(…, url(f)+'?download=1', true)`), "Mark hot"/"Unmark hot" (same confirm + `mutate` as today), Delete (`.del`, same confirm). Every action calls `closeSheet()` first. Backdrop tap (target === `#sheet`) and Escape close it. `menu = openSheet`.
- [ ] **Step 3: `mutate` success path** — `closeSheet(); select(null);` before `load()` (Review Focus 4).
- [ ] **Step 4: Check**: ⋮ opens sheet at phone width (bottom, full width) and desktop (centered, capped); backdrop/Escape close; Download saves right file; Mark hot → tile gets ♨ and name gains `hot_`; Unmark shows warning confirm; Delete confirm removes tile; recording tile sheet has only Watch live; 409 messages still appear in `#msg`.
- [ ] **Step 5: Commit** `feat(portal): bottom-sheet actions on gallery tiles`

### Task 3: Full-screen player

**Files:**
- Modify: `src/portal/www/recordings.css`, `src/portal/www/recordings.html`

**Interfaces:**
- Consumes: `activate(c)` hook, `mmss()`, `btn()`, `link()`.
- Produces: `openPlayer(c)`, `closePlayer()`. Single `#player` overlay in markup, `hidden` by default, outside `#main`/`#grid` so `render` never touches it (Review Focus 5).

- [ ] **Step 1: CSS** — `#player` fixed `inset:0`, bg `#000`, flex column, z-index above sheet; top row: file name + ✕ button; `video` `flex:1; width:100%; min-height:0; object-fit:contain`; bottom `#stars` row of `★ m:ss` buttons, horizontally scrollable, `padding-bottom: env(safe-area-inset-bottom)`.
- [ ] **Step 2: `openPlayer(c)`** — fill and unhide `#player`, `<video controls playsinline autoplay src=url(f)>`, star buttons seek + play (existing behaviour), `video.onerror` → existing fallback copy "This browser can't play this clip — download it instead" + Download link. `history.pushState({player:1}, '')`; set flag `pushed = true`. `activate` (non-ts, non-recording) → `openPlayer(c)`.
- [ ] **Step 3: `closePlayer()` + back** — `closePlayer()` pauses, removes `src` (`removeAttribute('src'); load()` to stop download), empties and hides `#player`. ✕ → `if (pushed) history.back(); else closePlayer();`. `popstate` → `if (pushed) { pushed = false; closePlayer(); }` (Review Focus 3).
- [ ] **Step 4: Check**: second tap opens full-screen player that autoplays; ★ buttons seek; ✕ closes and back afterwards leaves the page normally (one entry only); Android back (or browser Back) closes player, stays on gallery; unplayable clip shows fallback; `.ts` second tap downloads instead; rotate phone → video fills landscape.
- [ ] **Step 5: Commit** `feat(portal): full-screen gallery player`

### Task 4: On-device check

- [ ] **Step 1: Build for target** (normal firmware build; page re-embedded by `embed_file.cmake`), flash, open `/recordings` on Android Chrome (iOS Safari if available) via AP and client mode. Run Task 1–3 checklists; plus `/` still plays live without PIN, page loads after PIN with real SD card thumbnails.
- [ ] **Step 2: Fix anything found, commit** `fix(portal): …` per fix.
