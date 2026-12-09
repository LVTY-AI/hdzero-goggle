#ifndef PORTAL_RECORDINGS_H
#define PORTAL_RECORDINGS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Constants are re-declared here on purpose: the portal must not include src/record. */
#define REC_NAME_MAX    64 /* buffer size, names are at most 63 chars */
#define REC_HOT_PREFIX  "hot_"
#define REC_STAR_SUFFIX ".star.txt"
#define REC_MAX_STARS   64

typedef struct {
    char named[REC_NAME_MAX];  /* basename from the now-recording file, "" = none */
    char newest[REC_NAME_MAX]; /* newest-mtime valid video while that file exists, "" = none */
} rec_current_t;

typedef enum { REC_OK, REC_NOT_FOUND, REC_BUSY, REC_EXISTS, REC_IO, REC_NO_DIR } rec_status_t;

/* One segment, [A-Za-z0-9._-], no leading '.', 1..63 chars, extension mp4/ts (any case). */
bool rec_name_valid(const char *name);

/* Parses lines "M:SS star" into seconds; invalid lines are skipped. Returns the count (<= max). */
int rec_parse_stars(const char *text, size_t len, int *secs, int max);

/* Determines the clip being recorded. now_path missing -> both fields empty. */
void rec_current(const char *dir, const char *now_path, rec_current_t *cur);
bool rec_is_current(const rec_current_t *cur, const char *name);

/* *json is malloc'd (NUL-terminated, *len excludes the NUL) on REC_OK. */
rec_status_t rec_list_json(const char *dir, const rec_current_t *cur, char **json, size_t *len);

rec_status_t rec_delete(const char *dir, const char *name, const rec_current_t *cur);

/* new_name receives the resulting name (cap >= REC_NAME_MAX). */
rec_status_t rec_set_hot(const char *dir, const char *name, bool hot, const rec_current_t *cur,
                         char *new_name, size_t cap);

/* On REC_OK *fd is an open read-only descriptor of a regular file; otherwise *fd is untouched. */
rec_status_t rec_open_video(const char *dir, const char *name, const rec_current_t *cur, int *fd,
                            uint64_t *size);
rec_status_t rec_open_thumb(const char *dir, const char *name, int *fd, uint64_t *size);

/* hdz_1.mp4 -> hdz_1.preview ; false when it does not fit. */
bool rec_preview_name(const char *name, char *out, size_t cap);
/* NOT_FOUND if the clip or its preview is missing; BUSY while the clip is being recorded. */
rec_status_t rec_open_preview(const char *dir, const char *name, const rec_current_t *cur, int *fd,
                              uint64_t *size);

#ifdef __cplusplus
}
#endif

#endif
