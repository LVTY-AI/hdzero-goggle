#ifndef __PREVIEW_H__
#define __PREVIEW_H__

/*
 * Preview writer: a small H.264 copy of each DVR clip, written from the live
 * encoder next to the clip as <base>.preview.
 *
 * Producer calls (start/video/audio/stop) only copy into a bounded queue and
 * return; they never wait for the writer. Only the module's writer thread calls
 * the muxer ops, so SD-card stalls never reach the main recording.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct preview preview_t; /* opaque */

typedef struct {
    int width, height, fps;
    bool audio;
    int sample_rate, channels, bits_per_sample; /* AAC, same as main */
} preview_info_t;

typedef struct {
    /* All called only on the writer thread. */
    void *(*open)(const char *path, const preview_info_t *info,
                  const uint8_t *sps, size_t sps_len, void *ctx); /* NULL = failed */
    int (*write)(void *mux, int stream /*0=video,1=audio*/, const uint8_t *data, size_t len,
                 bool key, uint64_t pts_us);                      /* <0 = failed */
    int (*close)(void *mux);                                      /* <0 = failed */
    uint64_t (*free_bytes)(const char *path, void *ctx);          /* card free space */
    void (*log)(const char *msg, void *ctx);                      /* may be NULL */
} preview_ops_t;

typedef struct {
    unsigned opened, closed, failed, dropped;
} preview_stats_t;

#define PREVIEW_QUEUE_BYTES (4u * 1024 * 1024) /* ~10 s at 3 Mbit/s */

/* Clip path with its final extension replaced by ".preview". */
bool preview_name(const char *clip_path, char *out, size_t cap);

preview_t *preview_create(const preview_ops_t *ops, void *ctx, size_t queue_bytes,
                          uint64_t min_free_bytes);
void preview_destroy(preview_t *p); /* stops, joins writer */
void preview_start(preview_t *p, const char *clip_path, const preview_info_t *info);
void preview_video(preview_t *p, const uint8_t *data, size_t len, bool key, uint64_t pts_us,
                   const uint8_t *sps, size_t sps_len); /* sps only with key frames */
void preview_audio(preview_t *p, const uint8_t *data, size_t len, uint64_t pts_us);
void preview_stop(preview_t *p);
bool preview_wait_idle(preview_t *p, int timeout_ms); /* queue empty, writer not in a call */
void preview_stats(preview_t *p, preview_stats_t *out);
/* ADTS header length (7, or 9 with CRC) when data starts with an ADTS sync word and
 * len covers the whole header; 0 otherwise (not ADTS, too short, NULL). */
size_t preview_adts_header_len(const uint8_t *data, size_t len);
bool preview_live_should_run(bool consumer, bool recording, bool paused, bool enabled);

#endif
