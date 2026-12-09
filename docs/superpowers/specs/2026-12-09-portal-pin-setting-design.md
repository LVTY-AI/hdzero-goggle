# Portal PIN setting — design

Branch: `feature/portal-pin-setting` (stacked on `feature/portal-recordings-gallery`).

## Intent

The portal is private. Its PIN guards recording management (list, download, delete);
live view stays open without a PIN. Today the PIN is hardcoded in `src/portal/pin.c`,
so every goggle running this firmware shares it. Changing a credential is standard
security: the user must be able to see and change the PIN from the goggles, and a
change must persist until the user changes it again.

## Goals

- New top-level **Portal** entry in the goggle main menu.
- One row on it: `PIN  ******`. Behaves exactly like the WiFi password field:
  masked in the menu; clicking opens the shared virtual keyboard pre-filled with the
  current PIN in plain text; preview and edit are the same action.
- Saved on keyboard confirm. No Apply step (a PIN change restarts nothing).
- First boot (no PIN stored): generate a random 6-digit PIN from `/dev/urandom` and save it.
- PIN persists in `setting.ini` across reboots until changed.
- Portal accepts the new PIN on the next login without restart; changing the PIN ends
  all existing portal sessions.
- PIN is alphanumeric, case-sensitive, 4–32 characters (`[A-Za-z0-9]`).

## Non-goals

- No "generate new PIN" control.
- No change to WiFi password editing (plain text on the keyboard is intentional).
- No change to the keyboard widget or the mask behaviour.
- Persistent portal sessions across reboots — later, separate work (see below).

## Constraints

- Live view may show the goggle screen to anyone on the network; the menu value must
  stay masked. Plain text while the keyboard is open is accepted, as for WiFi passwords.
- Main menu is full: `PAGE_PACK_MAX_NUM` is 20 and Goggle 2 registers 20 pages.
  The limit must grow, and the menu must still fit/scroll on screen.
- Portal is a separate process. It reads `/mnt/app/setting.ini` but never writes it
  (the goggle app is the only writer).
- Portal login parser rejects `\` and ends strings at `"` — hence the alphanumeric set.
- Target is Goggle 2 (`HDZ_GOGGLE2=ON`).

## Approaches

- **A. PIN in `setting.ini` `[portal] pin`; portal re-reads on change — chosen.**
  Goggle app stores it like every other setting. Portal `stat`s the file on login and
  on authenticated requests; on mtime change it re-reads the PIN; if the PIN differs
  from the last one seen, it clears all sessions. No IPC, no restart, one source of truth.
  Trade-off: a settings reset/version wipe regenerates the PIN (acceptable).
- B. Dedicated PIN file (e.g. `/data/confs/portal.conf`). Survives settings reset but adds
  a second source of truth and its own atomic-write code. Not chosen.
- C. PIN as portal CLI arg, restart portal on change. PIN visible in `ps`; restart drops
  live viewers. Rejected.

## Design

**Goggle app**
- `g_setting.portal.pin` (char[33]), loaded from `[portal] pin`. If empty or invalid at
  load: generate 6 random digits, save.
- New page `src/ui/page_portal.{c,h}`, registered in `main_menu_init()` (feature-gated
  like `pp_wifi`, i.e. `has_all_features`). Row: label "PIN", masked input, status label.
- Mask helper: move `page_wifi_mask_password()` into shared UI code and reuse it in both pages.
- On keyboard confirm: validate `[A-Za-z0-9]{4,32}`. Valid → save to `setting.ini`,
  re-mask. Invalid → message in the status label (as WiFi does for password length),
  keep the old PIN.
- Page note: PIN protects recording management; live view needs no PIN.

**Portal**
- `pin_get()` reads `[portal] pin` from `/mnt/app/setting.ini` (cached; reload when mtime
  changes). No PIN readable → logins fail (never fall back to a hardcoded PIN).
- When the reloaded PIN differs from the cached one → clear all `auth_t` sessions.
- `api_init()` no longer receives a fixed PIN pointer for production; the test hook
  (`c->pin` override) stays.

**Web**
- `recordings.html` PIN field: drop `inputmode="numeric"` so phones show a full keyboard.

## Left to the builder

- Exact page layout and lang strings, following existing pages.
- How the menu copes with 21 entries (raise `PAGE_PACK_MAX_NUM`; check scrolling).
- Where the shared mask helper lives (`page_common` is the obvious home).
- Unit tests for PIN validation, generation, and portal reload/session clearing
  (existing `test/portal` harness).

## Later: persistent sessions

Sessions live in RAM (8 slots) and the cookie has `Max-Age=43200`, so logins die on
reboot and after 12 h. Sketch: portal persists tokens to its own file
(`/data/confs/portal_sessions`, 0600), written only on login/logout/eviction/PIN change;
loaded on boot; emptied on PIN change; lifetime bounded by cookie `Max-Age`
(uptime clock resets at boot). Open: how long a login should last.
