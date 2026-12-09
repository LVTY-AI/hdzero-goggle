#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <minIni.h>

#include "core/portal_pin.h"

#define CHECK(c) \
    do { \
        if (!(c)) { \
            fprintf(stderr, "CHECK failed %s:%d: %s\n", __FILE__, __LINE__, #c); \
            exit(1); \
        } \
    } while (0)

static uint8_t g_ctr;
static bool fake_rand(uint8_t *buf, size_t n) {
    for (size_t i = 0; i < n; i++) buf[i] = g_ctr++;
    return true;
}
static bool fail_rand(uint8_t *buf, size_t n) {
    (void)buf;
    (void)n;
    return false;
}

static char g_dir[64];
static char g_ini[128];

static void write_file(const char *text) {
    FILE *f = fopen(g_ini, "w");
    CHECK(f);
    fputs(text, f);
    fclose(f);
}

static void read_file(char *buf, size_t cap) {
    FILE *f = fopen(g_ini, "r");
    CHECK(f);
    size_t n = fread(buf, 1, cap - 1, f);
    buf[n] = 0;
    fclose(f);
}

static bool all_digits(const char *s) {
    for (; *s; s++)
        if (!isdigit((unsigned char)*s)) return false;
    return true;
}

static void stored(char *buf, size_t cap) {
    ini_gets("portal", "pin", "", buf, (int)cap, g_ini);
}

static void test_valid(void) {
    char a32[33], a33[34];
    memset(a32, 'a', 32);
    a32[32] = 0;
    memset(a33, 'a', 33);
    a33[33] = 0;
    CHECK(portal_pin_valid("1234"));
    CHECK(portal_pin_valid("abcD9"));
    CHECK(portal_pin_valid(a32));
    CHECK(!portal_pin_valid(NULL));
    CHECK(!portal_pin_valid(""));
    CHECK(!portal_pin_valid("123"));
    CHECK(!portal_pin_valid(a33));
    CHECK(!portal_pin_valid("12 34"));
    CHECK(!portal_pin_valid("12-34"));
    CHECK(!portal_pin_valid("pin\""));
    CHECK(!portal_pin_valid("ab\\c"));
}

static void test_generate(void) {
    char out[PORTAL_PIN_MAX + 1];
    g_ctr = 0;
    CHECK(portal_pin_generate(out, fake_rand));
    CHECK(strlen(out) == PORTAL_PIN_GEN_LEN);
    CHECK(all_digits(out));
    CHECK(portal_pin_valid(out));
    g_ctr = 250; /* 250..255 must be rejected (modulo bias), then wraps to 0.. */
    CHECK(portal_pin_generate(out, fake_rand));
    CHECK(strcmp(out, "012345") == 0);
    CHECK(!portal_pin_generate(out, fail_rand));
}

static void test_load_missing_generates_and_saves(void) {
    char out[PORTAL_PIN_MAX + 1], s[64];
    write_file("");
    g_ctr = 0;
    CHECK(portal_pin_load(g_ini, out, fake_rand));
    CHECK(strlen(out) == 6 && all_digits(out));
    stored(s, sizeof s);
    CHECK(strcmp(s, out) == 0);
}

static void test_load_keeps_valid(void) {
    char out[PORTAL_PIN_MAX + 1], before[256], after[256];
    write_file("[portal]\npin=Abc123\n");
    read_file(before, sizeof before);
    CHECK(portal_pin_load(g_ini, out, fake_rand));
    CHECK(strcmp(out, "Abc123") == 0);
    read_file(after, sizeof after);
    CHECK(strcmp(before, after) == 0);
}

static void test_load_replaces_invalid(void) {
    const char *bad[] = {"12 34", "1111111111111111111111111111111111111111", "ab"};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        char out[PORTAL_PIN_MAX + 1], s[64], text[128];
        snprintf(text, sizeof text, "[portal]\npin=%s\n", bad[i]);
        write_file(text);
        CHECK(portal_pin_load(g_ini, out, fake_rand));
        CHECK(strlen(out) == 6 && all_digits(out));
        stored(s, sizeof s);
        CHECK(strcmp(s, out) == 0);
    }
}

static void test_load_rand_fail(void) {
    char out[PORTAL_PIN_MAX + 1];
    write_file("");
    CHECK(!portal_pin_load(g_ini, out, fail_rand));
    CHECK(out[0] == 0);
}

static void test_save(void) {
    char s[64];
    write_file("[wifi]\nssid=x\n");
    CHECK(portal_pin_save(g_ini, "xyz9"));
    stored(s, sizeof s);
    CHECK(strcmp(s, "xyz9") == 0);
    CHECK(!portal_pin_save(g_ini, "x"));
    stored(s, sizeof s);
    CHECK(strcmp(s, "xyz9") == 0);
    ini_gets("wifi", "ssid", "", s, sizeof s, g_ini);
    CHECK(strcmp(s, "x") == 0);
}

static void test_urandom(void) {
    uint8_t b[8];
    CHECK(portal_pin_urandom(b, sizeof b));
}

int main(void) {
    snprintf(g_dir, sizeof g_dir, "/tmp/portal_pin_XXXXXX");
    CHECK(mkdtemp(g_dir));
    snprintf(g_ini, sizeof g_ini, "%s/setting.ini", g_dir);

    test_valid();
    test_generate();
    test_load_missing_generates_and_saves();
    test_load_keeps_valid();
    test_load_replaces_invalid();
    test_load_rand_fail();
    test_save();
    test_urandom();

    unlink(g_ini);
    rmdir(g_dir);
    printf("test_portal_pin: OK\n");
    return 0;
}
