#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "recordings.h"

#define CHECK(c) \
    do { \
        if (!(c)) { \
            fprintf(stderr, "CHECK failed %s:%d: %s\n", __FILE__, __LINE__, #c); \
            exit(1); \
        } \
    } while (0)

static char g_dir[512];

static void fresh(void) {
    const char *tmp = getenv("TMPDIR");
    snprintf(g_dir, sizeof g_dir, "%s/recXXXXXX", tmp && *tmp ? tmp : "/tmp");
    CHECK(mkdtemp(g_dir) != NULL);
}

static void cleanup(void) {
    char cmd[600];
    /* g_dir is a mkdtemp directory we created */
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", g_dir);
    CHECK(system(cmd) == 0);
}

static void path_of(char *out, size_t cap, const char *name) {
    snprintf(out, cap, "%s/%s", g_dir, name);
}

static void touch(const char *name, size_t bytes) {
    char p[700];
    path_of(p, sizeof p, name);
    FILE *f = fopen(p, "wb");
    CHECK(f);
    for (size_t i = 0; i < bytes; i++) fputc('x', f);
    fclose(f);
}

static void put(const char *name, const char *text) {
    char p[700];
    path_of(p, sizeof p, name);
    FILE *f = fopen(p, "wb");
    CHECK(f);
    fputs(text, f);
    fclose(f);
}

static void set_mtime(const char *name, time_t t) {
    char p[700];
    path_of(p, sizeof p, name);
    struct timespec ts[2] = {{t, 0}, {t, 0}};
    CHECK(utimensat(AT_FDCWD, p, ts, AT_SYMLINK_NOFOLLOW) == 0);
}

static bool exists(const char *name) {
    char p[700];
    struct stat st;
    path_of(p, sizeof p, name);
    return lstat(p, &st) == 0;
}

static rec_current_t none(void) {
    rec_current_t c;
    memset(&c, 0, sizeof c);
    return c;
}

static void test_name_valid(void) {
    CHECK(rec_name_valid("hdz_0001.mp4"));
    CHECK(rec_name_valid("hot_hdz_0012-Race-1.TS"));
    CHECK(rec_name_valid("20261129-140211.mp4"));
    char n63[80], n64[80];
    memset(n63, 'a', 59);
    strcpy(n63 + 59, ".mp4");
    CHECK(strlen(n63) == 63);
    CHECK(rec_name_valid(n63));
    memset(n64, 'a', 60);
    strcpy(n64 + 60, ".mp4");
    CHECK(strlen(n64) == 64);
    CHECK(!rec_name_valid(n64));
    CHECK(!rec_name_valid(NULL));
    CHECK(!rec_name_valid(""));
    CHECK(!rec_name_valid(".hdz.mp4"));
    CHECK(!rec_name_valid("a/b.mp4"));
    CHECK(!rec_name_valid("a\\b.mp4"));
    CHECK(!rec_name_valid(".."));
    CHECK(!rec_name_valid("../x.mp4"));
    CHECK(!rec_name_valid("%2e%2e.mp4"));
    CHECK(!rec_name_valid("a b.mp4"));
    CHECK(!rec_name_valid("hdz.jpg"));
    CHECK(!rec_name_valid("hdz.mp4.star.txt"));
    CHECK(!rec_name_valid("hdz"));
    CHECK(!rec_name_valid("hdz.mp4\n"));
    CHECK(!rec_name_valid(".mp4"));
}

static void test_parse_stars(void) {
    int s[8];
    const char *a = "0:05 star\n1:23 star\n";
    CHECK(rec_parse_stars(a, strlen(a), s, 8) == 2);
    CHECK(s[0] == 5 && s[1] == 83);
    const char *b = "bad\n2:00 star";
    CHECK(rec_parse_stars(b, strlen(b), s, 8) == 1);
    CHECK(s[0] == 120);
    const char *c = "1:75 star\n";
    CHECK(rec_parse_stars(c, strlen(c), s, 8) == 0);
    const char *d = "0:01 star\n0:02 star\n0:03 star\n";
    CHECK(rec_parse_stars(d, strlen(d), s, 2) == 2);
    CHECK(s[0] == 1 && s[1] == 2);
    CHECK(rec_parse_stars("", 0, s, 8) == 0);
}

static void test_list_basic(void) {
    fresh();
    touch("hdz_0002.mp4", 10);
    set_mtime("hdz_0002.mp4", 200);
    touch("hot_hdz_0001.ts", 5);
    touch("hdz_0002.jpg", 3);
    put("hdz_0002.mp4.star.txt", "0:10 star\n");
    touch("notes.txt", 1);
    touch(".hidden.mp4", 1);
    rec_current_t cur = none();
    char *json = NULL;
    size_t len = 0;
    CHECK(rec_list_json(g_dir, &cur, &json, &len) == REC_OK);
    CHECK(json && strlen(json) == len);
    char *a = strstr(json, "\"file\":\"hot_hdz_0001.ts\"");
    char *b = strstr(json, "\"file\":\"hdz_0002.mp4\"");
    CHECK(a && b && b < a);
    CHECK(strstr(b, "\"hot\":false"));
    CHECK(strstr(b, "\"stars\":[10]"));
    CHECK(strstr(b, "\"has_thumb\":true"));
    CHECK(strstr(b, "\"mtime\":200"));
    CHECK(strstr(b, "\"size\":10"));
    CHECK(strstr(b, "\"ext\":\"mp4\""));
    CHECK(strstr(b, "\"recording\":false"));
    CHECK(strstr(a, "\"stars\":[]"));
    CHECK(strstr(a, "\"has_thumb\":false"));
    CHECK(!strstr(json, "notes.txt"));
    CHECK(!strstr(json, ".hidden"));
    CHECK(strncmp(json, "{\"storage\":{\"free_bytes\":", 25) == 0);
    CHECK(strstr(json, "\"total_bytes\":"));
    free(json);
    cleanup();
}

static void test_list_order(void) {
    fresh();
    /* Newest (highest recorder number) first; hot_ clips mixed in by number;
     * mtime is ignored for numbered clips (goggle clock is not trustworthy). */
    touch("hdz_0009.mp4", 1);
    set_mtime("hdz_0009.mp4", 100);
    touch("hot_hdz_0010.mp4", 1);
    set_mtime("hot_hdz_0010.mp4", 50);
    touch("hdz_0011-Race.mp4", 1);
    set_mtime("hdz_0011-Race.mp4", 10);
    touch("hot_hdz_0008.ts", 1);
    touch("hdz_0100.mp4", 1);
    set_mtime("hdz_0100.mp4", 1);
    /* Unnumbered: after numbered ones, newest mtime first. */
    touch("clip_a.mp4", 1);
    set_mtime("clip_a.mp4", 300);
    touch("clip_b.mp4", 1);
    set_mtime("clip_b.mp4", 400);
    rec_current_t cur = none();
    char *json = NULL;
    size_t len = 0;
    CHECK(rec_list_json(g_dir, &cur, &json, &len) == REC_OK);
    const char *want[] = {"hdz_0100.mp4", "hdz_0011-Race.mp4", "hot_hdz_0010.mp4", "hdz_0009.mp4",
                          "hot_hdz_0008.ts", "clip_b.mp4", "clip_a.mp4"};
    const char *prev = json;
    for (size_t i = 0; i < sizeof want / sizeof *want; i++) {
        char key[128];
        snprintf(key, sizeof key, "\"file\":\"%s\"", want[i]);
        const char *at = strstr(json, key);
        if (!at || at < prev) fprintf(stderr, "order: %s misplaced\n", want[i]);
        CHECK(at && at >= prev);
        prev = at;
    }
    free(json);
    cleanup();
}

static void test_list_symlink_skipped(void) {
    fresh();
    char p[700];
    path_of(p, sizeof p, "evil.mp4");
    CHECK(symlink("/etc/passwd", p) == 0);
    rec_current_t cur = none();
    char *json = NULL;
    size_t len = 0;
    CHECK(rec_list_json(g_dir, &cur, &json, &len) == REC_OK);
    CHECK(!strstr(json, "evil.mp4"));
    free(json);
    int fd = -1;
    uint64_t sz = 0;
    CHECK(rec_open_video(g_dir, "evil.mp4", &cur, &fd, &sz) == REC_NOT_FOUND);
    CHECK(fd == -1);
    cleanup();
}

static void test_list_no_dir(void) {
    rec_current_t cur = none();
    char *json = NULL;
    size_t len = 0;
    CHECK(rec_list_json("/hdz-nonexistent-xyz/DCIM/100HDZRO", &cur, &json, &len) == REC_NO_DIR);
}

/* Missing rec dir under a mounted (non-root-device) ancestor = card without folder yet. */
static void test_list_missing_subdir_on_mount(void) {
    fresh();
    struct stat a, r;
    CHECK(stat(g_dir, &a) == 0 && stat("/", &r) == 0);
    if (a.st_dev == r.st_dev) {
        printf("SKIP test_list_missing_subdir_on_mount (tmp dir is on the root filesystem)\n");
        cleanup();
        return;
    }
    char p[700];
    snprintf(p, sizeof p, "%s/DCIM/100HDZRO", g_dir);
    rec_current_t cur = none();
    char *json = NULL;
    size_t len = 0;
    CHECK(rec_list_json(p, &cur, &json, &len) == REC_OK);
    CHECK(strstr(json, "\"recordings\":[]") != NULL);
    CHECK(strstr(json, "\"storage\":{\"free_bytes\":") != NULL);
    free(json);
    cleanup();
    printf("PASS test_list_missing_subdir_on_mount\n");
}

static void test_current_named(void) {
    fresh();
    put("now", "/mnt/extsd/DCIM/100HDZRO/hdz_0003.mp4\n");
    char np[700];
    path_of(np, sizeof np, "now");
    rec_current_t cur;
    rec_current(g_dir, np, &cur);
    CHECK(strcmp(cur.named, "hdz_0003.mp4") == 0);
    cleanup();
}

static void test_current_after_rollover(void) {
    fresh();
    touch("hdz_0002.mp4", 1);
    set_mtime("hdz_0002.mp4", 50);
    touch("hdz_0003.mp4", 1);
    set_mtime("hdz_0003.mp4", 100);
    touch("hdz_0004.mp4", 1);
    set_mtime("hdz_0004.mp4", 700);
    put("now", "/x/hdz_0003.mp4");
    char np[700];
    path_of(np, sizeof np, "now");
    rec_current_t cur;
    rec_current(g_dir, np, &cur);
    CHECK(strcmp(cur.named, "hdz_0003.mp4") == 0);
    CHECK(strcmp(cur.newest, "hdz_0004.mp4") == 0);
    CHECK(rec_is_current(&cur, "hdz_0003.mp4"));
    CHECK(rec_is_current(&cur, "hdz_0004.mp4"));
    CHECK(!rec_is_current(&cur, "hdz_0002.mp4"));
    char *json = NULL;
    size_t len = 0;
    CHECK(rec_list_json(g_dir, &cur, &json, &len) == REC_OK);
    char *e = strstr(json, "\"file\":\"hdz_0004.mp4\"");
    CHECK(e && strstr(e, "\"recording\":true"));
    free(json);
    /* no now file */
    char mp[700];
    path_of(mp, sizeof mp, "missing");
    rec_current(g_dir, mp, &cur);
    CHECK(cur.named[0] == 0 && cur.newest[0] == 0);
    CHECK(!rec_is_current(&cur, "hdz_0003.mp4"));
    CHECK(!rec_is_current(&cur, "hdz_0004.mp4"));
    CHECK(!rec_is_current(&cur, ""));
    cleanup();
}

static void test_delete(void) {
    fresh();
    touch("hdz_0001.mp4", 1);
    touch("hdz_0001.jpg", 1);
    put("hdz_0001.mp4.star.txt", "0:01 star\n");
    touch("hdz_00010.mp4", 1);
    rec_current_t cur = none();
    CHECK(rec_delete(g_dir, "hdz_0001.mp4", &cur) == REC_OK);
    CHECK(!exists("hdz_0001.mp4"));
    CHECK(!exists("hdz_0001.jpg"));
    CHECK(!exists("hdz_0001.mp4.star.txt"));
    CHECK(exists("hdz_00010.mp4"));
    CHECK(rec_delete(g_dir, "hdz_0001.mp4", &cur) == REC_NOT_FOUND);
    CHECK(rec_delete(g_dir, "../x.mp4", &cur) == REC_NOT_FOUND);
    touch("hdz_0005.mp4", 1);
    touch("hdz_0005.jpg", 1);
    strcpy(cur.named, "hdz_0005.mp4");
    CHECK(rec_delete(g_dir, "hdz_0005.mp4", &cur) == REC_BUSY);
    CHECK(exists("hdz_0005.mp4") && exists("hdz_0005.jpg"));
    cleanup();
}

static void test_hot_roundtrip(void) {
    fresh();
    touch("hdz_0002.mp4", 1);
    touch("hdz_0002.jpg", 1);
    put("hdz_0002.mp4.star.txt", "0:01 star\n");
    rec_current_t cur = none();
    char nn[REC_NAME_MAX];
    CHECK(rec_set_hot(g_dir, "hdz_0002.mp4", true, &cur, nn, sizeof nn) == REC_OK);
    CHECK(strcmp(nn, "hot_hdz_0002.mp4") == 0);
    CHECK(exists("hot_hdz_0002.mp4") && exists("hot_hdz_0002.jpg") &&
          exists("hot_hdz_0002.mp4.star.txt"));
    CHECK(!exists("hdz_0002.mp4") && !exists("hdz_0002.jpg") && !exists("hdz_0002.mp4.star.txt"));
    CHECK(rec_set_hot(g_dir, "hot_hdz_0002.mp4", true, &cur, nn, sizeof nn) == REC_OK);
    CHECK(strcmp(nn, "hot_hdz_0002.mp4") == 0);
    CHECK(rec_set_hot(g_dir, "hot_hdz_0002.mp4", false, &cur, nn, sizeof nn) == REC_OK);
    CHECK(strcmp(nn, "hdz_0002.mp4") == 0);
    CHECK(exists("hdz_0002.mp4") && exists("hdz_0002.jpg") && exists("hdz_0002.mp4.star.txt"));
    CHECK(!exists("hot_hdz_0002.mp4"));
    CHECK(rec_set_hot(g_dir, "hdz_0002.mp4", false, &cur, nn, sizeof nn) == REC_OK);
    CHECK(strcmp(nn, "hdz_0002.mp4") == 0);
    CHECK(rec_set_hot(g_dir, "hdz_9999.mp4", true, &cur, nn, sizeof nn) == REC_NOT_FOUND);
    cleanup();
}

static void test_unhot_target_exists(void) {
    fresh();
    touch("hot_hdz_0003.mp4", 1);
    touch("hot_hdz_0003.jpg", 1);
    touch("hdz_0003.jpg", 1);
    rec_current_t cur = none();
    char nn[REC_NAME_MAX];
    CHECK(rec_set_hot(g_dir, "hot_hdz_0003.mp4", false, &cur, nn, sizeof nn) == REC_EXISTS);
    CHECK(exists("hot_hdz_0003.mp4") && exists("hot_hdz_0003.jpg") && exists("hdz_0003.jpg"));
    CHECK(!exists("hdz_0003.mp4"));
    cleanup();
}

static void test_hot_busy(void) {
    fresh();
    touch("hdz_0006.mp4", 1);
    rec_current_t cur = none();
    strcpy(cur.newest, "hdz_0006.mp4");
    char nn[REC_NAME_MAX];
    CHECK(rec_set_hot(g_dir, "hdz_0006.mp4", true, &cur, nn, sizeof nn) == REC_BUSY);
    CHECK(exists("hdz_0006.mp4") && !exists("hot_hdz_0006.mp4"));
    cleanup();
}

static void test_open_video(void) {
    fresh();
    touch("hdz_0007.mp4", 123);
    touch("hdz_0008.mp4", 9);
    touch("hdz_0008.jpg", 4);
    rec_current_t cur = none();
    int fd = -1;
    uint64_t sz = 0;
    CHECK(rec_open_video(g_dir, "hdz_0007.mp4", &cur, &fd, &sz) == REC_OK);
    CHECK(fd >= 0 && sz == 123);
    close(fd);
    CHECK(rec_open_video(g_dir, "nope.mp4", &cur, &fd, &sz) == REC_NOT_FOUND);
    strcpy(cur.named, "hdz_0007.mp4");
    fd = -1;
    CHECK(rec_open_video(g_dir, "hdz_0007.mp4", &cur, &fd, &sz) == REC_BUSY);
    CHECK(fd == -1);
    /* thumb: missing for current clip with no jpg */
    CHECK(rec_open_thumb(g_dir, "hdz_0007.mp4", &fd, &sz) == REC_NOT_FOUND);
    touch("hdz_0007.jpg", 77);
    CHECK(rec_open_thumb(g_dir, "hdz_0007.mp4", &fd, &sz) == REC_OK);
    CHECK(fd >= 0 && sz == 77);
    close(fd);
    CHECK(rec_open_thumb(g_dir, "hdz_0008.mp4", &fd, &sz) == REC_OK);
    CHECK(sz == 4);
    close(fd);
    /* thumb without video -> not found */
    touch("orphan.jpg", 1);
    CHECK(rec_open_thumb(g_dir, "orphan.mp4", &fd, &sz) == REC_NOT_FOUND);
    CHECK(rec_open_thumb(g_dir, "orphan.jpg", &fd, &sz) == REC_NOT_FOUND);
    cleanup();
}

static void test_preview_flag(void) {
    fresh();
    touch("a.mp4", 1);
    touch("a.preview", 1);
    touch("b.mp4", 1);
    rec_current_t cur = none();
    char *j = NULL;
    size_t len = 0;
    CHECK(rec_list_json(g_dir, &cur, &j, &len) == REC_OK);
    const char *pa = strstr(j, "\"file\":\"a.mp4\"");
    const char *pb = strstr(j, "\"file\":\"b.mp4\"");
    CHECK(pa && pb);
    const char *fa = strstr(pa, "\"preview\":");
    const char *fb = strstr(pb, "\"preview\":");
    CHECK(fa && fb);
    CHECK(strncmp(fa, "\"preview\":true", 14) == 0);
    CHECK(strncmp(fb, "\"preview\":false", 15) == 0);
    free(j);
    cleanup();
}

static void test_list_skips_preview(void) {
    fresh();
    touch("x.preview", 1);
    rec_current_t cur = none();
    char *j = NULL;
    size_t len = 0;
    CHECK(rec_list_json(g_dir, &cur, &j, &len) == REC_OK);
    CHECK(!strstr(j, "x.preview"));
    free(j);
    cleanup();
}

static void test_delete_removes_preview(void) {
    fresh();
    touch("hdz_0001.mp4", 1);
    touch("hdz_0001.preview", 1);
    rec_current_t cur = none();
    CHECK(rec_delete(g_dir, "hdz_0001.mp4", &cur) == REC_OK);
    CHECK(!exists("hdz_0001.preview"));
    cleanup();
}

static void test_hot_renames_preview(void) {
    fresh();
    touch("hdz_0002.mp4", 1);
    touch("hdz_0002.preview", 1);
    rec_current_t cur = none();
    char nn[REC_NAME_MAX];
    CHECK(rec_set_hot(g_dir, "hdz_0002.mp4", true, &cur, nn, sizeof nn) == REC_OK);
    CHECK(exists("hot_hdz_0002.preview") && !exists("hdz_0002.preview"));
    CHECK(rec_set_hot(g_dir, nn, false, &cur, nn, sizeof nn) == REC_OK);
    CHECK(exists("hdz_0002.preview") && !exists("hot_hdz_0002.preview"));
    cleanup();
}

static void test_hot_without_preview_ok(void) {
    fresh();
    touch("hdz_0003.mp4", 1);
    rec_current_t cur = none();
    char nn[REC_NAME_MAX];
    CHECK(rec_set_hot(g_dir, "hdz_0003.mp4", true, &cur, nn, sizeof nn) == REC_OK);
    CHECK(exists("hot_hdz_0003.mp4") && !exists("hot_hdz_0003.preview"));
    cleanup();
}

static void test_open_preview(void) {
    fresh();
    touch("hdz_0004.mp4", 1);
    touch("hdz_0004.preview", 7);
    touch("hdz_0005.mp4", 1);
    touch("orphan.preview", 1);
    rec_current_t cur = none();
    int fd = -1;
    uint64_t sz = 0;
    CHECK(rec_open_preview(g_dir, "hdz_0004.mp4", &cur, &fd, &sz) == REC_OK);
    CHECK(fd >= 0 && sz == 7);
    close(fd);
    CHECK(rec_open_preview(g_dir, "hdz_0005.mp4", &cur, &fd, &sz) == REC_NOT_FOUND);
    CHECK(rec_open_preview(g_dir, "orphan.mp4", &cur, &fd, &sz) == REC_NOT_FOUND);
    strcpy(cur.named, "hdz_0004.mp4");
    CHECK(rec_open_preview(g_dir, "hdz_0004.mp4", &cur, &fd, &sz) == REC_BUSY);
    char out[REC_NAME_MAX];
    CHECK(rec_preview_name("hdz_1.mp4", out, sizeof out) && strcmp(out, "hdz_1.preview") == 0);
    cleanup();
}

int main(void) {
    test_name_valid();
    test_parse_stars();
    test_list_basic();
    test_list_order();
    test_list_symlink_skipped();
    test_list_no_dir();
    test_list_missing_subdir_on_mount();
    test_current_named();
    test_current_after_rollover();
    test_delete();
    test_hot_roundtrip();
    test_unhot_target_exists();
    test_hot_busy();
    test_open_video();
    test_preview_flag();
    test_list_skips_preview();
    test_delete_removes_preview();
    test_hot_renames_preview();
    test_hot_without_preview_ok();
    test_open_preview();
    printf("PASS test_recordings\n");
    return 0;
}
