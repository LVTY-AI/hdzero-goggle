#include <stdlib.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "auth.h"
#include "pin.h"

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

static void fresh(auth_t *a) {
    g_ctr = 0;
    auth_init(a, fake_rand);
}

static void test_login_ok(void) {
    auth_t a;
    char tok[AUTH_TOKEN_HEX + 1];
    fresh(&a);
    CHECK(auth_login(&a, "246810", "246810", 0, tok) == AUTH_OK);
    CHECK(strlen(tok) == 32);
    for (size_t i = 0; i < 32; i++) CHECK((tok[i] >= '0' && tok[i] <= '9') || (tok[i] >= 'a' && tok[i] <= 'f'));
    CHECK(auth_check(&a, tok, 1));
}

static void test_wrong_pin(void) {
    auth_t a;
    char tok[AUTH_TOKEN_HEX + 1];
    fresh(&a);
    CHECK(auth_login(&a, "246811", "246810", 0, tok) == AUTH_BAD_PIN);
    CHECK(auth_login(&a, "", "246810", 0, tok) == AUTH_BAD_PIN);
    CHECK(auth_login(&a, "2468100", "246810", 0, tok) == AUTH_BAD_PIN);
}

static void test_lockout(void) {
    auth_t a;
    char tok[AUTH_TOKEN_HEX + 1];
    fresh(&a);
    uint32_t now = 1000;
    for (int i = 0; i < 5; i++) CHECK(auth_login(&a, "000000", "246810", now, tok) == AUTH_BAD_PIN);
    CHECK(auth_login(&a, "246810", "246810", now + 1, tok) == AUTH_LOCKED);
    CHECK(auth_retry_after_s(&a, now + 1) == 60);
    CHECK(auth_retry_after_s(&a, now + 60000) == 0);
    CHECK(auth_login(&a, "246810", "246810", now + 60000, tok) == AUTH_OK);
}

static void test_fail_reset_on_success(void) {
    auth_t a;
    char tok[AUTH_TOKEN_HEX + 1];
    fresh(&a);
    for (int i = 0; i < 4; i++) CHECK(auth_login(&a, "1", "246810", 0, tok) == AUTH_BAD_PIN);
    CHECK(auth_login(&a, "246810", "246810", 0, tok) == AUTH_OK);
    for (int i = 0; i < 4; i++) CHECK(auth_login(&a, "1", "246810", 0, tok) == AUTH_BAD_PIN);
    /* still not locked */
    CHECK(auth_login(&a, "246810", "246810", 0, tok) == AUTH_OK);
}

static void test_idle_expiry(void) {
    auth_t a;
    char tok[AUTH_TOKEN_HEX + 1];
    fresh(&a);
    CHECK(auth_login(&a, "246810", "246810", 0, tok) == AUTH_OK);
    CHECK(auth_check(&a, tok, AUTH_IDLE_MS - 1));
    CHECK(auth_check(&a, tok, 2 * AUTH_IDLE_MS - 2));
    CHECK(!auth_check(&a, tok, 3 * AUTH_IDLE_MS));
}

static void test_lru_eviction(void) {
    auth_t a;
    char tok[9][AUTH_TOKEN_HEX + 1];
    fresh(&a);
    for (uint32_t i = 0; i < 8; i++) CHECK(auth_login(&a, "246810", "246810", i, tok[i]) == AUTH_OK);
    CHECK(auth_check(&a, tok[0], 8));
    CHECK(auth_login(&a, "246810", "246810", 8, tok[8]) == AUTH_OK);
    CHECK(!auth_check(&a, tok[1], 9));
    CHECK(auth_check(&a, tok[0], 9));
    CHECK(auth_check(&a, tok[8], 9));
    CHECK(auth_check(&a, tok[2], 9));
}

static void test_logout(void) {
    auth_t a;
    char tok[AUTH_TOKEN_HEX + 1];
    fresh(&a);
    CHECK(auth_login(&a, "246810", "246810", 0, tok) == AUTH_OK);
    auth_logout(&a, "ffffffffffffffffffffffffffffffff");
    auth_logout(&a, NULL);
    CHECK(auth_check(&a, tok, 1));
    auth_logout(&a, tok);
    CHECK(!auth_check(&a, tok, 2));
}

static void test_bad_tokens(void) {
    auth_t a;
    char tok[AUTH_TOKEN_HEX + 1], bad[AUTH_TOKEN_HEX + 1];
    fresh(&a);
    CHECK(auth_login(&a, "246810", "246810", 0, tok) == AUTH_OK);
    CHECK(!auth_check(&a, NULL, 1));
    CHECK(!auth_check(&a, "", 1));
    memcpy(bad, tok, sizeof bad);
    bad[31] = '\0';
    CHECK(!auth_check(&a, bad, 1));
    memcpy(bad, tok, sizeof bad);
    bad[5] = bad[5] == 'a' ? 'b' : 'a';
    CHECK(!auth_check(&a, bad, 1));
    CHECK(auth_check(&a, tok, 1));
}

static void test_rng_failure(void) {
    auth_t a;
    char tok[AUTH_TOKEN_HEX + 1] = "";
    auth_init(&a, fail_rand);
    CHECK(auth_login(&a, "246810", "246810", 0, tok) == AUTH_ERROR);
    CHECK(!auth_check(&a, "00000000000000000000000000000000", 1));
}

static void test_wraparound(void) {
    auth_t a;
    char tok[AUTH_TOKEN_HEX + 1];
    fresh(&a);
    CHECK(auth_login(&a, "246810", "246810", 0xFFFFFF00u, tok) == AUTH_OK);
    CHECK(auth_check(&a, tok, 0x00000100u));
}

static void test_urandom_and_pin(void) {
    uint8_t b[16], z[16] = {0};
    CHECK(auth_urandom(b, sizeof b));
    CHECK(memcmp(b, z, sizeof b) != 0);
    CHECK(strcmp(pin_get(), "246810") == 0);
}

int main(void) {
    test_login_ok();
    test_wrong_pin();
    test_lockout();
    test_fail_reset_on_success();
    test_idle_expiry();
    test_lru_eviction();
    test_logout();
    test_bad_tokens();
    test_rng_failure();
    test_wraparound();
    test_urandom_and_pin();
    printf("PASS test_auth\n");
    return 0;
}
