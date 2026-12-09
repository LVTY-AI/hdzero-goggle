#include <stdlib.h>
#include <stdbool.h>
#include <stdio.h>

#include "session.h"

#define CHECK(c) \
    do { \
        if (!(c)) { \
            fprintf(stderr, "CHECK failed %s:%d: %s\n", __FILE__, __LINE__, #c); \
            exit(1); \
        } \
    } while (0)

static void test_connect_on_first_viewer(void) {
    session_t s;
    session_init(&s);
    CHECK(session_update(&s, 0, 0) == SESSION_NONE);
    CHECK(session_update(&s, 1, 100) == SESSION_CONNECT);
    CHECK(session_update(&s, 1, 200) == SESSION_NONE);
}

static void test_linger(void) {
    session_t s;
    session_init(&s);
    CHECK(session_update(&s, 1, 0) == SESSION_CONNECT);
    CHECK(session_update(&s, 0, 1000) == SESSION_NONE);
    CHECK(session_update(&s, 0, 10999) == SESSION_NONE);
    CHECK(session_update(&s, 0, 11000) == SESSION_DISCONNECT);
    CHECK(session_update(&s, 0, 12000) == SESSION_NONE);

    session_init(&s);
    CHECK(session_update(&s, 1, 0) == SESSION_CONNECT);
    CHECK(session_update(&s, 0, 1000) == SESSION_NONE);
    CHECK(session_update(&s, 1, 5000) == SESSION_NONE);
    CHECK(session_update(&s, 0, 6000) == SESSION_NONE);
    CHECK(session_update(&s, 0, 15999) == SESSION_NONE);
    CHECK(session_update(&s, 0, 16000) == SESSION_DISCONNECT);
}

static void test_lost_session_backoff(void) {
    session_t s;
    session_init(&s);
    CHECK(session_update(&s, 1, 0) == SESSION_CONNECT);
    session_lost(&s, 2000);
    CHECK(session_update(&s, 1, 2500) == SESSION_NONE);
    CHECK(session_update(&s, 1, 3000) == SESSION_CONNECT);
}

int main(void) {
    test_connect_on_first_viewer();
    test_linger();
    test_lost_session_backoff();
    puts("PASS test_session");
    return 0;
}
