#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "rolling.h"

static void check(int condition, const char *test, const char *message) {
    if (!condition) {
        fprintf(stderr, "FAIL: %s: %s\n", test, message);
        exit(1);
    }
}

#define CHECK(cond) check((cond), __func__, #cond)

static char dir[256];

static void make_dir(void) {
    snprintf(dir, sizeof(dir), "/tmp/test_rolling_XXXXXX");
    CHECK(mkdtemp(dir) != NULL);
    strcat(dir, "/");
}

static void touch(const char *name) {
    char path[512];
    snprintf(path, sizeof(path), "%s%s", dir, name);
    int fd = open(path, O_CREAT | O_WRONLY, 0644);
    CHECK(fd >= 0);
    close(fd);
}

static bool exists(const char *name) {
    char path[512];
    snprintf(path, sizeof(path), "%s%s", dir, name);
    return access(path, F_OK) == 0;
}

static void cleanup(const char *const *names, int n) {
    char path[512];
    for (int i = 0; i < n; i++) {
        snprintf(path, sizeof(path), "%s%s", dir, names[i]);
        unlink(path);
    }
    dir[strlen(dir) - 1] = '\0';
    rmdir(dir);
}

static void delete_removes_preview(void) {
    const char *names[] = {"hdz_0242.mp4", "hdz_0242.jpg", "hdz_0242.mp4.star.txt", "hdz_0242.preview"};
    make_dir();
    for (int i = 0; i < 4; i++) touch(names[i]);
    CHECK(rolling_delete_clip(dir, "hdz_0242.mp4") == 0);
    for (int i = 0; i < 4; i++) CHECK(!exists(names[i]));
    cleanup(names, 4);
    printf("PASS %s\n", __func__);
}

static void delete_without_preview_ok(void) {
    const char *names[] = {"hdz_0243.ts", "hdz_0243.jpg"};
    make_dir();
    for (int i = 0; i < 2; i++) touch(names[i]);
    CHECK(rolling_delete_clip(dir, "hdz_0243.ts") == 0);
    CHECK(!exists("hdz_0243.ts"));
    cleanup(names, 2);
    printf("PASS %s\n", __func__);
}

static void preview_not_candidate(void) {
    CHECK(!rolling_is_candidate("hdz_0242.preview"));
    printf("PASS %s\n", __func__);
}

static void scan_ignores_preview(void) {
    const char *names[] = {"hdz_0242.mp4", "hdz_0242.preview"};
    RollingCandidate_t out[8];
    make_dir();
    for (int i = 0; i < 2; i++) touch(names[i]);
    CHECK(rolling_scan(dir, NULL, out, 8) == 1);
    CHECK(strcmp(out[0].name, "hdz_0242.mp4") == 0);
    cleanup(names, 2);
    printf("PASS %s\n", __func__);
}

int main(void) {
    delete_removes_preview();
    delete_without_preview_ok();
    preview_not_candidate();
    scan_ignores_preview();
    puts("test_rolling: all checks passed");
    return 0;
}
