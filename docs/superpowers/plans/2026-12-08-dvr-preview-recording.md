# DVR Preview Recording Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** While recording, `record` also writes a small H.264 fragmented-MP4 preview (`<base>.preview`) of every clip from the live encoder; the gallery plays it; every place that deletes or renames clips carries it along.

**Architecture:** A new `preview` module in `src/record/` owns a bounded frame queue and a writer thread; encoder/audio callbacks only enqueue (never touch the SD card), so the main recording can't be stalled by the preview. The writer drives a muxer through a small ops table (real one wraps `ffpack`, tests use a fake). `main.c` keeps the live encoder running during recordings and calls the module at file open/rollover/close. Portal and goggle-side file handling learn the new sidecar.

**Tech Stack:** C (gnu11), pthreads, libavformat 59.16 (`lib/ffmpeg`, device), Allwinner MPP encoders, portal C + plain JS page.

**Spec:** `docs/superpowers/specs/2026-12-08-dvr-preview-recording-design.md`

## Global Constraints

- The main recording is never affected: no preview call made from `vv_onFrame`, `aa_onFrame`, `vvLive_onFrame`, `record_closeFile` or the main loop may block on the SD card or on the writer thread. Preview failure is never reported as a recording failure; `record_control` replies unchanged.
- Main file output, naming, sync behaviour unchanged. No fsync/fdatasync on the preview.
- Preview name: clip path with its final extension replaced by `.preview` (`hdz_0242.mp4` → `hdz_0242.preview`, `hot_hdz_0184.ts` → `hot_hdz_0184.preview`), same folder.
- Preview stream = live encoder: H.264 1280×720, 30 fps, keyframe every 1 s, **3072 kbps** (`[venc_live] kbps=3072` in `mkapp/app/app/record/confs/record.conf`; the app copies this file per recording in `dvr.c`, so no app change for the default).
- Fragmented MP4: `movflags=frag_keyframe+empty_moov+default_base_moof`; plus a closing index if the device's libavformat writes one browsers use.
- Every preview file starts on an IDR with SPS/PPS; timestamps relative to the preview's first frame.
- The portal must not include `src/record` headers (existing rule in `src/portal/recordings.h`).
- Goggle 2 target: build in `build_goggle2` (`-DHDZ_GOGGLE=OFF -DHDZ_GOGGLE2=ON`). Ask the pilot before deploying or restarting anything on the goggle; keep a backup of replaced binaries.

## Review Focus

1. Writer thread stuck on a slow/stalled card for seconds → producers keep returning immediately, queue overflow fails only this clip's preview, next clip's preview works (Task 1 test `queue_full_never_blocks`).
2. Recording stopped/rolled over while the writer is mid-write → old preview closed cleanly, new one starts on the next IDR, no frames of clip N in clip N+1's preview (Task 1 test `restart_closes_previous`).
3. Live view connected/disconnected during a recording → live encoder keeps running for the preview; disconnect doesn't stop it (Task 2 test `live_should_run_*`).
4. Hot-marking or deleting a clip that has a preview, on goggle and in portal → no orphan `.preview`, no clip left without its preview after rename (Task 3 and Task 4 tests).
5. Old clip without preview, `.ts` with preview, HEVC `.mp4` on a browser without HEVC → plays preview / plays preview / shows "download instead" (Task 5 manual check list).

---

### Task 1: Preview writer module

**Files:**
- Create: `src/record/preview.h`, `src/record/preview.c`
- Test: `test/record/test_preview.c`; Modify: `test/record/Makefile` (target `test_preview`, added to `all` and `run`)

**Interfaces:**
- Produces:
```c
typedef struct preview preview_t;   /* opaque */

typedef struct {
    int width, height, fps;
    bool audio; int sample_rate, channels, bits_per_sample;   /* AAC, same as main */
} preview_info_t;

typedef struct {
    /* All called only on the writer thread. */
    void *(*open)(const char *path, const preview_info_t *info,
                  const uint8_t *sps, size_t sps_len, void *ctx);        /* NULL = failed */
    int  (*write)(void *mux, int stream /*0=video,1=audio*/, const uint8_t *data, size_t len,
                  bool key, uint64_t pts_us);                            /* <0 = failed */
    int  (*close)(void *mux);                                            /* <0 = failed */
    uint64_t (*free_bytes)(const char *path, void *ctx);                 /* card free space */
    void (*log)(const char *msg, void *ctx);                             /* may be NULL */
} preview_ops_t;

typedef struct { unsigned opened, closed, failed, dropped; } preview_stats_t;

#define PREVIEW_QUEUE_BYTES (4u * 1024 * 1024)   /* ~10 s at 3 Mbit/s */

bool preview_name(const char *clip_path, char *out, size_t cap);
preview_t *preview_create(const preview_ops_t *ops, void *ctx, size_t queue_bytes,
                          uint64_t min_free_bytes);
void preview_destroy(preview_t *p);                 /* stops, joins writer */
void preview_start(preview_t *p, const char *clip_path, const preview_info_t *info);
void preview_video(preview_t *p, const uint8_t *data, size_t len, bool key, uint64_t pts_us,
                   const uint8_t *sps, size_t sps_len);   /* sps only with key frames */
void preview_audio(preview_t *p, const uint8_t *data, size_t len, uint64_t pts_us);
void preview_stop(preview_t *p);
bool preview_wait_idle(preview_t *p, int timeout_ms);     /* queue empty, writer not in a call */
void preview_stats(preview_t *p, preview_stats_t *out);
bool preview_live_should_run(bool consumer, bool recording, bool paused, bool enabled);
```
- Semantics: `start` / `video` / `audio` / `stop` copy into the queue under a mutex held only for the memcpy and return; they never wait for the writer. `start` while a preview is active implies `stop` first. After `start`, video and audio are dropped until the first `key` video frame; the writer calls `open` on it (with its `sps`), and that frame's pts becomes base 0 for both streams; audio with pts < base is dropped. If a frame doesn't fit in the queue, the current preview is marked failed: queued items for it are discarded, `close` is called, further frames are dropped until the next `start`. `write`/`open` failure or `free_bytes(path) < min_free_bytes` (checked before `open` and after each 1 MiB written) do the same. Each failure counts once in `failed` and logs one line via `log`. `preview_live_should_run` = `enabled && !paused && (consumer || recording)`.

- [ ] **Step 1: Write failing tests** in `test/record/test_preview.c` with a fake ops table that records calls (path, stream, pts, key) and can be told to fail `open`/`write`, report low free space, or block in `write` on a condition variable:
  - `name_cases`: `/a/hdz_0242.mp4`→`/a/hdz_0242.preview`; `hot_hdz_0184.ts`→`hot_hdz_0184.preview`; `/a.b/noext` → false; cap 5 → false.
  - `waits_for_idr`: start; video P(pts 1 000 000); audio(1 010 000); video I(5 000 000, sps); video P(5 033 333); audio(5 010 000) → `open` once with the sps; writes: video key pts 0, audio pts 10 000, video pts 33 333; nothing before.
  - `stop_then_frames_ignored`: start, I, stop, P → one open, one close, P not written.
  - `restart_closes_previous`: start("a.mp4"), I, start("b.mp4"), P, I → close(a) before open(b); P dropped; b's first write has pts 0.
  - `write_error_fails_clip`: write returns -1 on 2nd call → closed, `failed==1`, further frames dropped; next start + I → opened again.
  - `open_null_fails_clip`: open returns NULL → `failed==1`, no write/close calls.
  - `low_space_fails_clip`: free_bytes below min → no open, `failed==1`.
  - `queue_full_never_blocks`: queue_bytes 64 KiB, write blocks; push 100 × 4 KiB frames → each `preview_video` returns in < 5 ms (measure with `clock_gettime`); after unblocking, `failed==1`; next start + I → opened.
  - `live_should_run_*`: table of the 16 combinations.
  - Every test ends with `preview_wait_idle(p, 1000) == true` and `preview_destroy`.
- [ ] **Step 2: Run** `make -C test/record test_preview && test/record/test_preview` — Expected: compile error (`preview.h` missing).
- [ ] **Step 3: Implement** `preview.c`: one writer pthread, item list (`OPEN`/`FRAME`/`CLOSE` with a per-clip generation number so stale items of a failed clip are skipped), byte accounting against `queue_bytes`, condition variable to wake the writer.
- [ ] **Step 4: Run** `make -C test/record run` — Expected: `test_preview` all PASS plus existing tests; also run once under `-fsanitize=thread` (`make -C test/record test_preview CFLAGS+=-fsanitize=thread`) with no reports.
- [ ] **Step 5: Commit** `feat(record): preview writer with bounded queue`

---

### Task 2: Wire the preview into `record`

**Files:**
- Modify: `src/record/ffpack.h`, `src/record/ffpack.c` (add `int ffpack_startWithOptions(FFPack_t *ff, const char *movflags)`; `ffpack_start` unchanged)
- Create: `src/record/preview_ffpack.c` (`extern const preview_ops_t preview_ffpack_ops;`)
- Modify: `src/record/record.h` (`preview_t *preview;` in `RecordContext_t`), `src/record/main.c`, `mkapp/app/app/record/confs/record.conf` (`[venc_live] kbps=3072`)

**Interfaces:**
- Consumes: Task 1 API.
- Produces: `.preview` files on the card next to each clip.

- [ ] **Step 1: `preview_ffpack_ops`** — `open`: `ffpack_openFile`, video stream `AV_CODEC_ID_H264` with `info` size/fps and `sps` as `spsData`, AAC stream when `info->audio`, `ffpack_startWithOptions(ff, "frag_keyframe+empty_moov+default_base_moof")`; `write`: `ffpack_input(ff, stream_index, …, pts_us / 10)` (ffpack time base is 10 µs); `close`: `ffpack_close`, <0 if any field <0; `free_bytes`: `statvfs` on the path's directory; `log`: `rec_dbg_log("preview %s", msg)`. If libavformat 59.16 supports `global_sidx` with these flags and the result plays in Chrome/Firefox, add it (check on device in Task 6; leave out otherwise).
- [ ] **Step 2: `main.c` hooks**
  - `main()`: `recCtx.preview = preview_create(&preview_ffpack_ops, NULL, PREVIEW_QUEUE_BYTES, min_free)` with `min_free = 2 × params.minDiskSize MB` (preview stops before the main `full` check). NULL → log and run without previews.
  - After each successful main open (`record_start` after `ffpack_start`, and the rollover path after its open): `preview_start(recCtx->preview, sFile, &info)` (live `[venc_live]` width/height/fps, main audio params), then `vi2venc_requestIFrame(recCtx->vvLive)` if `vi2live_started`.
  - `record_closeFile()`: `preview_stop(recCtx->preview)` before `ffpack_close` of the main file.
  - `vvLive_onFrame()`: after the existing avshare calls, `preview_video(…, frameType == FRAME_typeI, pts, spspps.pBuffer, spspps.nLength)` (pts in µs as received).
  - `aa_onFrame()`: `preview_audio(recCtx->preview, frameData, frameLen, pts)`.
  - `live_run()`: start/stop by `preview_live_should_run(avshare_connected(MEDIA_VIDEO), recCtx->ff != NULL, control_paused, recCtx->enableLive)`. The live encoder starts within one main-loop tick (~100 ms) of a recording start; the preview missing that first fraction of a second is accepted.
  - Shutdown: `preview_destroy` after recording stop.
- [ ] **Step 3: Build** `cmake --build build_goggle2 --target record` — Expected: builds with no new warnings. `make -C test/record run` still passes.
- [ ] **Step 4: Bump `[venc_live] kbps=2048` → `3072`** in the shipped `record.conf`.
- [ ] **Step 5: Commit** `feat(record): write fragmented MP4 preview beside every clip`

---

### Task 3: Goggle-side sidecar handling

**Files:**
- Modify: `src/record/rolling.c` (`rolling_delete_clip`), `src/ui/page_playback.c` (`mark_video_file`)
- Test: create `test/record/test_rolling.c`; Modify `test/record/Makefile` (target `test_rolling`, in `all`/`run`)

**Interfaces:**
- Consumes: naming rule from Global Constraints (rolling/page_playback compute `<base>.preview` themselves from the clip name, like the `.jpg`).

- [ ] **Step 1: Failing tests** in `test_rolling.c` on a `mkdtemp` dir: `delete_removes_preview` (clip, `.jpg`, star file, `.preview` → all gone); `delete_without_preview_ok` (returns 0); `preview_not_candidate` (`rolling_is_candidate("hdz_0242.preview") == false`); `scan_ignores_preview` (`rolling_scan` on a dir with one clip + its preview returns 1).
- [ ] **Step 2: Run** `make -C test/record test_rolling && test/record/test_rolling` — Expected: `delete_removes_preview` FAILS (preview left behind), others pass.
- [ ] **Step 3: Implement** — `rolling_delete_clip`: unlink `<base>.preview` after the clip, like the `.jpg`. `mark_video_file`: one more `mv <label>.preview hot_<label>.preview` next to the `.jpg` move. (Goggle delete `rm <label>.*` already covers the preview.)
- [ ] **Step 4: Run** `make -C test/record run` — Expected: all PASS. `cmake --build build_goggle2 --target HDZGOGGLE` builds.
- [ ] **Step 5: Commit** `feat(record): previews follow their clip on delete, hot mark and rolling`

---

### Task 4: Portal API

**Files:**
- Modify: `src/portal/recordings.h`, `src/portal/recordings.c`, `src/portal/api.c`
- Test: `test/portal/test_recordings.c`, `test/portal/test_api.c` (keep every existing CHECK)

**Interfaces:**
- Produces:
```c
bool rec_preview_name(const char *name, char *out, size_t cap);      /* hdz_1.mp4 -> hdz_1.preview */
rec_status_t rec_open_preview(const char *dir, const char *name, const rec_current_t *cur,
                              int *fd, uint64_t *size);   /* NOT_FOUND if clip or preview missing; BUSY if current */
```
  - `GET /api/recordings` entries gain `"preview":true|false`.
  - `GET|HEAD /api/recordings/<file>/preview` → `video/mp4`, `Accept-Ranges`, 206/416 exactly like the clip route (factor the clip's range-serving code into one static helper used by both).

- [ ] **Step 1: Failing tests** — recordings: `preview_flag` (clip with/without `.preview` → true/false in JSON); `list_skips_preview` (a lone `x.preview` isn't listed); `delete_removes_preview`; `hot_renames_preview` (mark and unmark; preview follows, name matches the new clip name); `hot_without_preview_ok`; `open_preview_busy_when_current`. api: `preview_route_full` (200, `Content-Type: video/mp4`, length = file size), `preview_route_range` (`Range: bytes=10-19` → 206, `Content-Range: bytes 10-19/<size>`), `preview_route_missing` (404 `not_found`), `preview_route_auth` (no token → 401), `preview_route_post` (405).
- [ ] **Step 2: Run** `make -C test/portal run` — Expected: new tests FAIL, old ones PASS.
- [ ] **Step 3: Implement** in `recordings.c` / `api.c` (route `"/preview"` next to `"/thumb"`).
- [ ] **Step 4: Run** `make -C test/portal run` — Expected: all PASS.
- [ ] **Step 5: Commit** `feat(portal): preview flag and preview stream route`

---

### Task 5: Gallery plays previews

**Files:**
- Modify: `src/portal/www/recordings.html`, `src/portal/www/recordings.css`

**Interfaces:**
- Consumes: Task 4 JSON `preview` flag and `/api/recordings/<file>/preview`.

- [ ] **Step 1: Behaviour**
  - `activate(c)`: `c.recording` → live (unchanged); `c.preview` → `openPlayer(c)` with `v.src = url(c.file) + '/preview'` (also for `.ts`); no preview + `.mp4` → `openPlayer(c)` with the original (today); no preview + `.ts` → download (today).
  - Tile play overlay: `.ts` with preview shows ▶, not "Download to play".
  - Player top bar shows a `Preview` label when playing a preview.
  - Fallback: existing `onerror`, plus `loadedmetadata` with `v.videoWidth === 0` → same fallback (black-frame HEVC on Chromium).
  - Download in the sheet stays `url(f) + '?download=1'` (original).
- [ ] **Step 2: Check with the dev server** (`test/portal/dev_server`, fixture dir with: H.264 `a.mp4` + `a.preview` (any H.264 fragmented mp4: `ffmpeg -i in.mp4 -c copy -movflags frag_keyframe+empty_moov+default_base_moof a.preview`), `b.ts` + `b.preview`, `c.mp4` HEVC without preview, `d.ts` without preview). Desktop Chromium + Firefox, phone width: a/b play the preview with label and stars seek; c shows "download instead" on Chromium, plays on Firefox; d downloads; Download always fetches the original.
- [ ] **Step 3: Commit** `feat(portal): gallery plays clip previews`

---

### Task 6: On-device verification

Needs the pilot: building is fine, but **ask before deploying** (`record`, `portal`, `HDZGOGGLE`, `record.conf` to the Goggle 2); keep backups of replaced files.

- [ ] **Step 1: Deploy** the Goggle 2 build of `record`, `portal`, `HDZGOGGLE` and the new `record.conf` (with the pilot).
- [ ] **Step 2: Formats and lifecycle** — on 720p HDZero record 3 clips (one with a rollover, set `duration` short in the conf for the test), mp4 and ts: each clip has a `.preview`; `ffprobe` on each shows H.264 1280×720 30 fps, AAC, `moof` fragments; a copy truncated at 60% still plays to its end; the closing index (if added) makes seek-to-end instant in Chrome.
- [ ] **Step 3: Main recording unaffected** — repeat the Step 0 run from the spec (phases A/B/C) with the real preview writer: main fps 60.00, 0 frame gaps in every phase; record CPU/SD numbers in the spec.
- [ ] **Step 4: Sources** — the pilot records on analog (PAL and NTSC), HDMI and 720p HDZero; 1080p and 540p90 if a VTX is available, else review the capture/scaling path for them. For each: preview picture correct (aspect, no corruption, smooth motion). If a source needs different live-encoder settings, write per-source `[venc_live]` in `dvr_update_record_conf()` (`src/core/dvr.c`) with a test in `test/record/test_dvr_naming.c`'s style, then re-check.
- [ ] **Step 5: Phone** — AP and client mode: preview plays without buffering, star seek lands in ~1 s; live view still works during a recording.
- [ ] **Step 6: File handling** — hot mark/unmark and delete on the goggle and in the portal; let rolling reclaim a clip: no orphan `.preview`, none missing.
- [ ] **Step 7: Power pull** mid-recording: the preview plays up to roughly where the main file's data ends.
- [ ] **Step 8: Commit** spec updates (results) and any fixes, one `fix(...)` commit per fix.
