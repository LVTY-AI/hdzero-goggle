#include <stdlib.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "fanout.h"

#define CHECK(c) \
    do { \
        if (!(c)) { \
            fprintf(stderr, "CHECK failed %s:%d: %s\n", __FILE__, __LINE__, #c); \
            exit(1); \
        } \
    } while (0)

static void push_s(fanout_t *f, const char *s, bool key) {
    fanout_push(f, (const uint8_t *)s, strlen(s), key);
}

static bool pending_is(fanout_t *f, int id, const char *s) {
    const uint8_t *d = NULL;
    size_t n = fanout_peek(f, id, &d);
    return n == strlen(s) && (n == 0 || memcmp(d, s, n) == 0);
}

static void test_join_waits_for_keyframe(void) {
    fanout_t *f = fanout_create(FANOUT_MAX_QUEUED);
    fanout_set_init(f, (const uint8_t *)"INIT", 4);
    CHECK(fanout_add(f, 1));
    push_s(f, "p1", false);
    CHECK(pending_is(f, 1, ""));
    push_s(f, "k1", true);
    CHECK(pending_is(f, 1, "INITk1"));
    push_s(f, "p2", false);
    fanout_consume(f, 1, 6);
    CHECK(pending_is(f, 1, "p2"));
    fanout_destroy(f);
}

static void test_init_sent_once(void) {
    fanout_t *f = fanout_create(FANOUT_MAX_QUEUED);
    fanout_set_init(f, (const uint8_t *)"INIT", 4);
    CHECK(fanout_add(f, 1));
    push_s(f, "k1", true);
    push_s(f, "k2", true);
    CHECK(pending_is(f, 1, "INITk1k2"));
    fanout_destroy(f);
}

static void test_new_init_closes_clients(void) {
    fanout_t *f = fanout_create(FANOUT_MAX_QUEUED);
    fanout_set_init(f, (const uint8_t *)"INIT", 4);
    CHECK(fanout_add(f, 1));
    fanout_set_init(f, (const uint8_t *)"INIT", 4);
    CHECK(!fanout_should_close(f, 1));
    fanout_set_init(f, (const uint8_t *)"INIT2", 5);
    CHECK(fanout_should_close(f, 1));
    fanout_destroy(f);
}

static void test_slow_client_closed_others_unaffected(void) {
    fanout_t *f = fanout_create(16);
    fanout_set_init(f, (const uint8_t *)"INIT", 4);
    CHECK(fanout_add(f, 1));
    CHECK(fanout_add(f, 2));
    push_s(f, "0123456789", true);
    CHECK(!fanout_should_close(f, 1));
    const uint8_t *d;
    size_t n = fanout_peek(f, 2, &d);
    CHECK(n == 14);
    fanout_consume(f, 2, n);
    push_s(f, "abcdefghij", false);
    CHECK(fanout_should_close(f, 1));
    CHECK(!fanout_should_close(f, 2));
    CHECK(pending_is(f, 2, "abcdefghij"));
    fanout_destroy(f);
}

static void test_limits(void) {
    fanout_t *f = fanout_create(FANOUT_MAX_QUEUED);
    for (int i = 1; i <= FANOUT_MAX_CLIENTS; i++)
        CHECK(fanout_add(f, i));
    CHECK(fanout_count(f) == FANOUT_MAX_CLIENTS);
    CHECK(!fanout_add(f, 99));
    CHECK(!fanout_add(f, 3));
    fanout_remove(f, 3);
    CHECK(fanout_count(f) == FANOUT_MAX_CLIENTS - 1);
    CHECK(fanout_add(f, 99));
    fanout_destroy(f);
}

int main(void) {
    test_join_waits_for_keyframe();
    test_init_sent_once();
    test_new_init_closes_clients();
    test_slow_client_closed_others_unaffected();
    test_limits();
    puts("PASS test_fanout");
    return 0;
}
