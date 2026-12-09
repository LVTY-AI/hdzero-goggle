# Portal PIN Setting Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Replace the hardcoded portal PIN with a per-goggle PIN stored in `setting.ini`, viewable/editable from a new "Portal" goggle menu page, picked up live by the portal process.

**Architecture:** Goggle app owns the PIN (`[portal] pin` in `setting.ini`): a small core module validates/generates/loads it, a new menu page edits it with the shared keyboard exactly like the WiFi password. The portal process never writes the file; `pin.c` re-reads it when the file identity changes and bumps a generation counter when the PIN value changes, which makes the API drop all sessions.

**Tech Stack:** C (gnu11), LVGL 8 menu pages, minIni, host `make` test harnesses under `test/`.

**Spec:** `docs/superpowers/specs/2026-12-09-portal-pin-setting-design.md`

## Global Constraints

- PIN charset `[A-Za-z0-9]`, case-sensitive, length 4–32. Buffer `char[33]`.
- First-boot / invalid stored PIN → random 6 **digits** from `/dev/urandom`, saved immediately.
- Storage: section `portal`, key `pin`, file `SETTING_INI` (`/mnt/app/setting.ini` on device).
- Portal reads `setting.ini`, never writes it. No hardcoded fallback PIN anywhere.
- Menu value always masked with `*` (one per char); keyboard shows plain text (as WiFi).
- Save on keyboard confirm (right button short press); no Apply step.
- Do not change WiFi page behaviour or `ui_keyboard.c`.
- Target build: Goggle 2 (`build_goggle2`, `HDZ_GOGGLE2=ON`). Do not deploy to or restart the goggle without asking the user.

## Review Focus

1. **Missing/empty PIN in `setting.ini` (portal side)** → every login fails with 401-style bad PIN; `ct_equal("", "")` today returns true, so an empty stored PIN must be rejected explicitly. Test in Task 3.
2. **Unrelated setting saved (file rewritten, PIN unchanged)** → portal sessions survive. Test in Task 3.
3. **PIN changed twice within one second, same length** → still detected. minIni rewrites a same-length value in place (same inode, same size) and coarse filesystem timestamps may not move, so the portal re-reads the value on every request instead of caching on file identity. Test in Task 3.
4. **Hand-edited invalid PIN at boot (`"12 34"`, 40 chars, `"ab"`)** → replaced by a fresh 6-digit PIN and saved. Test in Task 1.
5. **Keyboard confirmed with empty text or invalid text** → old PIN kept (in RAM and in `setting.ini`), red status message for invalid; empty is silently ignored like WiFi. Manual check in Task 2.

---

### Task 1: Core PIN module (validate, generate, load)

**Files:**
- Create: `src/core/portal_pin.h`, `src/core/portal_pin.c`
- Create: `test/portal_pin/Makefile`, `test/portal_pin/test_portal_pin.c`

**Interfaces:**
- Produces:
  ```c
  #define PORTAL_PIN_MIN 4
  #define PORTAL_PIN_MAX 32           /* chars, excl. NUL */
  #define PORTAL_PIN_GEN_LEN 6
  typedef bool (*portal_pin_rand_fn)(uint8_t *buf, size_t n);
  bool portal_pin_valid(const char *pin);
  bool portal_pin_generate(char out[PORTAL_PIN_MAX + 1], portal_pin_rand_fn rnd);
  bool portal_pin_urandom(uint8_t *buf, size_t n);
  /* Reads [portal] pin from ini_path into out. If missing/invalid: generates,
   * writes it back, returns it. false only if generation or write fails. */
  bool portal_pin_load(const char *ini_path, char out[PORTAL_PIN_MAX + 1], portal_pin_rand_fn rnd);
  bool portal_pin_save(const char *ini_path, const char *pin); /* false if invalid or write fails */
  ```

- [ ] **Step 1: Write failing tests** in `test/portal_pin/test_portal_pin.c` (same `CHECK` macro style as `test/portal/test_auth.c`; temp ini under `mkdtemp`):
  - `test_valid`: true for `"1234"`, `"abcD9"`, 32×`'a'`; false for `NULL`, `""`, `"123"`, 33×`'a'`, `"12 34"`, `"12-34"`, `"pin\""`, `"ab\\c"`.
  - `test_generate`: deterministic rnd → `strlen(out)==6`, all `isdigit`, `portal_pin_valid(out)`; rnd returning false → returns false.
  - `test_load_missing_generates_and_saves`: empty file → returns true, out valid 6 digits, `ini_gets("portal","pin",...)` equals out.
  - `test_load_keeps_valid`: file with `[portal]\npin=Abc123\n` → out `"Abc123"`, file unchanged.
  - `test_load_replaces_invalid`: each of `"12 34"`, 40×`'1'`, `"ab"` → out is 6 digits and saved.
  - `test_save`: `portal_pin_save(path,"xyz9")` true and persisted; `portal_pin_save(path,"x")` false and file still has old PIN.

- [ ] **Step 2: Makefile + run, expect FAIL** — `test/portal_pin/Makefile` modelled on `test/wifi/Makefile`, compiling `../../src/core/portal_pin.c ../../lib/minIni/src/minIni.c` with `-I../../src -I../../lib/minIni/src`.
  Run: `make -C test/portal_pin run` → Expected: build fails (`portal_pin.h` missing).

- [ ] **Step 3: Implement `src/core/portal_pin.c`.** Generation: draw bytes, reject `>= 250`, use `b % 10` (no modulo bias). Load uses `ini_gets(..., sizeof buf, ini_path)` with a buffer larger than 33 so over-long values are seen as invalid, not truncated into validity. No LVGL/log deps (host-testable).

- [ ] **Step 4: Run, expect PASS** — `make -C test/portal_pin run` → all checks pass, exit 0.

- [ ] **Step 5: Commit** — `feat(portal): core PIN module with validation, generation and ini load`

---

### Task 2: Goggle settings + "Portal" menu page

**Files:**
- Modify: `src/core/settings.h` (add `setting_portal_t portal;` to `setting_t`), `src/core/settings.c:686` area (`settings_load`)
- Modify: `src/ui/page_common.h` / `src/ui/page_common.c` (shared mask helper), `src/ui/page_wifi.c:265` (use it)
- Create: `src/ui/page_portal.h`, `src/ui/page_portal.c`
- Modify: `src/ui/ui_main_menu.c:53` (`PAGE_PACK_MAX_NUM` 20 → 24), `:329` (register `pp_portal` inside the `has_all_features` block, right after `pp_wifi`)

**Interfaces:**
- Consumes: Task 1 `portal_pin_load`, `portal_pin_save`, `portal_pin_valid`, `portal_pin_urandom`, `PORTAL_PIN_MAX`.
- Produces: `typedef struct { char pin[PORTAL_PIN_MAX + 1]; } setting_portal_t;` in `g_setting.portal`; `void ui_mask_text(lv_obj_t *label, int len);` in `page_common`; `extern page_pack_t pp_portal;`.

- [ ] **Step 1: Settings load.** In `settings_load()` after the wifi block: `portal_pin_load(SETTING_INI, g_setting.portal.pin, portal_pin_urandom)`; on false `LOGE` and leave `pin` empty (portal then refuses all logins).

- [ ] **Step 2: Move mask helper.** Rename `page_wifi_mask_password` → `ui_mask_text` in `page_common.c`, update all WiFi call sites. Pure move, no behaviour change.

- [ ] **Step 3: Page `page_portal.c`.** Layout and key handling mirror the WiFi Root PW row (`page_wifi.c:726-729`, `:912-918`, `:1043-1056`, `:1152`):
  - Title row "Portal"; row 1: label `_lang("PIN")`, masked input, status label; row 2: `"< Back"` item; note label: `_lang("PIN protects recording management")` + `".\n"` + `_lang("Live view needs no PIN")` + `"."`.
  - `p_arr.max` set to 0 while keyboard active (as WiFi does), restored after.
  - Click on PIN row: closed → `keyboard_set_text(g_setting.portal.pin); keyboard_open();` open → `keyboard_press()`.
  - Right button short while keyboard active: `keyboard_get_text(buf, sizeof buf)`; 0 written → ignore; `!portal_pin_valid(buf)` → status `#FF0000 <_lang("Invalid PIN")>#`, keep old; valid → `portal_pin_save(SETTING_INI, buf)`, copy into `g_setting.portal.pin`, clear status. Always `ui_mask_text(input, strlen(g_setting.portal.pin))` and `keyboard_close()`. Long press while keyboard active → `keyboard_clear_text()`.
  - `exit`: close keyboard, clear status, re-mask.
  - `pp_portal.name = "Portal"`.

- [ ] **Step 4: Register page** in `main_menu_init()` and bump `PAGE_PACK_MAX_NUM` to 24.

- [ ] **Step 5: Build both targets.**
  Run: `cmake --build build_goggle2 -j && cmake --build build_emu_linux -j` → Expected: both succeed, no new warnings in touched files.
  Run: `make -C test/wifi run && make -C test/ui_lv run` → Expected: pass (mask move broke nothing).

- [ ] **Step 6: Manual check in emulator** (`build_emu_linux`): menu shows "Portal" after "WiFi Module" and all entries reachable by scrolling; PIN row shows `******`; click shows plain PIN on keyboard; confirm `abc` → red "Invalid PIN", old PIN kept; confirm `Test1234` → masked as 8 stars, `setting.ini` has `pin=Test1234`; restart emulator → still `Test1234`; confirm empty → no change. Report results to user; do not deploy to goggle without asking.

- [ ] **Step 7: Commit** — `feat(ui): Portal menu page to view and change the portal PIN`

---

### Task 3: Portal reads PIN live and drops sessions on change

**Files:**
- Modify: `src/portal/pin.h`, `src/portal/pin.c`
- Modify: `src/portal/auth.h`, `src/portal/auth.c` (empty-PIN reject, `auth_logout_all`)
- Modify: `src/portal/api.h`, `src/portal/api.c:367-373` (`api_init`), `:376` (`api_dispatch` start)
- Modify: `src/portal/main.cpp:800-802`, `test/portal/dev_server.c:204`
- Modify: `src/portal/www/recordings.html:91` (drop `inputmode="numeric"`)
- Modify: `test/portal/Makefile` (link `../../lib/minIni/src/minIni.c`, `-I../../lib/minIni/src`), `test/portal/test_auth.c`, `test/portal/test_api.c`

**Interfaces:**
- Produces:
  ```c
  /* pin.h */
  #define PIN_DEFAULT_INI "/mnt/app/setting.ini"   /* env HDZ_SETTING_INI overrides, in main.cpp */
  void pin_init(const char *ini_path);
  const char *pin_get(void);          /* "" if unreadable/invalid; re-reads when file identity changes */
  uint32_t pin_generation(void);      /* bumps when the PIN value changes after first load */
  /* auth.h */
  void auth_logout_all(auth_t *a);    /* clears sessions; keeps rnd, fail counter and lockout */
  /* api.h: api_ctx_t gains */ uint32_t pin_gen;
  ```
- Consumes: nothing from Tasks 1–2 (portal stays self-contained; it only compares strings).

- [ ] **Step 1: Write failing tests.**
  - `test_auth.c`: replace `test_urandom_and_pin`'s `"246810"` check with `test_empty_pin_rejects`: `auth_login(&a, "", "", ...) == AUTH_BAD_PIN` and `auth_login(&a, "x", NULL, ...) == AUTH_BAD_PIN`. Add `test_logout_all`: two logins, `auth_logout_all`, both tokens fail `auth_check`; rnd still works for a new login.
  - New `test_pin.c` (add to `TESTS`): temp ini via `ini_puts`.
    - `test_reads_pin`: `pin=Abc123` → `pin_get()` is `"Abc123"`.
    - `test_missing_file_empty`: nonexistent path → `""`.
    - `test_invalid_empty`: `pin=ab` and `pin=12 34` → `""`.
    - `test_change_bumps_generation`: read, record gen; rewrite to `Xyz789` (same length, same second) → `pin_get()` `"Xyz789"`, gen +1.
    - `test_unrelated_write_keeps_generation`: `ini_puts("wifi","ssid","x")` → gen unchanged, PIN unchanged.
  - `test_api.c`: `test_pin_change_drops_sessions`: `api_init(..., NULL)` with `pin_init(tmp)`; login with PIN → 200; rewrite PIN → authed `GET /api/recordings` → 401; login with new PIN → 200; login with old → bad PIN. Keep existing `PIN`-override tests passing (override path ignores generation).

- [ ] **Step 2: Run, expect FAIL** — `make -C test/portal run` → fails (`pin_init`, `auth_logout_all` undefined).

- [ ] **Step 3: Implement.**
  - `pin.c`: re-read `[portal] pin` on every `pin_get()` (no stat cache, see Review Focus 3); validate with the same `[A-Za-z0-9]{4,32}` rule (local copy — portal does not link `src/core`); invalid/missing → `""`; bump generation when value differs from cached value (not on first load).
  - `auth_login`: treat `pin == NULL || pin[0] == '\0'` as bad PIN (counts toward lockout).
  - `api_dispatch`: before routing, if `c->pin == NULL` → `pin_get()`; if `pin_generation() != c->pin_gen` → `auth_logout_all(&c->auth)`, store gen. `api_init` seeds `pin_gen` from `pin_generation()`.
  - `main.cpp`: `pin_init(getenv("HDZ_SETTING_INI") ?: PIN_DEFAULT_INI)` before `api_init(..., NULL)`. Same in `dev_server.c`.
  - `recordings.html`: remove the `inputmode` attribute; keep `type='password'`.

- [ ] **Step 4: Run, expect PASS** — `make -C test/portal run` → all tests pass, ffprobe checks pass.
  Run: `cmake --build build_goggle2 -j` → portal target builds.

- [ ] **Step 5: Commit** — `feat(portal): read PIN from setting.ini and end sessions on change`

---

### Task 4: End-to-end check

- [ ] **Step 1:** `make -C test/portal_pin run && make -C test/portal run && make -C test/wifi run` → all pass.
- [ ] **Step 2:** Host check with `test/portal/dev_server` + `HDZ_SETTING_INI=<tmp ini>`: log in from browser with the ini PIN; edit the ini PIN; reload gallery → PIN prompt; old PIN → "Wrong PIN"; new alphanumeric PIN → works; phone/devtools mobile view shows a text keyboard.
- [ ] **Step 3:** Ask the user before deploying the Goggle 2 build; if approved, verify on device: Portal page masked PIN, change it, portal login with new PIN, old browser session logged out, reboot keeps the PIN.
