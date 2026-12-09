# Recordings gallery redesign

Short design (small change). Follows `2026-11-29-portal-recordings-gallery-design.md`; API unchanged.

## Intent
The list-style gallery is disliked. Replace it with the tile grid from the user's mockup
(`src/portal/www/test.html` + uncommitted `recordings.css`), mobile-first.

## Goals
- Tile grid: thumbnail fills a 16:9 tile; top bar with indicators (hot ♨, ★ count); bottom
  translucent bar with name + meta (size · date); ⋮ button top-right.
- Tap 1 selects tile (`.recording.selected` border) and overlays a ▶ button. Tap 2 (on ▶ or the
  selected tile) opens the player. Only one tile selected at a time.
- ⋮ opens a bottom sheet with the clip's actions.
- Player: full-screen in-page overlay with video, ★ jump buttons, ✕ close.

## Non-goals
- New API endpoints (no rename). PIN/auth flow, storage bar, error messages behave as today.

## Constraints
- Page is embedded in firmware (`page.h`): plain JS/CSS, no libraries, keep it small.
- `.ts` cannot play in browsers. Recording-in-progress clips cannot be played or mutated.

## Approaches
- **Chosen:** rewrite `recordings.html`/`recordings.css` in place; one shared sheet element and
  one player overlay, both built in vanilla JS.
- Rejected: framework (firmware size); separate pages for player/menu (reloads, PIN round-trip);
  native player via raw URL (loses ★ jumps); inline player under tile (breaks grid).

## Decided
- Palette from mockup CSS (`#2a1417` bg, `#36558F`, `#E50415`, `#40376E`, `#48233C`).
- Sheet actions: Download, Mark/Unmark hot (unmark confirms, as today), Delete (red, confirms).
  Sheet header shows file name.

## Builder's calls (proposed by Claude, accepted)
- RWD: `grid-template-columns: repeat(auto-fill, minmax(…, 1fr))` — 2 cols on phones, 3–4 wider;
  drop 720px body cap (or widen it).
- Tapping another tile moves the selection; ⋮ does not select.
- Sheet: dimmed backdrop, tap backdrop to close; on desktop same sheet, centered, max-width.
- Player closes on ✕ and on browser/Android back (`history.pushState` + `popstate`).
- Recording tile: red REC badge; tap opens live view (`/`); sheet offers only "Watch live".
- `.ts` tile: overlay reads "Download to play"; tap 2 downloads.
- ★ indicator only when stars exist, shows count; hot indicator only when hot.
- Missing/failed thumbnail: plain tile background.
- Remove `test.html` and dead old-list CSS (`.card`, `.thumb`, `.badge`, old `.hot` clash).
