# Captive-portal live view — design

Date: 2026-11-07
Status: approved

## Intent

A bystander at the flying field should be able to watch the pilot's live
goggle feed on their own phone, with no app, no setup, and without turning
off mobile data.

Today the goggle's AP mode exposes `rtsp://<goggle-ip>:8554/hdzero`. In
practice this works at home but never in the field: Android marks the goggle
WiFi as "no internet" and keeps mobile data as the default network, so an
RTSP player's traffic leaves over cellular and never reaches the goggle.
The only workaround (turn off mobile data, install an RTSP player, type a
URL) is not something you can ask of a stranger.

The fix is to turn the goggle's AP into a **captive portal**. Phones that join
detect a "sign in to network" page and open it automatically in a window that
is bound to the WiFi network. That page plays the live feed in the browser.

## Goals

- A phone that joins the goggle AP is prompted with a sign-in page, which plays
  the live video.
- Works on Android without touching mobile data settings or installing anything.
- Latency comparable to today's RTSP (~1 s is fine).
- Existing RTSP stream on port 8554 keeps working.

## Non-goals

- QR code for joining the AP (handled separately, out of scope).
- Optimising for many simultaneous viewers.
- The pilot's own phone / any special pilot UX.
- Audio.
- Captive portal in client (STA) mode. Client mode only gets the plain web
  viewer (see "Client mode" below); no DNS or redirects there.
- Anything on the page besides the video (no OSD, no controls, no branding
  beyond a page title).

## Anti-goals

- A stranger on the AP must not be able to reach DVR recordings / SD card
  contents, settings, or anything beyond the live feed. The live stream itself
  is not sensitive (the pilot flies analog, which anyone can receive).
  "Not NSA-grade" — no authentication, no TLS needed; just don't expose
  anything else over HTTP.
- **Accepted risk (user decision):** while the pilot is in the goggle menu,
  the live encoder captures the menu screen, so viewers see it — including the
  WiFi page, where passwords may be visible while being typed. This is today's
  RTSP behaviour too (confirmed by the user in VLC). No change is made; the page
  simply shows whatever the live stream carries.
- Must not destabilise the existing `rtspLive` / recording path. A crash in the
  new code must not kill RTSP or recording.

## Constraints (from the codebase)

- **Video source.** A dedicated live encoder (`mkapp/app/app/record/confs/record.conf`,
  `[venc_live]`) produces **H.264, 1280x720, 30 fps, ~2 Mbps**, separate from
  the recording encoder. The `record` app publishes frames into a SysV shared
  memory ring; `rtspLive` (`src/rtspLive`, live555-based, built from this repo)
  reads it via `src/rtspLive/stream/avshare.c`.
- **The shared-memory ring is single-consumer.** `avshare_readFrame` marks
  frames consumed (`wflag = 1`). A second process reading it would steal frames
  from `rtspLive`. The new component must therefore **not** read shared memory;
  it consumes `rtspLive` over RTSP on loopback instead. `rtspLive` uses
  `reuseFirstSource = True`, so additional RTSP clients share the one source.
- **Port 80 is currently taken by `rtspLive`.** `announceStream()` in
  `src/rtspLive/main.cpp` calls `setUpTunnelingOverHTTP(80 || 8000 || 8080)`.
  Captive-portal probes always hit port 80, so this must stop.
- **Browsers cannot play RTSP.** WebCodecs is unavailable because it requires a
  secure context and the page is served over plain `http://`. The chosen path
  is **fMP4 + Media Source Extensions (MSE)**.
- **The viewer must stay in the captive-portal window.** Opening the same URL
  in a regular browser tab on Android will route over mobile data and fail —
  exactly today's bug. The design relies on the OS portal window.
- **Toolchain/runtime.** ARM 32-bit, musl. Bundled BusyBox
  (`mkapp/app/services/busybox`) provides `dnsd`, `udhcpd`, `httpd`.
  live555 is already vendored in `lib/live`.
- AP mode is brought up by the generated `/tmp/wlan_start_ap.sh`
  (`page_wifi_update_services()` in `src/ui/page_wifi.c`) and torn down by
  `mkapp/app/script/wlan_stop.sh`.

## Design

### Overview

```
phone ──DNS──▶ dnsd (every name → goggle IP)
phone ──HTTP:80──▶ portal ── RTSP 127.0.0.1:8554 ──▶ rtspLive ◀── shm ◀── record
                     │
                     ├─ GET /        → viewer page (embedded HTML+JS)
                     ├─ GET /live    → endless fMP4 stream (H.264 remuxed, no transcode)
                     └─ anything else → 302 redirect to http://<goggle-ip>/
```

Runs whenever WiFi is enabled. No new user setting.

- **AP mode** (`portal -i <goggle-ip>`): full captive portal: DNS on :53
  answers every name with the goggle IP, unknown paths 302 to it.
- **Client mode** (`portal`, no `-i`): web viewer only. No DNS socket (must
  not hijack names on someone else's network), unknown paths get `404`.
  Viewers browse to `http://<goggle-ip>/` themselves. Exposure on that network
  is the same as the existing RTSP on 8554: the live feed, nothing else.

### 1. Network side (AP start script, `src/ui/page_wifi.c`)

- Start `dnsd` so that every DNS name resolves to the goggle's AP IP
  (`g_setting.wifi.ip_addr`). BusyBox `dnsd` with a config whose wildcard
  answers all names, or equivalent — builder's choice of exact mechanism,
  but the requirement is: any hostname a phone looks up returns the goggle IP.
- `udhcpd.conf`: hand out the goggle IP as both `dns` and `router`. This replaces
  the current bogus `opt dns 0.0.0.0` and `opt router <gateway>` (the configured
  gateway does not exist on the AP network).
- Drop `route add default gw <gateway>` from the AP script (pointless in AP mode).
- Start `portal` after `rtspLive`.
- `wlan_stop.sh`: also kill `dnsd` and `portal`.

### 2. `rtspLive` change

- Stop claiming port 80: limit `setUpTunnelingOverHTTP` to 8000/8080.
  RTSP on 8554 is unchanged.

### 3. New program `portal` (C/C++, in this repo, built by CMake like `rtspLive`)

- Single process. Crash-isolated from `rtspLive`.
- Uses live555's `RTSPClient` (from `lib/live`) to pull
  `rtsp://127.0.0.1:8554/hdzero` (stream name/port from `record.conf` `[live]`
  like `rtspLive` does, falling back to the same defaults). Reconnects on
  failure/EOF with a short back-off; `rtspLive` may be started after `portal`
  or restarted on mode switches.
- **On-demand RTSP session.** An open RTSP session is what turns the live
  hardware encoder on: `H264FramedLiveSource` → `avshare_connect`, and
  `record`'s `live_run()` (`src/record/main.c:975`) runs the live encoder only
  while a reader is connected. `portal` therefore opens the RTSP session when
  the first `/live` client arrives and closes it ~10 s after the last one
  leaves (linger avoids encoder churn on page reloads). No viewers → no extra
  encoder load, same as today. A new viewer's startup time includes encoder
  start plus the first keyframe (live GOP is ~1 s).
- Remuxes H.264 access units into fragmented MP4: one init segment
  (`ftyp`+`moov` built from SPS/PPS) followed by `moof`+`mdat` fragments.
  No transcoding.
- HTTP server on port 80:
  - `GET /` → viewer page (HTML/JS embedded in the binary; no files served
    from disk).
  - `GET /live` → `Content-Type: video/mp4`, chunked/unbounded response:
    init segment, then fragments starting at the next keyframe, as they arrive.
  - Any other method/path (including Android's `/generate_204`, Apple's
    `/hotspot-detect.html`, arbitrary hosts) → `302` to `http://<goggle-ip>/`.
  - Must not expose any filesystem path.
- Multiple `/live` clients each get their own HTTP connection fed from the one
  RTSP session; no tuning for viewer count beyond "doesn't fall over with a few".
- A slow client must not stall others or grow memory without bound — drop
  fragments for that client (and resume at the next keyframe) or disconnect it.

### 4. Viewer page

- Full-screen video only, black background, `muted autoplay playsinline`.
- JS: `fetch('/live')`, read the body stream, append chunks to an MSE
  `SourceBuffer` (`video/mp4; codecs="avc1.xxxxxx"` derived from SPS — the server
  can expose the codec string, e.g. via a header or embedded in the page).
- Latency control: if the buffered range runs more than ~1 s ahead of
  `currentTime`, seek to near the live edge. Trim old buffered data periodically.
- Reconnect automatically when the stream ends or errors; show "Waiting for
  video…" while there is no data (encoder starting, mode switch / input
  reconfiguration, `rtspLive` restarting). Note: in the goggle menu the stream
  carries the menu screen, not a gap — see accepted risk above.
- If MSE (and iOS `ManagedMediaSource`) is unavailable, show a short message
  that this phone can't play the feed. iPhone is best-effort: use
  `ManagedMediaSource` when present, but it is untested (no iPhone available).

### 5. Unchanged

- STA mode, SSH (dropbear) behaviour, RTSP on 8554, recording.

## Decisions made by me (not explicitly by the user)

- Separate `portal` process consuming loopback RTSP, rather than adding HTTP
  to `rtspLive` — for crash isolation and the single-consumer shm ring.
- `portal` serves HTTP itself on port 80 instead of BusyBox `httpd`, so the
  portal redirect, page and stream live in one place.
- fMP4 over a single long HTTP response + MSE, instead of HLS (latency) or
  WebSocket (unnecessary).
- Portal is always on in AP mode; no new setting.
- `portal` holds its RTSP session only while someone watches (10 s linger),
  so the live encoder isn't running for nobody.
- `rtspLive` keeps RTSP-over-HTTP tunnelling on 8000/8080; only port 80 is freed.
- iPhone: best-effort with graceful message.

## Left to the builder

- fMP4 muxing implementation (hand-written minimal muxer is expected; no ffmpeg dependency required).
- HTTP server implementation details (live555's event loop vs. a small thread-per-client server).
- Exact `dnsd` invocation/config.
- Viewer JS structure, latency thresholds, trimming policy.
- Logging (follow `system_script` convention: `/tmp/<name>.log`).

## Verification

- Android phone with mobile data **on** joins the goggle AP → "Sign in to network"
  appears → tapping it shows live video within a few seconds, latency ~1 s.
- RTSP on 8554 still plays in VLC from a laptop at the same time.
- `curl http://<goggle-ip>/anything` → 302 to `/`; no path returns SD card content.
- Killing `portal` does not affect RTSP or recording; killing/restarting
  `rtspLive` makes the page show "Waiting for video…" and recover.
- Entering and leaving the goggle menu: the page keeps playing or recovers on
  its own after the input switch (menu content visible is expected).
- With no viewer connected for >10 s, the live encoder is off (no RTSP session
  from `portal`).
- Switching WiFi to STA mode or off stops `dnsd` and `portal`.
