#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <minIni.h>

#include "pin.h"

#define CHECK(c) \
    do { \
        if (!(c)) { \
            fprintf(stderr, "CHECK failed %s:%d: %s\n", __FILE__, __LINE__, #c); \
            exit(1); \
        } \
    } while (0)

static char g_dir[512];
static char g_ini[600];

static void set_pin(const char *pin) { CHECK(ini_puts("portal", "pin", pin, g_ini)); }

static void test_reads_pin(void) {
    set_pin("Abc123");
    pin_init(g_ini);
    CHECK(strcmp(pin_get(), "Abc123") == 0);
}

static void test_missing_file_empty(void) {
    char p[700];
    snprintf(p, sizeof p, "%s/nope.ini", g_dir);
    pin_init(p);
    CHECK(strcmp(pin_get(), "") == 0);
    CHECK(strcmp(pin_get(), "") == 0);
}

static void test_invalid_empty(void) {
    const char *bad[] = {"ab", "12 34", "123456789012345678901234567890123", "a-b-c"};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        set_pin(bad[i]);
        pin_init(g_ini);
        CHECK(strcmp(pin_get(), "") == 0);
    }
}

static void test_change_bumps_generation(void) {
    set_pin("Abc123");
    pin_init(g_ini);
    CHECK(strcmp(pin_get(), "Abc123") == 0);
    uint32_t g = pin_generation();
    set_pin("Xyz789");
    CHECK(strcmp(pin_get(), "Xyz789") == 0);
    CHECK(pin_generation() == g + 1);
    CHECK(strcmp(pin_get(), "Xyz789") == 0);
    CHECK(pin_generation() == g + 1);
    set_pin("Abc123");
    CHECK(strcmp(pin_get(), "Abc123") == 0);
    CHECK(pin_generation() == g + 2);
}

static void test_unrelated_write_keeps_generation(void) {
    set_pin("Abc123");
    pin_init(g_ini);
    CHECK(strcmp(pin_get(), "Abc123") == 0);
    uint32_t g = pin_generation();
    CHECK(ini_puts("wifi", "ssid", "x", g_ini));
    CHECK(strcmp(pin_get(), "Abc123") == 0);
    CHECK(pin_generation() == g);
}

/* minIni rewrites a same-length value in place (same inode, same size). On a
 * filesystem with coarse timestamps the mtime may not move either: the change
 * must still be seen. */
static void test_same_length_same_mtime_change(void) {
    set_pin("Abc123");
    pin_init(g_ini);
    CHECK(strcmp(pin_get(), "Abc123") == 0);
    uint32_t g = pin_generation();
    struct stat before;
    CHECK(stat(g_ini, &before) == 0);
    set_pin("Xyz789");
    struct timespec ts[2] = {before.st_atim, before.st_mtim};
    CHECK(utimensat(AT_FDCWD, g_ini, ts, 0) == 0);
    CHECK(strcmp(pin_get(), "Xyz789") == 0);
    CHECK(pin_generation() == g + 1);
}

/* Removing the PIN is a change too: sessions made with the old PIN must end. */
static void test_removed_pin_bumps_generation(void) {
    set_pin("Abc123");
    pin_init(g_ini);
    CHECK(strcmp(pin_get(), "Abc123") == 0);
    uint32_t g = pin_generation();
    set_pin("");
    CHECK(strcmp(pin_get(), "") == 0);
    CHECK(pin_generation() == g + 1);
}

int main(void) {
    const char *tmp = getenv("TMPDIR");
    snprintf(g_dir, sizeof g_dir, "%s/pinXXXXXX", tmp && *tmp ? tmp : "/tmp");
    CHECK(mkdtemp(g_dir) != NULL);
    snprintf(g_ini, sizeof g_ini, "%s/setting.ini", g_dir);

    test_reads_pin();
    test_missing_file_empty();
    test_invalid_empty();
    test_change_bumps_generation();
    test_unrelated_write_keeps_generation();
    test_same_length_same_mtime_change();
    test_removed_pin_bumps_generation();

    unlink(g_ini);
    rmdir(g_dir);
    printf("PASS test_pin\n");
    return 0;
}
