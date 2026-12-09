# DVR preview recording — design

Date: 2026-12-08
Status: approved
Builds on: `2026-11-29-portal-recordings-gallery-design.md`, `2026-11-29-recordings-gallery-redesign-design.md`

## Intent

The pilot uses the phone gallery in the field for two things: **finding the right
clip** and **watching a whole recording quickly**. Today neither works for real
recordings. Measured on a Goggle 2 (2026-12-08):

- Recordings are HEVC 720p50/60 at `kbps=24000` (~26 Mbit/s with audio).
- The goggle's WiFi (XR819, HT20 MCS7) tops out at ~30 Mbit/s raw TCP to a wired
  peer, and ~12 Mbit/s to a phone. Radio-bound: the same with the main app paused.
  The portal and SD card are not the bottleneck (portal 25–31 Mbit/s).
- So a full-quality clip streams at ≤1× real time: Firefox Android plays HEVC but
  buffers constantly; desktop Chromium on Linux shows a black frame (no HEVC
  decoder, audio plays, no error). `.ts` clips can't play in a browser at all.

Fix: while recording, also write a small **preview** of every clip — H.264, so any
browser plays it, at a bitrate a phone link carries with headroom. The gallery plays
the preview; Download still gets the original.

## Goals

- Every recording started after this ships gets a preview file, for both `.mp4` and
  `.ts` main recordings, with WiFi on or off.
- The preview plays smoothly in the gallery on a phone at ~12 Mbit/s, with quick
  seeking, in Chrome, Firefox and Safari (desktop and mobile).
- After a power cut, the preview is as recoverable as the main recording is today:
  no extra syncs, kernel writeback as now; fragmented MP4 makes whatever reached
  the card playable without a closing index.
- Preview files follow their clip everywhere: delete, hot mark/unmark (goggle
  playback page and portal), rolling reclaim.
- Preview files never show up as clips (goggle playback list, portal list, rolling
  candidates).

## Non-goals

- Creating previews for clips recorded before this ships (old clips keep today's
  behaviour: `.mp4` plays the original, `.ts` downloads).
- Playing the preview of a recording still in progress (the recording tile keeps
  "Watch live"). Fragmented MP4 makes this possible later.
- A user setting to turn previews off. *(Builder's call — see "Calls made".)*
- Changing the main recording in any way: codec, bitrate, container, naming.

## Anti-goals (failure even if previews work)

- **The main recording is affected.** Any preview problem — encoder error, mux
  error, SD write error or stall, disk full — closes the preview and nothing else.
  The main file keeps recording, rolls over and closes exactly as today. No frame
  drops in the main recording attributable to the preview.
- Live view (`rtspLive` → portal `/live`) breaks or degrades while recording.

## Constraints (from the code today)

- `record` (`src/record/main.c`) already runs two hardware encoders from one camera
  input: main (`vv`, `[venc]`) and live (`vvLive`, `[venc_live]`, H.264 720p30
  2048 kbps, keyframe every `fps` frames since `gop=0`). The live encoder runs only
  while `rtspLive` has a consumer (`live_run()` / `avshare_connected()`), and is
  suppressed while `control_paused`.
- Live frames arrive in `vvLive_onFrame()` (live encoder thread) and go to
  `avshare_addvid()`. Main frames arrive on the main encoder thread and are written
  through `ffpack` (libavformat) under `recCtx->mutex`. Audio arrives in
  `aa_onFrame()`.
- Main file open / rollover / close: `record_run()`, segment rollover
  (`record_closeFile(…, "segment_rollover")`), `record_closeFile()`. The goggle app
  starts and stops recording over the `record_control` queue with a per-recording
  config file (`src/core/dvr.c`).
- Anything ending in `.mp4` or `.ts` in `/mnt/extsd/DCIM/100HDZRO/` is treated as a
  clip by: the goggle playback page (`walk_sdcard()`, `src/ui/page_playback.c`),
  rolling (`rolling_is_candidate()`, `src/record/rolling.c`) and the portal
  (`src/portal/recordings.c`). Sidecars today: `<base>.jpg` thumbnail and
  `<base>.<ext>.star.txt`.
- Sidecar handling today: goggle delete is `rm <base>.*` (catches any `<base>.xxx`);
  goggle hot mark `mv`s clip, `.jpg` and star file one by one; rolling
  `rolling_delete_clip()` unlinks clip, star file, `.jpg`; portal `rec_delete` /
  hot rename handle clip, `.jpg`, star file.
- Hardware: Goggle 2, 2× Cortex-A7, 512 MB RAM. CPU is tight when WiFi is busy.
- Sources: the main encoder follows the source (`dvr.c` sets capture per source:
  720p HDZero, 1080p30/24, 540p90, HDMI 720p100/1080p50/60, AV-in PAL/NTSC); the live
  encoder is fixed 1280×720@30 H.264 from the same capture. `dvr.c` writes no
  `[venc_live]` today. Live view has been seen working on 720p HDZero and analog
  only.

## Approaches considered

- **A. Inside `record` — chosen.** Keep the live encoder running whenever a
  recording runs; `vvLive_onFrame()` also feeds a second `ffpack` writing the
  preview; audio from `aa_onFrame()` also goes to it. Preview open/rollover/close
  sits next to the main file's. Previews exist with WiFi off and line up exactly
  with their main file. Risk: touches the most critical process — handled by the
  isolation rule (anti-goals) and on-device measurement.
- **B. Inside `portal`.** Portal already receives the live stream over RTSP and
  muxes fMP4; it could write to disk while `/tmp/now_recording` shows a recording.
  Rejected: portal runs only while WiFi is on (no preview for most flights), an
  extra lossy hop, file boundaries won't match the main file's rollovers.
- **C. Separate process reading `avshare`.** Rejected: the live stream has a single
  consumer (`rtspLive`); a second reader would compete with live view.

The pilot chose A, with the preview written as **fragmented MP4**.

## Design

### Preview stream

- Source: the existing live encoder, unchanged pipeline. Live view and preview are
  the same stream.
- Default settings: H.264, 1280×720, 30 fps, **3072 kbps**, keyframe every 1 s
  (`gop=0` → `fps`). Set in the shipped `mkapp/app/app/record/confs/record.conf`
  `[venc_live]` and in any config the app writes per recording (`dvr.c`), if it
  writes `[venc_live]`. *(3 Mbit/s: ~4× headroom on a 12 Mbit/s phone link; live
  view rises from 2 to 3 Mbit/s, well within the link.)*
- Audio: the same AAC frames as the main file, when audio is enabled.

### Live encoder lifecycle

- `live_run()` keeps the live encoder running while **a live consumer is connected
  or a recording is running** (and not `control_paused`), instead of consumer only.
- When the encoder starts for a recording, the first preview frame must be an IDR
  with SPS/PPS (same rule as `vvLive_onFrame()` already applies for `avshare`).
- Feeding `avshare` is unchanged: frames still go to `rtspLive` only when it is
  connected.

### Preview file lifecycle

- Opened when the main file opens, with the same base name; new preview file on
  each main-file rollover; closed when the main file closes (stop, pause,
  live-stop, rollover, failure).
- At open/rollover, request an IDR from the live encoder; the preview starts at
  the first IDR after open (frames before it are dropped), so every preview file is
  independently playable.
- Preview timestamps are relative to the preview's own first frame. Exact sync to
  the main file is not required; seconds-level alignment is (stars `m:ss` from the
  main clip are used to seek the preview).

### File format and name

- Fragmented MP4 via libavformat: `movflags=frag_keyframe+empty_moov+default_base_moof`
  — one fragment per keyframe (~1 s). On a clean close, write an index so browsers
  seek without scanning (e.g. `global_sidx` or `mfra`, whichever the device's
  libavformat supports and browsers use); after a power cut, the file without the
  index must still play (seeking may be slower). No fsync/fdatasync on the preview,
  same as the main file; the main file's write and sync behaviour is unchanged.
- Name: `<base>.preview` in the same folder as the clip — e.g. `hdz_0242.mp4` →
  `hdz_0242.preview`; `hot_hdz_0184.ts` → `hot_hdz_0184.preview`. The extension is
  deliberately not `.mp4`, so no existing lister treats it as a clip, and the
  goggle's `rm <base>.*` delete removes it for free.
- Written while recording under a temporary name? **No** — written in place; the
  portal already hides the in-progress clip's actions (`recording: true`), and the
  same `recording` detection covers the preview (it has the same base name).

### Isolation (main recording first)

- Preview mux writes never hold `recCtx->mutex` while blocking on the SD card for
  longer than the main path tolerates; a preview write must not stall the main
  encoder thread. If the preview path blocks or fails, it is closed for the rest of
  that clip (logged via `rec_dbg_log`), and retried at the next rollover/start.
- Disk-full: preview stops before the main recording would (it never consumes the
  last of the space the main recording's `full` check relies on).
- Preview failure is not reported to the goggle app as a recording failure;
  `record_control` replies are unchanged.

### Sidecar handling (preview follows its clip)

| Place | Change |
|---|---|
| Goggle playback delete (`rm <base>.*`) | none — already matches `<base>.preview` |
| Goggle playback hot mark (`mark_video_file`) | also `mv <base>.preview hot_<base>.preview` |
| Rolling (`rolling_delete_clip`) | also unlink `<base>.preview` |
| Portal `rec_delete` | also unlink `<base>.preview` |
| Portal hot mark/unmark | also rename `<base>.preview` (same rules as `.jpg`) |
| Listers (`walk_sdcard`, `rolling_is_candidate`, portal list) | none — extension isn't `.mp4`/`.ts`; add a test that `.preview` is not listed |

### Portal API and gallery

- `GET /api/recordings`: each clip gains `"preview": true|false` (sidecar exists).
- `GET /api/recordings/<file>/preview`: serves the preview with
  `Content-Type: video/mp4`, Range support, same auth as the clip. 404 if none.
- Gallery second tap / play:
  - has preview → full-screen player plays the preview (works for `.ts` clips too);
  - no preview, `.mp4` → plays the original as today;
  - no preview, `.ts` → download as today.
- Download (sheet action) always downloads the original.
- Player shows a small "Preview" label so the pilot knows it isn't full quality.
- Player fallback: if the browser can't play what it's given (`error`), show the
  existing "download instead" message. Old no-preview `.mp4` clips are a mix of
  HEVC (720p HDZero, AV-in) and H.264 (1080p, 540p90, HDMI), and the API doesn't
  expose codec; Chromium without HEVC plays audio over a black frame with no error.
  So: after `loadedmetadata`, if `video.videoWidth === 0`, treat it as unplayable and
  show the fallback. No codec parsing in the portal.

## Step 0: measure before building

Before any preview code: on the Goggle 2 build with the CPU fix, record on 720p
HDZero with live view connected the whole time (portal `/live`), which already runs
both encoders together. Compare with live view off: main recording fps
(`record` fps status), CPU, SD write rate; repeat with a gallery download running.
Also approximate the extra preview writes (~0.4 MB/s) during recording.

- Main recording unaffected → build as designed.
- Main recording affected → lower preview quality first (bitrate, then fps) and
  re-measure. Anything beyond that is decided with the pilot after the numbers.

**Result (2026-12-08, Goggle 2, CPU-fix build `fix/cpu-busy-loops`, client mode,
720p HDZero, clip `hdz_0274.mp4`, 238.9 s, HEVC 60 fps):** main recording
unaffected → build as designed. Live encoder started by an RTSP consumer
(`rtsp://<goggle>:8554/hdzero`), preview writes simulated by `dd` 384 KB/s to the
card, download simulated by `cat <clip> | nc` to a wired PC.

| Phase (~60 s each) | Main fps | Frame gaps >1.5× | CPU busy | SD write | SD write-wait |
|---|---|---|---|---|---|
| A recording only | 60.00 | 0 | 50% | 2.80 MB/s | 281 ms/s |
| B + live encoder + preview writes | 60.00 | 0 | 58% | 3.22 MB/s | 379 ms/s |
| C + B + download (1.74 MB/s) | 60.00 | 0 | 68% | 3.18 MB/s (+1.63 read) | 465 ms/s |

All 14333 frame deltas are 16.7 ms. Timestamps are capture PTS
(`vv_onFrame`), so a drop would show as a gap. Not covered: the real muxer's CPU
in `record` (expected small at 3 Mbit/s), live-stream health during the run, other
sources — all in Verification below.

## Verification

- Unit tests (host): preview naming; listers ignore `.preview`; rolling and portal
  delete/rename carry the preview; API `preview` flag and route; fMP4 output of the
  preview muxer opens in ffprobe with fragments and plays after truncation.
- On device (Goggle 2 build, `HDZ_GOGGLE2=ON`):
  - Record 3 clips (incl. one rollover), mp4 and ts: each has a matching
    `.preview`; previews play in Chrome Android, Firefox Android, desktop Chromium.
  - **Every source must produce a correct preview** (picture, aspect, smooth
    motion): pilot tests 720p HDZero, analog (PAL/NTSC) and HDMI on device; 1080p
    and 540p90 checked if a VTX for them is available, otherwise by reviewing the
    capture/scaling path. If a source needs different live-encoder settings, `dvr.c`
    writes per-source `[venc_live]` into the per-recording config.
  - Main recording frame rate (`record` fps status) with preview on equals preview
    off; CPU and SD write rate recorded during recording ± live view ± download.
  - Pull power mid-recording: preview plays up to the cut.
  - Phone in AP mode and client mode: preview plays without buffering, seeks to a
    star within ~1 s.
  - Delete, hot mark/unmark on goggle and in portal; rolling reclaim: no orphans.

## Left to the builder

- Exact libavformat options for fragmenting and the closing index on the device's
  ffmpeg version.
- Threading for the preview writer (direct write on the live encoder thread with a
  timeout vs a small queue + writer thread) — whatever meets the isolation rule.
- How `ffpack` grows a "fragmented" option without changing the main file's output.

## Calls made (not asked)

- Name `<base>.preview` in the same folder (not a subfolder, not `.mp4`).
- Preview = live stream; 3072 kbps default; live view goes to 3 Mbit/s too.
- Always on, no setting. Costs ~12% more SD space per clip.
- In-progress previews not playable in this slice.
- Gallery labels the player "Preview".
- Black-frame detection via `videoWidth === 0` instead of portal codec parsing.
