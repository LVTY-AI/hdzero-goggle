#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FANOUT_MAX_CLIENTS 8
#define FANOUT_MAX_QUEUED  (2 * 1024 * 1024) // bytes per client

typedef struct fanout fanout_t;

fanout_t *fanout_create(size_t max_queued);
void fanout_destroy(fanout_t *f);
bool fanout_add(fanout_t *f, int id); // false if full or id exists
void fanout_remove(fanout_t *f, int id);
int fanout_count(const fanout_t *f);
// Different bytes than the previous non-empty init -> every client is marked closed.
void fanout_set_init(fanout_t *f, const uint8_t *init, size_t len);
// Appends a fragment to every client. A new client first gets init + a keyframe.
void fanout_push(fanout_t *f, const uint8_t *frag, size_t len, bool keyframe);
size_t fanout_peek(const fanout_t *f, int id, const uint8_t **data); // contiguous pending bytes
void fanout_consume(fanout_t *f, int id, size_t n);
bool fanout_should_close(const fanout_t *f, int id);
