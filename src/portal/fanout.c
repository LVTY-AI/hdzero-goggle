#include "fanout.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
    bool used;
    int id;
    uint8_t *buf;
    size_t cap;
    size_t off; // read offset
    size_t len; // bytes written (pending = len - off)
    bool waiting_key;
    bool closed;
} client_t;

struct fanout {
    size_t max_queued;
    uint8_t *init;
    size_t init_len;
    client_t clients[FANOUT_MAX_CLIENTS];
};

fanout_t *fanout_create(size_t max_queued) {
    fanout_t *f = calloc(1, sizeof(*f));
    if (f)
        f->max_queued = max_queued;
    return f;
}

static void client_release(client_t *c) {
    free(c->buf);
    c->buf = NULL;
    c->cap = c->off = c->len = 0;
}

void fanout_destroy(fanout_t *f) {
    if (!f)
        return;
    for (int i = 0; i < FANOUT_MAX_CLIENTS; i++)
        client_release(&f->clients[i]);
    free(f->init);
    free(f);
}

static client_t *find(const fanout_t *f, int id) {
    for (int i = 0; i < FANOUT_MAX_CLIENTS; i++)
        if (f->clients[i].used && f->clients[i].id == id)
            return (client_t *)&f->clients[i];
    return NULL;
}

bool fanout_add(fanout_t *f, int id) {
    if (find(f, id))
        return false;
    for (int i = 0; i < FANOUT_MAX_CLIENTS; i++) {
        if (!f->clients[i].used) {
            memset(&f->clients[i], 0, sizeof(client_t));
            f->clients[i].used = true;
            f->clients[i].id = id;
            f->clients[i].waiting_key = true;
            return true;
        }
    }
    return false;
}

void fanout_remove(fanout_t *f, int id) {
    client_t *c = find(f, id);
    if (!c)
        return;
    client_release(c);
    memset(c, 0, sizeof(*c));
}

int fanout_count(const fanout_t *f) {
    int n = 0;
    for (int i = 0; i < FANOUT_MAX_CLIENTS; i++)
        n += f->clients[i].used;
    return n;
}

static void client_close(client_t *c) {
    c->closed = true;
    client_release(c);
}

void fanout_set_init(fanout_t *f, const uint8_t *init, size_t len) {
    bool had = f->init_len > 0;
    bool same = had && len == f->init_len && memcmp(init, f->init, len) == 0;
    if (same)
        return;
    uint8_t *copy = NULL;
    if (len) {
        copy = malloc(len);
        if (!copy)
            return;
        memcpy(copy, init, len);
    }
    free(f->init);
    f->init = copy;
    f->init_len = len;
    if (had)
        for (int i = 0; i < FANOUT_MAX_CLIENTS; i++)
            if (f->clients[i].used)
                client_close(&f->clients[i]);
}

// Appends n bytes; compacts consumed data first. Returns false on overflow/OOM.
static bool client_append(client_t *c, const uint8_t *data, size_t n, size_t max_queued) {
    size_t pending = c->len - c->off;
    if (n > max_queued || pending > max_queued - n)
        return false;
    if (c->len + n > c->cap) {
        if (c->off) {
            memmove(c->buf, c->buf + c->off, pending);
            c->off = 0;
            c->len = pending;
        }
        if (c->len + n > c->cap) {
            size_t ncap = c->cap ? c->cap : 4096;
            while (ncap < c->len + n)
                ncap *= 2;
            uint8_t *nb = realloc(c->buf, ncap);
            if (!nb)
                return false;
            c->buf = nb;
            c->cap = ncap;
        }
    }
    memcpy(c->buf + c->len, data, n);
    c->len += n;
    return true;
}

void fanout_push(fanout_t *f, const uint8_t *frag, size_t len, bool keyframe) {
    for (int i = 0; i < FANOUT_MAX_CLIENTS; i++) {
        client_t *c = &f->clients[i];
        if (!c->used || c->closed)
            continue;
        if (c->waiting_key) {
            if (!keyframe)
                continue;
            // init + keyframe must both fit, else the client could never start.
            if (f->init_len + len > f->max_queued ||
                !client_append(c, f->init, f->init_len, f->max_queued) ||
                !client_append(c, frag, len, f->max_queued)) {
                client_close(c);
                continue;
            }
            c->waiting_key = false;
        } else if (!client_append(c, frag, len, f->max_queued)) {
            client_close(c);
        }
    }
}

size_t fanout_peek(const fanout_t *f, int id, const uint8_t **data) {
    client_t *c = find(f, id);
    if (!c || c->closed || c->len == c->off) {
        *data = NULL;
        return 0;
    }
    *data = c->buf + c->off;
    return c->len - c->off;
}

void fanout_consume(fanout_t *f, int id, size_t n) {
    client_t *c = find(f, id);
    if (!c || c->closed)
        return;
    c->off += n;
    if (c->off >= c->len)
        c->off = c->len = 0;
}

bool fanout_should_close(const fanout_t *f, int id) {
    client_t *c = find(f, id);
    return c && c->closed;
}
