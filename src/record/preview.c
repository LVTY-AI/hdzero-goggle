#include "preview.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define PREVIEW_PATH_MAX 256
#define SPACE_CHECK_BYTES (1024u * 1024) /* re-check free space after each MiB */

enum { ITEM_OPEN, ITEM_FRAME, ITEM_CLOSE };

/* Producer-side state of the current clip. */
enum { CLIP_IDLE, CLIP_WAIT_IDR, CLIP_RUNNING, CLIP_FAILED };

typedef struct item {
    struct item *next;
    int type;
    unsigned gen;      /* clip generation; items of a failed clip are purged */
    size_t cost;       /* bytes accounted against queue_bytes */
    int stream;        /* FRAME */
    bool key;          /* FRAME */
    uint64_t pts;      /* FRAME, relative to the clip's first key frame */
    const char *reason; /* CLOSE: failure to count and log, NULL = normal stop */
    preview_info_t info; /* OPEN */
    char *path;        /* OPEN, CLOSE */
    uint8_t *data;     /* FRAME payload or OPEN sps */
    size_t len;
    uint8_t buf[];
} item_t;

struct preview {
    preview_ops_t ops;
    void *ctx;
    size_t queue_bytes;
    uint64_t min_free;

    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t wake; /* writer: queue not empty or quit */
    pthread_cond_t idle; /* waiters: queue empty and writer not busy */

    /* Everything below is protected by lock. */
    item_t *head, *tail;
    size_t queued;
    bool busy;
    bool quit;

    int clip;            /* CLIP_* */
    unsigned clip_gen;
    unsigned next_gen;
    uint64_t base_pts;   /* video pts of the clip's first (IDR) frame */
    uint64_t video_last; /* latest queued video pts, relative to base_pts */
    bool audio_based;    /* audio_first set for this clip */
    uint64_t audio_first; /* pts of the clip's first audio frame ... */
    uint64_t audio_at;    /* ... and the preview time it was placed at */
    char clip_path[PREVIEW_PATH_MAX]; /* preview path of the current clip */
    preview_info_t clip_info;
    item_t *close_item; /* the current clip's CLOSE, preallocated by start */

    preview_stats_t stats;
};

bool preview_name(const char *clip_path, char *out, size_t cap) {
    static const char ext[] = ".preview";
    const char *slash = strrchr(clip_path, '/');
    const char *dot = strrchr(clip_path, '.');
    if (!dot || (slash && dot < slash))
        return false;
    size_t base = (size_t)(dot - clip_path);
    if (base + sizeof(ext) > cap)
        return false;
    memcpy(out, clip_path, base);
    memcpy(out + base, ext, sizeof(ext));
    return true;
}

size_t preview_adts_header_len(const uint8_t *data, size_t len) {
    if (data == NULL || len < 7 || data[0] != 0xFF || (data[1] & 0xF0) != 0xF0)
        return 0;
    size_t hdr = (data[1] & 0x01) ? 7 : 9; /* protection_absent */
    return len >= hdr ? hdr : 0;
}

bool preview_live_should_run(bool consumer, bool recording, bool paused, bool enabled) {
    return enabled && !paused && (consumer || recording);
}

static item_t *item_new(int type, size_t extra) {
    item_t *it = calloc(1, sizeof(*it) + extra);
    if (it)
        it->type = type;
    return it;
}

/* ---- queue (lock held) --------------------------------------------------- */

static void push(preview_t *p, item_t *it) {
    it->next = NULL;
    if (p->tail)
        p->tail->next = it;
    else
        p->head = it;
    p->tail = it;
    p->queued += it->cost;
    pthread_cond_signal(&p->wake);
}

static void purge(preview_t *p, unsigned gen) {
    item_t **link = &p->head;
    p->tail = NULL;
    while (*link) {
        item_t *it = *link;
        if (it->gen == gen) {
            *link = it->next;
            p->queued -= it->cost;
            if (it->type == ITEM_FRAME)
                p->stats.dropped++;
            free(it);
        } else {
            p->tail = it;
            link = &it->next;
        }
    }
}

/* Ends the current clip: queue its CLOSE if the writer will have opened it. */
static void end_clip(preview_t *p) {
    if (p->close_item) {
        if (p->clip == CLIP_RUNNING)
            push(p, p->close_item);
        else
            free(p->close_item);
        p->close_item = NULL;
    }
    p->clip = CLIP_IDLE;
}

/* Fails the current clip from the producer side; the writer counts and logs. */
static void fail_clip(preview_t *p, const char *reason) {
    purge(p, p->clip_gen);
    item_t *close = p->close_item;
    p->close_item = NULL;
    close->reason = reason;
    push(p, close);
    p->clip = CLIP_FAILED;
}

/* ---- producer side -------------------------------------------------------- */

void preview_start(preview_t *p, const char *clip_path, const preview_info_t *info) {
    item_t *close = item_new(ITEM_CLOSE, PREVIEW_PATH_MAX);

    pthread_mutex_lock(&p->lock);
    end_clip(p);
    p->clip_gen = ++p->next_gen;
    if (!close) {
        p->stats.failed++;
        pthread_mutex_unlock(&p->lock);
        return;
    }
    close->gen = p->clip_gen;
    close->path = (char *)close->buf;
    p->close_item = close;
    p->clip_info = *info;
    p->clip = CLIP_WAIT_IDR;
    if (preview_name(clip_path, p->clip_path, sizeof(p->clip_path))) {
        snprintf(close->path, PREVIEW_PATH_MAX, "%s", p->clip_path);
    } else {
        snprintf(close->path, PREVIEW_PATH_MAX, "%s", clip_path);
        fail_clip(p, "no preview name for clip");
    }
    pthread_mutex_unlock(&p->lock);
}

void preview_stop(preview_t *p) {
    pthread_mutex_lock(&p->lock);
    end_clip(p);
    pthread_mutex_unlock(&p->lock);
}

static item_t *frame_new(int stream, const uint8_t *data, size_t len, bool key) {
    item_t *it = item_new(ITEM_FRAME, len);
    if (!it)
        return NULL;
    it->stream = stream;
    it->key = key;
    it->data = it->buf;
    it->len = len;
    it->cost = len;
    memcpy(it->data, data, len);
    return it;
}

static bool fits(const preview_t *p, size_t cost) {
    return p->queued + cost <= p->queue_bytes;
}

void preview_video(preview_t *p, const uint8_t *data, size_t len, bool key, uint64_t pts_us,
                   const uint8_t *sps, size_t sps_len) {
    /* Allocate and copy outside the lock; the lock only covers bookkeeping. */
    item_t *frame = frame_new(0, data, len, key);
    item_t *open = NULL;
    if (key) {
        open = item_new(ITEM_OPEN, PREVIEW_PATH_MAX + sps_len);
        if (open) {
            open->path = (char *)open->buf;
            open->data = open->buf + PREVIEW_PATH_MAX;
            open->len = sps ? sps_len : 0;
            open->cost = open->len;
            if (open->len)
                memcpy(open->data, sps, sps_len);
        }
    }

    pthread_mutex_lock(&p->lock);
    bool queued = false, open_used = false;
    if (p->clip == CLIP_WAIT_IDR && key) {
        if (!frame || !open || !fits(p, open->cost + frame->cost)) {
            fail_clip(p, frame && open ? "queue full" : "out of memory");
        } else {
            p->base_pts = pts_us;
            p->video_last = 0;
            p->audio_based = false;
            open->gen = p->clip_gen;
            open->info = p->clip_info;
            memcpy(open->path, p->clip_path, PREVIEW_PATH_MAX);
            frame->gen = p->clip_gen;
            frame->pts = 0;
            push(p, open);
            push(p, frame);
            p->clip = CLIP_RUNNING;
            queued = open_used = true;
        }
    } else if (p->clip == CLIP_RUNNING && pts_us >= p->base_pts) {
        if (!frame || !fits(p, frame->cost)) {
            fail_clip(p, frame ? "queue full" : "out of memory");
        } else {
            frame->gen = p->clip_gen;
            frame->pts = pts_us - p->base_pts;
            if (frame->pts > p->video_last)
                p->video_last = frame->pts;
            push(p, frame);
            queued = true;
        }
    }
    if (!queued)
        p->stats.dropped++;
    pthread_mutex_unlock(&p->lock);

    if (!queued)
        free(frame);
    if (!open_used)
        free(open);
}

void preview_audio(preview_t *p, const uint8_t *data, size_t len, uint64_t pts_us) {
    item_t *frame = frame_new(1, data, len, false);

    pthread_mutex_lock(&p->lock);
    bool queued = false;
    /* Audio has its own clock: like the main writer, base it on its own first
     * frame, placed at the video time elapsed when it arrives. Audio before
     * the clip's first video frame, or older than that base, is dropped. */
    if (p->clip == CLIP_RUNNING && !p->audio_based) {
        p->audio_first = pts_us;
        p->audio_at = p->video_last;
        p->audio_based = true;
    }
    if (p->clip == CLIP_RUNNING && p->audio_based && pts_us >= p->audio_first) {
        if (!frame || !fits(p, frame->cost)) {
            fail_clip(p, frame ? "queue full" : "out of memory");
        } else {
            frame->gen = p->clip_gen;
            frame->pts = pts_us - p->audio_first + p->audio_at;
            push(p, frame);
            queued = true;
        }
    }
    if (!queued)
        p->stats.dropped++;
    pthread_mutex_unlock(&p->lock);

    if (!queued)
        free(frame);
}

/* ---- writer thread -------------------------------------------------------- */

typedef struct {
    void *mux;
    unsigned gen;
    char path[PREVIEW_PATH_MAX];
    uint64_t written;
    uint64_t next_check;
} writer_t;

static void log_line(preview_t *p, const char *path, const char *what) {
    if (!p->ops.log)
        return;
    char msg[PREVIEW_PATH_MAX + 64];
    snprintf(msg, sizeof(msg), "%s: %s", path, what);
    p->ops.log(msg, p->ctx);
}

static void close_mux(preview_t *p, writer_t *w, bool *close_failed) {
    int rc = p->ops.close(w->mux);
    w->mux = NULL;
    pthread_mutex_lock(&p->lock);
    p->stats.closed++;
    pthread_mutex_unlock(&p->lock);
    if (close_failed)
        *close_failed = rc < 0;
}

/* A failure detected by the writer: close, count, log, skip the clip's items. */
static void writer_fail(preview_t *p, writer_t *w, unsigned gen, const char *path,
                        const char *reason) {
    if (w->mux && w->gen == gen)
        close_mux(p, w, NULL);
    pthread_mutex_lock(&p->lock);
    p->stats.failed++;
    purge(p, gen);
    if (p->clip_gen == gen && p->clip != CLIP_IDLE)
        p->clip = CLIP_FAILED;
    pthread_mutex_unlock(&p->lock);
    log_line(p, path, reason);
}

static bool low_space(preview_t *p, const char *path) {
    return p->ops.free_bytes(path, p->ctx) < p->min_free;
}

static void process(preview_t *p, writer_t *w, item_t *it) {
    switch (it->type) {
    case ITEM_OPEN:
        if (low_space(p, it->path)) {
            writer_fail(p, w, it->gen, it->path, "low free space");
            break;
        }
        w->mux = p->ops.open(it->path, &it->info, it->len ? it->data : NULL, it->len, p->ctx);
        if (!w->mux) {
            writer_fail(p, w, it->gen, it->path, "open failed");
            break;
        }
        w->gen = it->gen;
        snprintf(w->path, sizeof(w->path), "%s", it->path);
        w->written = 0;
        w->next_check = SPACE_CHECK_BYTES;
        pthread_mutex_lock(&p->lock);
        p->stats.opened++;
        pthread_mutex_unlock(&p->lock);
        break;

    case ITEM_FRAME:
        if (!w->mux || w->gen != it->gen)
            break;
        if (p->ops.write(w->mux, it->stream, it->data, it->len, it->key, it->pts) < 0) {
            writer_fail(p, w, it->gen, w->path, "write failed");
            break;
        }
        w->written += it->len;
        if (w->written >= w->next_check) {
            w->next_check = w->written + SPACE_CHECK_BYTES;
            if (low_space(p, w->path))
                writer_fail(p, w, it->gen, w->path, "low free space");
        }
        break;

    case ITEM_CLOSE: {
        bool close_failed = false;
        if (w->mux && w->gen == it->gen)
            close_mux(p, w, &close_failed);
        const char *reason = it->reason ? it->reason : close_failed ? "close failed" : NULL;
        if (reason) {
            pthread_mutex_lock(&p->lock);
            p->stats.failed++;
            pthread_mutex_unlock(&p->lock);
            log_line(p, it->path, reason);
        }
        break;
    }
    }
}

static void *writer_main(void *arg) {
    preview_t *p = arg;
    writer_t w = {0};

    pthread_mutex_lock(&p->lock);
    for (;;) {
        while (!p->head && !p->quit)
            pthread_cond_wait(&p->wake, &p->lock);
        if (!p->head)
            break; /* quit with the queue drained */
        item_t *it = p->head;
        p->head = it->next;
        if (!p->head)
            p->tail = NULL;
        p->queued -= it->cost;
        p->busy = true;
        pthread_mutex_unlock(&p->lock);

        process(p, &w, it);
        free(it);

        pthread_mutex_lock(&p->lock);
        p->busy = false;
        if (!p->head)
            pthread_cond_broadcast(&p->idle);
    }
    pthread_mutex_unlock(&p->lock);

    if (w.mux)
        close_mux(p, &w, NULL);
    return NULL;
}

/* ---- lifecycle ------------------------------------------------------------ */

preview_t *preview_create(const preview_ops_t *ops, void *ctx, size_t queue_bytes,
                          uint64_t min_free_bytes) {
    preview_t *p = calloc(1, sizeof(*p));
    if (!p)
        return NULL;
    p->ops = *ops;
    p->ctx = ctx;
    p->queue_bytes = queue_bytes;
    p->min_free = min_free_bytes;

    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    pthread_mutex_init(&p->lock, NULL);
    pthread_cond_init(&p->wake, NULL);
    pthread_cond_init(&p->idle, &attr);
    pthread_condattr_destroy(&attr);

    if (pthread_create(&p->thread, NULL, writer_main, p) != 0) {
        pthread_cond_destroy(&p->idle);
        pthread_cond_destroy(&p->wake);
        pthread_mutex_destroy(&p->lock);
        free(p);
        return NULL;
    }
    return p;
}

void preview_destroy(preview_t *p) {
    if (!p)
        return;
    pthread_mutex_lock(&p->lock);
    end_clip(p);
    p->quit = true;
    pthread_cond_signal(&p->wake);
    pthread_mutex_unlock(&p->lock);
    pthread_join(p->thread, NULL);

    pthread_cond_destroy(&p->idle);
    pthread_cond_destroy(&p->wake);
    pthread_mutex_destroy(&p->lock);
    free(p);
}

bool preview_wait_idle(preview_t *p, int timeout_ms) {
    struct timespec deadline;
    clock_gettime(CLOCK_MONOTONIC, &deadline);
    deadline.tv_sec += timeout_ms / 1000;
    deadline.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000L;
    }

    pthread_mutex_lock(&p->lock);
    int rc = 0;
    while ((p->head || p->busy) && rc == 0)
        rc = pthread_cond_timedwait(&p->idle, &p->lock, &deadline);
    bool idle = !p->head && !p->busy;
    pthread_mutex_unlock(&p->lock);
    return idle;
}

void preview_stats(preview_t *p, preview_stats_t *out) {
    pthread_mutex_lock(&p->lock);
    *out = p->stats;
    pthread_mutex_unlock(&p->lock);
}
