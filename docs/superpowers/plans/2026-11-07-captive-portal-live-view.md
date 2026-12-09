# Captive-Portal Live View Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** In WiFi AP mode the goggle acts as a captive portal: phones that join are shown a sign-in page that plays the live H.264 feed in the browser at ~1 s latency.

**Architecture:** A new `portal` program (C/C++, live555) runs alongside `rtspLive` in AP mode. It answers all DNS queries with the goggle IP, serves HTTP on port 80 (page, `/live` fMP4 stream, redirect for everything else), and pulls `rtsp://127.0.0.1:8554/hdzero` only while a viewer is connected, remuxing H.264 into fragmented MP4 without transcoding. Pure-C modules (H.264 SPS parsing, fMP4 muxing, DNS, HTTP routing, client fan-out, session state) are host-tested; live555 glue is verified on hardware.

**Tech Stack:** C11 / C++ (ARM musl cross toolchain via `setup.sh`), live555 (prebuilt in `lib/live`), minIni, host tests via per-directory Makefiles (`test/*/Makefile` pattern), ffmpeg/ffprobe on the dev host for fixtures and mux validation, plain HTML+JS (MSE) for the viewer.

**Spec:** `docs/superpowers/specs/2026-11-07-captive-portal-live-view-design.md`

## Global Constraints

- AP mode only; STA mode, SSH, recording and RTSP on 8554 behave exactly as before.
- The program is named `portal`; sources live in `src/portal/`, binary installs next to `rtspLive` (`/mnt/app/app/record/portal`), log at `/tmp/portal.log`.
- `portal` must never read the avshare shared memory; it consumes `rtspLive` over RTSP on loopback.
- `portal` serves no files from disk. Only the embedded page and the live stream.
- No transcoding. H.264 in → fMP4 out. Timescale 90000.
- RTSP session to `rtspLive` is open only while ≥1 `/live` viewer is connected, closed 10 000 ms after the last one leaves.
- `rtspLive` no longer binds port 80; RTSP-over-HTTP tunnelling stays on 8000/8080.
- AP DHCP hands out the goggle IP as DNS and router; the AP script adds no default route.
- Viewer page: video only, black background, `muted autoplay playsinline`, title `HDZero Live`.
- Page copy (exact): waiting state `Waiting for video…`; unsupported browser `This phone can't play the live feed.`
- Accepted risk (no work): the stream shows the goggle menu while the pilot is in it.
- DNS: implemented inside `portal` (UDP 53) instead of BusyBox `dnsd` — BusyBox 1.27.2 `dnsd` wildcard support is unverified, and the spec left the mechanism to the builder.

## Review Focus

- **Resolution change mid-stream** (menu entry switches live input to 1080p30, exit back to 720p): new SPS/PPS must close existing viewers so the page reconnects with a fresh init segment. → Task 6 `test_new_init_closes_clients`.
- **Stalled viewer** (phone screen locks, tab backgrounded): its queue must not grow without bound or stall others; it gets disconnected at the cap. → Task 6 `test_slow_client_closed_others_unaffected`.
- **Viewer joining mid-GOP**: must receive init + a keyframe first, never a P-frame first (MSE would error). → Task 6 `test_join_waits_for_keyframe`.
- **`rtspLive` not running / restarting**: portal must retry with back-off instead of spinning or giving up. → Task 6 `test_lost_session_backoff`.
- **Junk on the network** (random devices' HTTP probes, oversized headers, malformed DNS, AAAA queries): no crash, sane answer or drop. → Task 4 `test_malformed_dropped`, `test_aaaa_no_answer`; Task 5 `test_oversized_header_bad`.

---

## File Structure

| File | Responsibility |
|---|---|
| `src/core/wifi_ap.h/.c` (new) | Generate AP start script and udhcpd config text from `wifi_t` (pure, host-testable) |
| `src/ui/page_wifi.c` (modify) | Use `wifi_ap_*` instead of inline `fprintf`s for AP files |
| `mkapp/app/script/wlan_stop.sh` (modify) | Also kill `portal` |
| `src/portal/h264.h/.c` | NAL type, SPS parse → width/height/codec string |
| `src/portal/fmp4.h/.c` | fMP4 init segment + per-access-unit fragments |
| `src/portal/dns.h/.c` | Build DNS reply answering every A query with the goggle IP |
| `src/portal/http.h/.c` | Request routing + response header builders |
| `src/portal/fanout.h/.c` | Per-viewer byte queues, keyframe gating, overflow/close policy |
| `src/portal/session.h/.c` | On-demand RTSP connect/disconnect state machine (linger, back-off) |
| `src/portal/www/index.html` | Viewer page (HTML+JS, MSE) |
| `src/portal/page.h` + `cmake/embed_file.cmake` | Embed page into binary at build time |
| `src/portal/rtsp_source.hh/.cpp` | live555 RTSPClient + sink delivering NALs |
| `src/portal/main.cpp` | Event loop, sockets, wiring of all modules |
| `src/rtspLive/main.cpp:214` (modify) | Drop port 80 from HTTP tunnelling |
| `CMakeLists.txt` (modify) | `portal` target, embed step, packaging copy |
| `test/wifi/`, `test/portal/` (new) | Host tests + fixtures |

---

### Task 1: AP network scripts

**Files:**
- Create: `src/core/wifi_ap.h`, `src/core/wifi_ap.c`
- Modify: `src/ui/page_wifi.c:155-173` (AP script), `src/ui/page_wifi.c:227-240` (udhcpd conf)
- Modify: `mkapp/app/script/wlan_stop.sh`
- Test: `test/wifi/Makefile`, `test/wifi/test_wifi_ap.c`

**Interfaces:**
- Consumes: `wifi_t` (`src/core/settings.h:282`), `str_write_shell_arg(FILE*, const char*)` (`src/util/strings.h`)
- Produces:
  - `int wifi_ap_write_start_script(FILE *fp, const wifi_t *wifi);` — 0 on success, -1 on write error
  - `int wifi_ap_write_dhcp_conf(FILE *fp, const wifi_t *wifi);` — 0 / -1
  - `#define PORTAL_BIN "/mnt/app/app/record/portal"` in `wifi_ap.h`

- [ ] **Step 1: Write the failing test** `test/wifi/test_wifi_ap.c`

Build a `wifi_t` with `ip_addr="192.168.2.122"`, `netmask="255.255.255.0"`, `gateway="192.168.2.1"`, write each output to `open_memstream`, and assert:

```c
// start script
assert(strstr(s, "#!/bin/sh\n") == s);
assert(strstr(s, "insmod /mnt/app/ko/xradio_mac.ko\ninsmod /mnt/app/ko/xradio_core.ko\ninsmod /mnt/app/ko/xradio_wlan.ko\n"));
assert(strstr(s, "ifconfig wlan0 '192.168.2.122' netmask '255.255.255.0' up\n"));
assert(strstr(s, "hostapd /tmp/hostapd.conf&\nudhcpd /tmp/udhcpd.conf&\n"));
assert(!strstr(s, "route add"));
const char *rtsp = strstr(s, "/mnt/app/app/record/rtspLive > /tmp/rtspLive.log 2>&1 &\n");
const char *portal = strstr(s, "/mnt/app/app/record/portal -i '192.168.2.122' > /tmp/portal.log 2>&1 &\n");
assert(rtsp && portal && rtsp < portal);
// ip with a quote stays a literal shell arg
// ip_addr = "1.2.3.4'x" -> contains "-i '1.2.3.4'\\''x'"

// dhcp conf
assert(strstr(d, "start\t192.168.2.100\n"));
assert(strstr(d, "end\t192.168.2.254\n"));
assert(strstr(d, "opt\tdns\t192.168.2.122\n"));
assert(strstr(d, "opt\trouter\t192.168.2.122\n"));
assert(strstr(d, "option\tsubnet\t255.255.255.0\n"));
assert(!strstr(d, "0.0.0.0"));
```

`test/wifi/Makefile`: same shape as `test/record/Makefile`; compile `test_wifi_ap.c ../../src/core/wifi_ap.c ../../src/util/strings.c` with `-I../../src`; targets `all`, `run`, `clean`.

- [ ] **Step 2: Run test to verify it fails**

Run: `make -C test/wifi run`
Expected: build failure, `wifi_ap.h: No such file or directory`.

- [ ] **Step 3: Implement `wifi_ap.c`**

Move the AP-script and udhcpd text out of `page_wifi_update_services()` into the two functions, with these changes from today's output: no `route add default gw` line; `opt dns` and `opt router` both use `wifi->ip_addr`; drop `opt wins`; append the `portal` line after `rtspLive`. Keep pool start/end, subnet, domain, lease lines as today.

- [ ] **Step 4: Run test to verify it passes**

Run: `make -C test/wifi run`
Expected: exits 0, prints `PASS`.

- [ ] **Step 5: Wire into `page_wifi.c` and `wlan_stop.sh`**

In `page_wifi_update_services()` replace the two inline blocks with `wifi_ap_write_start_script(fp, &g_setting.wifi)` / `wifi_ap_write_dhcp_conf(fp, &g_setting.wifi)` (keep the `fopen`/`chmod` around them). In `wlan_stop.sh` add `killall portal` next to `killall rtspLive`. `src/core/*.c` is already globbed by CMake (`CMakeLists.txt:111`).

- [ ] **Step 6: Build emulator to verify `page_wifi.c` compiles**

Run: `.devcontainer/build.sh linux`
Expected: build succeeds (`build_emu_linux/HDZGOGGLE` exists).

- [ ] **Step 7: Commit**

```bash
git add src/core/wifi_ap.h src/core/wifi_ap.c src/ui/page_wifi.c mkapp/app/script/wlan_stop.sh test/wifi
git commit -m "feat(wifi): AP mode hands out goggle as DNS/router, starts portal"
```

---

### Task 2: H.264 SPS parsing

**Files:**
- Create: `src/portal/h264.h`, `src/portal/h264.c`
- Create: `test/portal/Makefile`, `test/portal/annexb.h` (test-only Annex-B splitter), `test/portal/test_h264.c`
- Create: `test/portal/fixtures/720p30.h264`, `test/portal/fixtures/1080p30.h264`

**Interfaces:**
- Produces:
  ```c
  typedef struct { const uint8_t *data; size_t len; } h264_nal_t;   // no start code, data[0] = NAL header
  static inline int h264_nal_type(const h264_nal_t *n) { return n->data[0] & 0x1f; }
  typedef struct { int width; int height; char codec[16]; } h264_sps_info_t;
  int h264_parse_sps(const uint8_t *sps, size_t len, h264_sps_info_t *out); // sps incl. header byte; 0 ok, -1 malformed
  ```
- Test helper `test/portal/annexb.h` (header-only, used by Tasks 2 and 3):
  ```c
  size_t annexb_split(const uint8_t *buf, size_t len, h264_nal_t *nals, size_t max);
  uint8_t *read_file(const char *path, size_t *len);
  ```

- [ ] **Step 1: Generate fixtures**

```bash
mkdir -p test/portal/fixtures
ffmpeg -loglevel error -y -f lavfi -i testsrc=size=1280x720:rate=30 -t 2 -c:v libx264 -profile:v main -level 3.1 -g 30 -bf 0 -pix_fmt yuv420p -x264-params repeat-headers=1 -f h264 test/portal/fixtures/720p30.h264
ffmpeg -loglevel error -y -f lavfi -i testsrc=size=1920x1080:rate=30 -t 1 -c:v libx264 -profile:v high -level 4.0 -g 30 -bf 0 -pix_fmt yuv420p -x264-params repeat-headers=1 -f h264 test/portal/fixtures/1080p30.h264
```
Expected: ~49 KB and ~36 KB files.

- [ ] **Step 2: Write the failing test** `test/portal/test_h264.c`

```c
// first NAL of type 7 in each fixture
assert(h264_parse_sps(sps720, n, &i) == 0);
assert(i.width == 1280 && i.height == 720);
assert(strcmp(i.codec, "avc1.4d401f") == 0);
assert(h264_parse_sps(sps1080, n, &i) == 0);
assert(i.width == 1920 && i.height == 1080);   // exercises frame cropping (1088 -> 1080)
assert(strcmp(i.codec, "avc1.640028") == 0);   // exercises high-profile chroma/scaling fields
assert(h264_parse_sps(sps720, 3, &i) == -1);   // truncated
```

- [ ] **Step 3: Run test to verify it fails**

Run: `make -C test/portal run`
Expected: build failure, `h264.h: No such file or directory`.

- [ ] **Step 4: Implement `h264_parse_sps`**

Strip emulation-prevention bytes (`00 00 03`) before bit-reading. Codec string is `avc1.%02x%02x%02x` of SPS bytes 1–3. Handle high-profile fields (`profile_idc` 100/110/122/244/44/83/86/118/128/138/139/134/135: `chroma_format_idc`, separate-colour flag, bit depths, scaling lists), `pic_order_cnt_type` 0/1/2, `frame_mbs_only_flag`, and frame cropping (crop units 2×(2−frame_mbs_only) vertically for 4:2:0). Every read bounds-checked → `-1`.

- [ ] **Step 5: Run test to verify it passes**

Run: `make -C test/portal run`
Expected: `PASS test_h264`.

- [ ] **Step 6: Commit**

```bash
git add src/portal/h264.h src/portal/h264.c test/portal
git commit -m "feat(portal): H.264 SPS parser with codec string"
```

---

### Task 3: fMP4 muxer

**Files:**
- Create: `src/portal/fmp4.h`, `src/portal/fmp4.c`
- Test: `test/portal/test_fmp4.c`, extend `test/portal/Makefile`

**Interfaces:**
- Consumes: `h264_nal_t`, `h264_nal_type`, `h264_sps_info_t` (Task 2)
- Produces:
  ```c
  #define FMP4_TIMESCALE 90000
  int fmp4_write_init(uint8_t *out, size_t cap,
                      const uint8_t *sps, size_t sps_len,
                      const uint8_t *pps, size_t pps_len,
                      int width, int height);            // bytes written, -1 if cap too small
  int fmp4_write_fragment(uint8_t *out, size_t cap, uint32_t seq,
                          uint64_t decode_time, uint32_t duration,
                          const h264_nal_t *nals, size_t n); // bytes, 0 if no slice NAL (type 1/5), -1 cap
  bool fmp4_is_keyframe(const h264_nal_t *nals, size_t n);   // any NAL type 5
  ```

- [ ] **Step 1: Write the failing test** `test/portal/test_fmp4.c`

Group each fixture into access units (helper: accumulate NALs, close the AU after each NAL of type 1 or 5 — x264 emits one slice per frame). Write `init` + one fragment per AU (`seq` from 1, `decode_time = i*3000`, `duration = 3000`) to `out_720p.mp4` / `out_1080p.mp4`. Assert in C:

```c
assert(fmp4_write_init(buf, 16, ...) == -1);          // cap too small
assert(fmp4_write_fragment(buf, cap, 1, 0, 3000, sps_only, 1) == 0);
assert(fmp4_is_keyframe(first_au, n) && !fmp4_is_keyframe(second_au, n2));
assert(memcmp(init + 4, "ftyp", 4) == 0);
assert(memcmp(frag + 4, "moof", 4) == 0);
```

In `Makefile` `run`, after the binary, validate with ffprobe:
```make
	ffprobe -v error -count_frames -show_entries stream=codec_name,width,height,nb_read_frames -of compact out_720p.mp4 | grep -qx 'stream|codec_name=h264|width=1280|height=720|nb_read_frames=60'
	ffprobe -v error -count_frames -show_entries stream=codec_name,width,height,nb_read_frames -of compact out_1080p.mp4 | grep -qx 'stream|codec_name=h264|width=1920|height=1080|nb_read_frames=30'
```

- [ ] **Step 2: Run test to verify it fails**

Run: `make -C test/portal run`
Expected: build failure, `fmp4.h: No such file or directory`.

- [ ] **Step 3: Implement the muxer**

Box layout (big-endian, sizes back-patched):
- Init: `ftyp` (major `isom`, minor 512, compat `isom iso6 avc1 mp41`) + `moov` → `mvhd` (timescale 90000, duration 0, next_track_id 2) · `trak` → `tkhd` (flags 3, track 1, width/height 16.16) · `mdia` → `mdhd` (90000) · `hdlr` `vide` · `minf` → `vmhd` · `dinf/dref/url ` (self-contained) · `stbl` → `stsd`/`avc1` (width, height, depth 0x18) with `avcC` (version 1, profile/compat/level from SPS bytes 1–3, lengthSize 4, 1 SPS, 1 PPS) + empty `stts stsc stsz stco` · `mvex` → `trex` (track 1, default sample desc 1).
- Fragment: `moof` → `mfhd` (seq) · `traf` → `tfhd` (track 1, flags `0x020000` default-base-is-moof) · `tfdt` v1 (decode_time) · `trun` (flags `0x000701`: data-offset, duration, size, flags; 1 sample; sample_flags `0x02000000` key / `0x01010000` non-key) + `mdat` with each NAL except types 7, 8, 9 as 4-byte length + payload. `data_offset` = moof size + 8.

- [ ] **Step 4: Run test to verify it passes**

Run: `make -C test/portal run`
Expected: `PASS test_fmp4`, both ffprobe greps succeed (exit 0).

- [ ] **Step 5: Commit**

```bash
git add src/portal/fmp4.h src/portal/fmp4.c test/portal
git commit -m "feat(portal): fragmented MP4 muxer for H.264"
```

---

### Task 4: DNS responder logic

**Files:**
- Create: `src/portal/dns.h`, `src/portal/dns.c`
- Test: `test/portal/test_dns.c`

**Interfaces:**
- Produces:
  ```c
  // ipv4 in network byte order. Returns reply length, or -1 = drop the packet.
  int dns_build_reply(const uint8_t *query, size_t qlen, uint32_t ipv4,
                      uint8_t *out, size_t cap);
  ```

- [ ] **Step 1: Write the failing tests** `test/portal/test_dns.c`

Hand-built query for `connectivitycheck.gstatic.com`, id `0xBEEF`, RD set:
- `test_a_answered`: reply id `0xBEEF`; flags `0x8180`; QDCOUNT 1, ANCOUNT 1; question copied verbatim; answer = `C0 0C 00 01 00 01 00 00 00 3C 00 04 C0 A8 02 7A` for `192.168.2.122`.
- `test_aaaa_no_answer`: QTYPE 28 → flags `0x8180`, ANCOUNT 0, length = 12 + question length.
- `test_malformed_dropped`: `qlen < 12` → -1; QR bit set → -1; QDCOUNT 0 or 2 → -1; label length 64 → -1; name running past `qlen` → -1; opcode ≠ 0 → -1.
- cap smaller than reply → -1.

- [ ] **Step 2: Run to verify fail**

Run: `make -C test/portal run`
Expected: build failure, `dns.h: No such file or directory`.

- [ ] **Step 3: Implement `dns_build_reply`** — copy header id + RD bit, set QR|RA, echo the question, add one A record (TTL 60) only for QTYPE 1 / QCLASS 1.

- [ ] **Step 4: Run to verify pass**

Run: `make -C test/portal run`
Expected: `PASS test_dns`.

- [ ] **Step 5: Commit**

```bash
git add src/portal/dns.h src/portal/dns.c test/portal
git commit -m "feat(portal): catch-all DNS reply builder"
```

---

### Task 5: HTTP routing

**Files:**
- Create: `src/portal/http.h`, `src/portal/http.c`
- Test: `test/portal/test_http.c`

**Interfaces:**
- Produces:
  ```c
  #define HTTP_MAX_HEADER 4096
  typedef enum { HTTP_INCOMPLETE, HTTP_PAGE, HTTP_LIVE, HTTP_REDIRECT, HTTP_BAD } http_route_t;
  http_route_t http_route(const char *buf, size_t len);
  int http_write_redirect(char *out, size_t cap, const char *ip);          // len or -1
  int http_write_page_head(char *out, size_t cap, size_t body_len);        // len or -1
  int http_write_live_head(char *out, size_t cap, const char *codec);      // len or -1
  ```

- [ ] **Step 1: Write the failing tests** `test/portal/test_http.c`

```c
assert(http_route("GET / HTTP/1.1\r\nHost: x\r\n", 25) == HTTP_INCOMPLETE);   // no blank line yet
assert(http_route(R("GET / HTTP/1.1\r\nHost: a\r\n\r\n")) == HTTP_PAGE);
assert(http_route(R("GET /live HTTP/1.1\r\n\r\n")) == HTTP_LIVE);
assert(http_route(R("GET /live?t=5 HTTP/1.1\r\n\r\n")) == HTTP_LIVE);
assert(http_route(R("GET /generate_204 HTTP/1.1\r\n\r\n")) == HTTP_REDIRECT);
assert(http_route(R("GET /hotspot-detect.html HTTP/1.0\r\n\r\n")) == HTTP_REDIRECT);
assert(http_route(R("HEAD / HTTP/1.1\r\n\r\n")) == HTTP_REDIRECT);
assert(http_route(R("POST /live HTTP/1.1\r\n\r\n")) == HTTP_REDIRECT);
assert(http_route(R("\x16\x03\x01garbage\r\n\r\n")) == HTTP_BAD);            // TLS hello on :80
// test_oversized_header_bad: 4097 bytes without "\r\n\r\n" -> HTTP_BAD
```
Header builders, exact text:
```
redirect: "HTTP/1.1 302 Found\r\nLocation: http://192.168.2.122/\r\nCache-Control: no-store\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"
page:     "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nCache-Control: no-store\r\nContent-Length: 1234\r\nConnection: close\r\n\r\n"
live:     "HTTP/1.1 200 OK\r\nContent-Type: video/mp4\r\nCache-Control: no-store\r\nX-Codec: avc1.4d401f\r\nConnection: close\r\n\r\n"
```
and each returns -1 when `cap` is one byte short.

- [ ] **Step 2: Run to verify fail** — `make -C test/portal run`, expected `http.h: No such file or directory`.

- [ ] **Step 3: Implement** — routing only looks at the request line: method token, path up to `?`/space; anything not `GET` → `HTTP_REDIRECT` if it looks like HTTP (`[A-Z]+ /`), otherwise `HTTP_BAD`.

- [ ] **Step 4: Run to verify pass** — `make -C test/portal run`, expected `PASS test_http`.

- [ ] **Step 5: Commit**

```bash
git add src/portal/http.h src/portal/http.c test/portal
git commit -m "feat(portal): HTTP routing and response headers"
```

---

### Task 6: Viewer fan-out and on-demand session

**Files:**
- Create: `src/portal/fanout.h`, `src/portal/fanout.c`, `src/portal/session.h`, `src/portal/session.c`
- Test: `test/portal/test_fanout.c`, `test/portal/test_session.c`

**Interfaces:**
- Produces:
  ```c
  #define FANOUT_MAX_CLIENTS 8
  #define FANOUT_MAX_QUEUED  (2 * 1024 * 1024)   // bytes per client
  typedef struct fanout fanout_t;                 // opaque; heap-allocated
  fanout_t *fanout_create(size_t max_queued);
  void   fanout_destroy(fanout_t *f);
  bool   fanout_add(fanout_t *f, int id);         // false if full or id exists
  void   fanout_remove(fanout_t *f, int id);
  int    fanout_count(const fanout_t *f);
  void   fanout_set_init(fanout_t *f, const uint8_t *init, size_t len); // different bytes -> close all clients
  void   fanout_push(fanout_t *f, const uint8_t *frag, size_t len, bool keyframe);
  size_t fanout_peek(const fanout_t *f, int id, const uint8_t **data);  // contiguous pending bytes
  void   fanout_consume(fanout_t *f, int id, size_t n);
  bool   fanout_should_close(const fanout_t *f, int id);

  #define SESSION_LINGER_MS  10000
  #define SESSION_BACKOFF_MS 1000
  typedef enum { SESSION_NONE, SESSION_CONNECT, SESSION_DISCONNECT } session_action_t;
  typedef struct { bool connected; uint32_t idle_since_ms; uint32_t retry_at_ms; } session_t;
  void session_init(session_t *s);
  session_action_t session_update(session_t *s, int viewers, uint32_t now_ms);
  void session_lost(session_t *s, uint32_t now_ms);   // RTSP failed / ended
  ```

- [ ] **Step 1: Write the failing tests**

`test_fanout.c`:
- `test_join_waits_for_keyframe`: set init `"INIT"`, add client 1, push P `"p1"` → peek 0 bytes; push K `"k1"` → pending is `"INITk1"`; push P `"p2"` → after consuming 6, pending `"p2"`.
- `test_init_sent_once`: after keyframe, later keyframes don't repeat init.
- `test_new_init_closes_clients`: set init `"INIT"` again → `fanout_should_close(1)` false; set init `"INIT2"` → true.
- `test_slow_client_closed_others_unaffected`: cap 16, clients 1 and 2, keyframe 10 bytes; client 2 consumes all, client 1 doesn't; push 10 more → client 1 `should_close` true, client 2 false and receives the new 10 bytes.
- `fanout_add` returns false on the 9th client and on a duplicate id; `fanout_count` tracks add/remove.

`test_session.c`:
- `test_connect_on_first_viewer`: init; `update(0 viewers, t=0)` → NONE; `update(1, 100)` → CONNECT; `update(1, 200)` → NONE.
- `test_linger`: connected, viewers drop to 0 at t=1000 → NONE until t=10999, DISCONNECT at t=11000; viewer returning at t=5000 resets the linger.
- `test_lost_session_backoff`: connected, `session_lost(s, 2000)`; `update(1, 2500)` → NONE; `update(1, 3000)` → CONNECT.

- [ ] **Step 2: Run to verify fail** — `make -C test/portal run`, expected `fanout.h: No such file or directory`.

- [ ] **Step 3: Implement** — per-client growable byte buffer with read offset (compact on consume); `waiting_key` + `init_sent` flags per client; overflow sets `closed` and frees the buffer.

- [ ] **Step 4: Run to verify pass** — `make -C test/portal run`, expected `PASS test_fanout`, `PASS test_session`.

- [ ] **Step 5: Commit**

```bash
git add src/portal/fanout.* src/portal/session.* test/portal
git commit -m "feat(portal): viewer fan-out and on-demand RTSP session logic"
```

---

### Task 7: Viewer page

**Files:**
- Create: `src/portal/www/index.html`
- Create: `test/portal/serve_page.py` (dev aid: serves the page at `/`, `out_720p.mp4` at `/live` with `X-Codec: avc1.4d401f`)

**Interfaces:**
- Consumes: `/live` contract from Task 5 (`X-Codec` header, close-delimited fMP4 body).

- [ ] **Step 1: Write `index.html`**

Single file, no external resources. `<title>HDZero Live</title>`, viewport meta, black full-screen `<video muted autoplay playsinline>`, centred status text. Behaviour:
- Pick `window.ManagedMediaSource || window.MediaSource`; if neither, or `isTypeSupported('video/mp4; codecs="…"')` false → show `This phone can't play the live feed.` and stop.
- Connect: `fetch('/live', {cache:'no-store'})`, codec from `X-Codec`, new MediaSource → SourceBuffer, append chunks from `res.body.getReader()` through a queue (one append at a time, on `updateend`).
- Every 500 ms: if `buffered.end - currentTime > 1.0` → `currentTime = end - 0.2`; remove buffered data older than `currentTime - 10`.
- Show `Waiting for video…` until the first frame plays and whenever the stream ends, errors, or delivers no bytes for 5 s; then abort and reconnect after 1 s with a fresh MediaSource.

- [ ] **Step 2: Verify in a desktop browser**

Run: `make -C test/portal run && python3 -I test/portal/serve_page.py` then open `http://127.0.0.1:8000/` in Chrome.
Expected: testsrc pattern plays ~2 s, `Waiting for video…` appears, playback resumes ~1 s later, repeating. DevTools console has no errors. In Chrome DevTools device mode (Android phone) the same.

- [ ] **Step 3: Commit**

```bash
git add src/portal/www/index.html test/portal/serve_page.py
git commit -m "feat(portal): MSE viewer page"
```

---

### Task 8: `portal` binary, build, packaging, `rtspLive` port 80

**Files:**
- Create: `src/portal/page.h`, `cmake/embed_file.cmake`
- Create: `src/portal/rtsp_source.hh`, `src/portal/rtsp_source.cpp`, `src/portal/main.cpp`
- Modify: `CMakeLists.txt` (next to the `rtspLive` target, ~line 256, and the packaging command ~line 290)
- Modify: `src/rtspLive/main.cpp:214`

**Interfaces:**
- Consumes: everything from Tasks 2–7.
- Produces:
  ```c
  // page.h (generated .c in build dir)
  extern const unsigned char portal_page_html[];
  extern const unsigned int  portal_page_html_len;
  ```
  ```cpp
  // rtsp_source.hh
  struct RtspSourceCallbacks {
      void (*on_nal)(void *ctx, const uint8_t *nal, size_t len, struct timeval pts, bool marker);
      void (*on_lost)(void *ctx);
      void *ctx;
  };
  class RtspSource;   // RtspSource::open(UsageEnvironment&, const char *url, RtspSourceCallbacks) -> RtspSource*
                      // RtspSource::close(RtspSource*)  (safe to call any time)
  ```
- CLI: `portal [-i <goggle-ip>]`; `-i` enables the captive portal (DNS + redirects, AP mode); without it, web viewer only and unknown paths 404 (client mode). Exits with usage on an invalid IP.

- [ ] **Step 1: `rtspLive` stops binding port 80**

In `announceStream()` change `setUpTunnelingOverHTTP(80) || setUpTunnelingOverHTTP(8000) || setUpTunnelingOverHTTP(8080)` to `setUpTunnelingOverHTTP(8000) || setUpTunnelingOverHTTP(8080)`.

- [ ] **Step 2: Embed step + CMake target**

`cmake/embed_file.cmake` (`cmake -DIN=… -DOUT=… -DNAME=… -P`) reads the file as HEX and writes a `.c` defining `NAME[]` and `NAME_len`. In `CMakeLists.txt`, inside the same non-emulator block as `rtspLive`: `add_custom_command` producing `${CMAKE_CURRENT_BINARY_DIR}/portal_page.c` (DEPENDS `src/portal/www/index.html`), `add_executable(portal src/portal/*.c src/portal/*.cpp portal_page.c)`, same flags as `rtspLive` (`-DNO_OPENSSL=1 -fno-pie -no-pie`), link `${STANDARD_LIBRARIES} live minIni`. Add `COMMAND cp portal ${RECORD_APP_PATH}` and `cp portal ${CMAKE_CURRENT_BINARY_DIR}/out/` next to the `rtspLive` copies and `portal` to `DEPENDS`.

- [ ] **Step 3: `rtsp_source.cpp`**

live555 `RTSPClient` → DESCRIBE → SETUP the video subsession with `streamUsingTCP = True` → PLAY. A `MediaSink` subclass with a 2 MB receive buffer calls `on_nal` per frame with `marker = rtpSource()->curPacketMarkerBit()`. Before the first frame, deliver SPS/PPS from `fmtp_spropparametersets()` via `parseSPropParameterSets` through `on_nal`. Any failed response, BYE, or source closure → `on_lost` once. URL: `rtsp://127.0.0.1:<port>/<name>` from `/data/confs/record.conf` `[live] port` / `name` (minIni), defaults `8554` / `hdzero`.

- [ ] **Step 4: `main.cpp`**

Single-threaded on the live555 scheduler (`setBackgroundHandling` for sockets, `scheduleDelayedTask` for timers):
- UDP :53 → `dns_build_reply` → `sendto`.
- TCP :80 (non-blocking, `SO_REUSEADDR`, `SIGPIPE` ignored) → buffer request until `http_route` ≠ `INCOMPLETE`: `PAGE` → head + embedded page, close; `REDIRECT` → redirect, close; `BAD` → close; `LIVE` → live head with current codec (if no init yet use `avc1.4d401f`), `fanout_add`, then drain `fanout_peek`/`fanout_consume` on writable; close when `fanout_should_close` or peer closes; refuse (close) when `fanout_add` fails.
- 250 ms tick: `session_update(&s, fanout_count(f), now)` → `CONNECT` = `RtspSource::open`, `DISCONNECT` = `RtspSource::close`. `on_lost` → `RtspSource::close` + `session_lost`.
- NAL handling: SPS/PPS cached; when both present and differ from the last init → `h264_parse_sps` + `fmp4_write_init` + `fanout_set_init` (closes existing viewers). Other NALs accumulate into the current AU; the AU is closed on `marker` or when `pts` changes. Closed AU → `fmp4_write_fragment(seq++, decode_time, 3000, …)` where `decode_time` = pts in 90 kHz relative to the first AU since `open`; `fanout_push(..., fmp4_is_keyframe(...))`.
- Log to stdout (redirected to `/tmp/portal.log` by the AP script).

- [ ] **Step 5: Cross-build**

Run: `bash setup.sh automated_build && make -C build_goggle`
Expected: build succeeds; `build_goggle/out/portal` exists; `file build_goggle/out/portal` reports `ELF 32-bit LSB executable, ARM`.

- [ ] **Step 6: Host tests still green**

Run: `make -C test/portal run && make -C test/wifi run`
Expected: all `PASS`, exit 0.

- [ ] **Step 7: Commit**

```bash
git add cmake/embed_file.cmake src/portal CMakeLists.txt src/rtspLive/main.cpp
git commit -m "feat(portal): captive portal binary serving live fMP4"
```

---

### Task 9: Hardware verification

No code unless a check fails (then fix in the owning task's files and re-run its tests).

- [ ] **Step 1: Flash** the `build_goggle` firmware; WiFi → AP mode, Apply.
- [ ] **Step 2: Android, mobile data ON:** join the AP → "Sign in to network" appears → tap → live video within a few seconds, ~1 s latency.
- [ ] **Step 3: RTSP unaffected:** laptop on the AP plays `rtsp://<ip>:8554/hdzero` in VLC while the phone watches.
- [ ] **Step 4: Probes:** from the laptop, `curl -si http://<ip>/anything` → `302` with `Location: http://<ip>/`; `curl -s http://<ip>/ | head -1` is the page; `dig @<ip> example.com +short` → `<ip>`. Nothing returns SD-card content.
- [ ] **Step 5: Resilience:** `ssh` in (SSH enabled), `killall rtspLive` → page shows `Waiting for video…`; restart via `/mnt/app/app/record/rtspLive &` → video recovers. `killall portal` → RTSP in VLC keeps playing.
- [ ] **Step 6: Menu round-trip:** enter and leave the goggle menu while watching. The live encoder output is fixed 1280x720, so entering the menu is expected to cause a stall/encoder restart (page shows `Waiting for video…` for up to ~10 s, then recovers on its own), not a resolution change.
- [ ] **Step 7: Encoder idle:** close the page, wait >10 s; `cat /tmp/portal.log` shows the RTSP session closed.
- [ ] **Step 8: Client mode:** WiFi → Client mode, Apply → `pidof portal` returns one PID; `/tmp/portal.log` says `web viewer only`; from a device on the same network `http://<goggle-ip>/` plays video, `curl -si http://<goggle-ip>/anything` → `404`, `dig @<goggle-ip> example.com` times out (nothing on :53). Switch back to AP → captive portal works again.
- [ ] **Step 9: Long watch:** watch ≥ 3 minutes; no periodic skips, latency does not grow.
- [ ] **Step 10: Phone lock/unlock:** lock the phone, unlock, reload the page within 10 s; the viewer recovers without pilot action.
- [ ] **Step 11: Two phones:** two phones watch at the same time.
- [ ] **Step 12: Real SPS fixture:** capture the goggle's real live SPS (e.g. `ffprobe -show_streams rtsp://<ip>:8554/hdzero`, or save a few seconds with `ffmpeg -i rtsp://<ip>:8554/hdzero -c copy -f h264 goggle_live.h264`) and add it as a `test/portal` fixture with an assertion in `test_h264.c` (width/height/codec observed).
- [ ] **Step 13: SPS VUI timing:** check the SPS VUI timing (`num_units_in_tick`/`time_scale`) matches 30 fps; if it reports 60, playback timing will be wrong. Note the result.
- [ ] **Step 14: Commit** any fixes from the steps above with the owning task's message prefix.
