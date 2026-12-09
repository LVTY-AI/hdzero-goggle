#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "preview.h"

static void check(int condition, const char *test, const char *message) {
    if (!condition) {
        fprintf(stderr, "FAIL: %s: %s\n", test, message);
        exit(1);
    }
}

#define CHECK(cond) check((cond), __func__, #cond)

/* ---- fake muxer ops ---------------------------------------------------- */

#define MAX_CALLS 512

typedef struct {
    char type; /* 'O' open, 'W' write, 'C' close */
    char path[64];
    int stream;
    bool key;
    uint64_t pts;
    size_t len;
    size_t sps_len;
    uint8_t sps0;
} call_t;

static struct {
    pthread_mutex_t lock;
    pthread_cond_t cond;
    call_t calls[MAX_CALLS];
    int ncalls;
    int writes;
    int fail_write_at; /* 1-based write number that fails, 0 = never */
    bool fail_open;
    bool block_write;
    uint64_t free_bytes;
    int logs;
    int mux_token;
} fake = {
    .lock = PTHREAD_MUTEX_INITIALIZER,
    .cond = PTHREAD_COND_INITIALIZER,
};

static void fake_reset(void) {
    pthread_mutex_lock(&fake.lock);
    fake.ncalls = 0;
    fake.writes = 0;
    fake.fail_write_at = 0;
    fake.fail_open = false;
    fake.block_write = false;
    fake.free_bytes = UINT64_MAX;
    fake.logs = 0;
    pthread_mutex_unlock(&fake.lock);
}

static call_t *fake_add(char type) {
    call_t *c = &fake.calls[fake.ncalls < MAX_CALLS ? fake.ncalls++ : MAX_CALLS - 1];
    memset(c, 0, sizeof(*c));
    c->type = type;
    return c;
}

static void *fake_open(const char *path, const preview_info_t *info, const uint8_t *sps,
                       size_t sps_len, void *ctx) {
    pthread_mutex_lock(&fake.lock);
    void *mux = NULL;
    if (!fake.fail_open) {
        call_t *c = fake_add('O');
        snprintf(c->path, sizeof(c->path), "%s", path);
        c->sps_len = sps_len;
        c->sps0 = sps_len ? sps[0] : 0;
        mux = &fake.mux_token;
    }
    pthread_mutex_unlock(&fake.lock);
    return mux;
}

static int fake_write(void *mux, int stream, const uint8_t *data, size_t len, bool key,
                      uint64_t pts_us) {
    pthread_mutex_lock(&fake.lock);
    while (fake.block_write) {
        pthread_cond_wait(&fake.cond, &fake.lock);
    }
    fake.writes++;
    int rc = 0;
    if (fake.fail_write_at && fake.writes == fake.fail_write_at) {
        rc = -1;
    } else {
        call_t *c = fake_add('W');
        c->stream = stream;
        c->key = key;
        c->pts = pts_us;
        c->len = len;
    }
    pthread_mutex_unlock(&fake.lock);
    return rc;
}

static int fake_close(void *mux) {
    pthread_mutex_lock(&fake.lock);
    fake_add('C');
    pthread_mutex_unlock(&fake.lock);
    return 0;
}

static uint64_t fake_free_bytes(const char *path, void *ctx) {
    pthread_mutex_lock(&fake.lock);
    uint64_t v = fake.free_bytes;
    pthread_mutex_unlock(&fake.lock);
    return v;
}

static void fake_log(const char *msg, void *ctx) {
    pthread_mutex_lock(&fake.lock);
    fake.logs++;
    pthread_mutex_unlock(&fake.lock);
}

static const preview_ops_t fake_ops = {
    .open = fake_open,
    .write = fake_write,
    .close = fake_close,
    .free_bytes = fake_free_bytes,
    .log = fake_log,
};

/* ---- helpers ------------------------------------------------------------ */

static const preview_info_t info = {
    .width = 1280, .height = 720, .fps = 30,
    .audio = true, .sample_rate = 48000, .channels = 2, .bits_per_sample = 16,
};

static uint8_t frame[256 * 1024];
static const uint8_t sps[] = {0x67, 0x42, 0x00, 0x1f};

#define MIN_FREE (64u * 1024 * 1024)

static preview_t *make(size_t queue_bytes) {
    fake_reset();
    preview_t *p = preview_create(&fake_ops, NULL, queue_bytes, MIN_FREE);
    if (!p) {
        fprintf(stderr, "FAIL: preview_create returned NULL\n");
        exit(1);
    }
    return p;
}

static void key(preview_t *p, uint64_t pts) {
    preview_video(p, frame, 1000, true, pts, sps, sizeof(sps));
}

static void inter(preview_t *p, uint64_t pts) {
    preview_video(p, frame, 500, false, pts, NULL, 0);
}

static void finish(preview_t *p, const char *test) {
    check(preview_wait_idle(p, 1000), test, "preview_wait_idle");
    preview_destroy(p);
    printf("PASS %s\n", test);
}

static int count(char type) {
    int n = 0;
    for (int i = 0; i < fake.ncalls; i++)
        n += fake.calls[i].type == type;
    return n;
}

static preview_stats_t stats(preview_t *p) {
    preview_stats_t s;
    preview_stats(p, &s);
    return s;
}

static double ms_since(const struct timespec *t0) {
    struct timespec t1;
    clock_gettime(CLOCK_MONOTONIC, &t1);
    return (t1.tv_sec - t0->tv_sec) * 1e3 + (t1.tv_nsec - t0->tv_nsec) / 1e6;
}

/* ---- tests -------------------------------------------------------------- */

static void name_cases(void) {
    char out[64];
    CHECK(preview_name("/a/hdz_0242.mp4", out, sizeof(out)));
    CHECK(strcmp(out, "/a/hdz_0242.preview") == 0);
    CHECK(preview_name("hot_hdz_0184.ts", out, sizeof(out)));
    CHECK(strcmp(out, "hot_hdz_0184.preview") == 0);
    CHECK(!preview_name("/a.b/noext", out, sizeof(out)));
    CHECK(!preview_name("/a/hdz_0242.mp4", out, 5));
    printf("PASS %s\n", __func__);
}

static void waits_for_idr(void) {
    preview_t *p = make(PREVIEW_QUEUE_BYTES);
    preview_start(p, "/a/hdz_0001.mp4", &info);
    inter(p, 1000000);
    preview_audio(p, frame, 300, 1010000);
    key(p, 5000000);
    inter(p, 5033333);
    preview_audio(p, frame, 300, 5010000);
    CHECK(preview_wait_idle(p, 1000));

    CHECK(fake.ncalls == 4);
    CHECK(fake.calls[0].type == 'O');
    CHECK(strcmp(fake.calls[0].path, "/a/hdz_0001.preview") == 0);
    CHECK(fake.calls[0].sps_len == sizeof(sps) && fake.calls[0].sps0 == 0x67);
    CHECK(fake.calls[1].type == 'W' && fake.calls[1].stream == 0 && fake.calls[1].key &&
          fake.calls[1].pts == 0 && fake.calls[1].len == 1000);
    CHECK(fake.calls[2].type == 'W' && fake.calls[2].stream == 0 && !fake.calls[2].key &&
          fake.calls[2].pts == 33333);
    /* first audio is placed at the video time elapsed when it arrived */
    CHECK(fake.calls[3].type == 'W' && fake.calls[3].stream == 1 &&
          fake.calls[3].pts == 33333);
    CHECK(stats(p).opened == 1);
    finish(p, __func__);
}

static void audio_before_base_dropped(void) {
    preview_t *p = make(PREVIEW_QUEUE_BYTES);
    preview_start(p, "a.mp4", &info);
    preview_audio(p, frame, 300, 1990000); /* before the clip's first video: dropped */
    key(p, 2000000);
    preview_audio(p, frame, 300, 2000000); /* audio base: preview time 0 */
    preview_audio(p, frame, 300, 1999000); /* older than the audio base: dropped */
    preview_audio(p, frame, 300, 2021333);
    CHECK(preview_wait_idle(p, 1000));
    CHECK(count('W') == 3);
    CHECK(fake.calls[2].stream == 1 && fake.calls[2].pts == 0);
    CHECK(fake.calls[3].stream == 1 && fake.calls[3].pts == 21333);
    finish(p, __func__);
}

/* Audio and video come from different clocks: audio must not be compared
 * with or subtracted from the video base. */
static void audio_own_clock(void) {
    preview_t *p = make(PREVIEW_QUEUE_BYTES);
    preview_start(p, "a.mp4", &info);
    key(p, 5000000);
    inter(p, 5040000);
    preview_audio(p, frame, 300, 900000000);
    inter(p, 5080000);
    preview_audio(p, frame, 300, 900021333);
    preview_stop(p);
    CHECK(preview_wait_idle(p, 1000));
    CHECK(count('W') == 5);
    CHECK(fake.calls[3].stream == 1 && fake.calls[3].pts == 40000);
    CHECK(fake.calls[5].stream == 1 && fake.calls[5].pts == 61333);
    CHECK(stats(p).failed == 0);

    /* audio clock behind video (smaller values) works too */
    fake_reset();
    preview_start(p, "b.mp4", &info);
    key(p, 900000000);
    inter(p, 900040000);
    preview_audio(p, frame, 300, 1000);
    preview_audio(p, frame, 300, 22333);
    CHECK(preview_wait_idle(p, 1000));
    CHECK(count('W') == 4);
    CHECK(fake.calls[3].stream == 1 && fake.calls[3].pts == 40000);
    CHECK(fake.calls[4].stream == 1 && fake.calls[4].pts == 61333);
    finish(p, __func__);
}

static void stop_then_frames_ignored(void) {
    preview_t *p = make(PREVIEW_QUEUE_BYTES);
    preview_start(p, "a.mp4", &info);
    key(p, 100);
    preview_stop(p);
    inter(p, 200);
    CHECK(preview_wait_idle(p, 1000));
    CHECK(fake.ncalls == 3);
    CHECK(fake.calls[0].type == 'O' && fake.calls[1].type == 'W' && fake.calls[2].type == 'C');
    preview_stats_t s = stats(p);
    CHECK(s.opened == 1 && s.closed == 1 && s.failed == 0);
    finish(p, __func__);
}

static void restart_closes_previous(void) {
    preview_t *p = make(PREVIEW_QUEUE_BYTES);
    preview_start(p, "a.mp4", &info);
    key(p, 1000);
    preview_start(p, "b.mp4", &info);
    inter(p, 2000);
    key(p, 3000);
    CHECK(preview_wait_idle(p, 1000));
    CHECK(fake.ncalls == 5);
    CHECK(fake.calls[0].type == 'O' && strcmp(fake.calls[0].path, "a.preview") == 0);
    CHECK(fake.calls[1].type == 'W');
    CHECK(fake.calls[2].type == 'C');
    CHECK(fake.calls[3].type == 'O' && strcmp(fake.calls[3].path, "b.preview") == 0);
    CHECK(fake.calls[4].type == 'W' && fake.calls[4].key && fake.calls[4].pts == 0);
    finish(p, __func__);
}

static void write_error_fails_clip(void) {
    preview_t *p = make(PREVIEW_QUEUE_BYTES);
    fake.fail_write_at = 2;
    preview_start(p, "a.mp4", &info);
    key(p, 0);
    inter(p, 33333);
    inter(p, 66666);
    CHECK(preview_wait_idle(p, 1000));
    inter(p, 99999);
    CHECK(preview_wait_idle(p, 1000));
    CHECK(count('O') == 1 && count('W') == 1 && count('C') == 1);
    preview_stats_t s = stats(p);
    CHECK(s.failed == 1);
    CHECK(fake.logs == 1);

    preview_start(p, "b.mp4", &info);
    key(p, 200000);
    CHECK(preview_wait_idle(p, 1000));
    CHECK(count('O') == 2);
    CHECK(stats(p).failed == 1);
    finish(p, __func__);
}

static void open_null_fails_clip(void) {
    preview_t *p = make(PREVIEW_QUEUE_BYTES);
    fake.fail_open = true;
    preview_start(p, "a.mp4", &info);
    key(p, 0);
    inter(p, 33333);
    preview_stop(p);
    CHECK(preview_wait_idle(p, 1000));
    CHECK(fake.ncalls == 0);
    CHECK(fake.writes == 0);
    CHECK(stats(p).failed == 1 && stats(p).opened == 0);
    CHECK(fake.logs == 1);
    finish(p, __func__);
}

static void low_space_fails_clip(void) {
    preview_t *p = make(PREVIEW_QUEUE_BYTES);
    fake.free_bytes = MIN_FREE - 1;
    preview_start(p, "a.mp4", &info);
    key(p, 0);
    inter(p, 33333);
    preview_stop(p);
    CHECK(preview_wait_idle(p, 1000));
    CHECK(fake.ncalls == 0);
    CHECK(stats(p).failed == 1);
    CHECK(fake.logs == 1);
    finish(p, __func__);
}

static void low_space_after_mib_fails_clip(void) {
    preview_t *p = make(PREVIEW_QUEUE_BYTES);
    preview_start(p, "a.mp4", &info);
    preview_video(p, frame, 200 * 1024, true, 0, sps, sizeof(sps));
    CHECK(preview_wait_idle(p, 1000));
    pthread_mutex_lock(&fake.lock);
    fake.free_bytes = MIN_FREE - 1;
    pthread_mutex_unlock(&fake.lock);
    /* Free space is re-checked only once 1 MiB has been written. */
    for (int i = 1; i <= 8; i++)
        preview_video(p, frame, 200 * 1024, false, i * 33333, NULL, 0);
    CHECK(preview_wait_idle(p, 1000));
    CHECK(count('O') == 1 && count('C') == 1);
    CHECK(count('W') == 6); /* the check runs after the write that crosses 1 MiB */
    CHECK(stats(p).failed == 1);
    CHECK(fake.logs == 1);
    finish(p, __func__);
}

static void queue_full_never_blocks(void) {
    preview_t *p = make(64 * 1024);
    fake.block_write = true;
    preview_start(p, "a.mp4", &info);
    double worst = 0;
    for (int i = 0; i < 100; i++) {
        struct timespec t0;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        if (i == 0)
            preview_video(p, frame, 4096, true, 0, sps, sizeof(sps));
        else
            preview_video(p, frame, 4096, false, (uint64_t)i * 33333, NULL, 0);
        double ms = ms_since(&t0);
        if (ms > worst)
            worst = ms;
    }
    CHECK(worst < 5.0);

    pthread_mutex_lock(&fake.lock);
    fake.block_write = false;
    pthread_cond_broadcast(&fake.cond);
    pthread_mutex_unlock(&fake.lock);
    CHECK(preview_wait_idle(p, 1000));
    preview_stats_t s = stats(p);
    CHECK(s.failed == 1);
    CHECK(s.dropped > 0);
    CHECK(fake.logs == 1);
    CHECK(count('C') == count('O'));

    int opens = count('O');
    preview_start(p, "b.mp4", &info);
    key(p, 9000000);
    CHECK(preview_wait_idle(p, 1000));
    CHECK(count('O') == opens + 1);
    CHECK(stats(p).failed == 1);
    finish(p, __func__);
}

static void live_should_run_table(void) {
    static const struct {
        bool consumer, recording, paused, enabled, expected;
    } rows[] = {
        {0, 0, 0, 0, 0}, {0, 0, 0, 1, 0}, {0, 0, 1, 0, 0}, {0, 0, 1, 1, 0},
        {0, 1, 0, 0, 0}, {0, 1, 0, 1, 1}, {0, 1, 1, 0, 0}, {0, 1, 1, 1, 0},
        {1, 0, 0, 0, 0}, {1, 0, 0, 1, 1}, {1, 0, 1, 0, 0}, {1, 0, 1, 1, 0},
        {1, 1, 0, 0, 0}, {1, 1, 0, 1, 1}, {1, 1, 1, 0, 0}, {1, 1, 1, 1, 0},
    };
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        char msg[64];
        snprintf(msg, sizeof(msg), "row %zu", i);
        check(preview_live_should_run(rows[i].consumer, rows[i].recording, rows[i].paused,
                                      rows[i].enabled) == rows[i].expected,
              __func__, msg);
    }
    printf("PASS %s\n", __func__);
}

static void adts_header_len_cases(void) {
    const uint8_t h7[] = {0xFF, 0xF1, 0x50, 0x80, 0x01, 0x00, 0x00, 0xAA};
    const uint8_t h9[] = {0xFF, 0xF0, 0x50, 0x80, 0x01, 0x00, 0x00, 0x11, 0x22, 0xAA};
    const uint8_t raw[] = {0x21, 0x10, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00};
    CHECK(preview_adts_header_len(h7, sizeof(h7)) == 7);
    CHECK(preview_adts_header_len(h9, sizeof(h9)) == 9);
    CHECK(preview_adts_header_len(raw, sizeof(raw)) == 0);
    CHECK(preview_adts_header_len(h7, 6) == 0);
    CHECK(preview_adts_header_len(h9, 8) == 0);
    CHECK(preview_adts_header_len(h7, 0) == 0);
    CHECK(preview_adts_header_len(NULL, 10) == 0);
    printf("PASS %s\n", __func__);
}

int main(void) {
    adts_header_len_cases();
    name_cases();
    waits_for_idr();
    audio_before_base_dropped();
    audio_own_clock();
    stop_then_frames_ignored();
    restart_closes_previous();
    write_error_fails_clip();
    open_null_fails_clip();
    low_space_fails_clip();
    low_space_after_mib_fails_clip();
    queue_full_never_blocks();
    live_should_run_table();
    puts("test_preview: all checks passed");
    return 0;
}
