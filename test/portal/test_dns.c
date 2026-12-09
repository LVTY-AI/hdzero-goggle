#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dns.h"

// Stays active under -DNDEBUG and never wraps side effects.
#define CHECK(c) \
    do { \
        if (!(c)) { \
            fprintf(stderr, "CHECK failed %s:%d: %s\n", __FILE__, __LINE__, #c); \
            exit(1); \
        } \
    } while (0)

static const uint8_t NAME[] = {17, 'c', 'o', 'n', 'n', 'e', 'c', 't', 'i', 'v', 'i', 't', 'y', 'c', 'h', 'e', 'c', 'k',
                               7,  'g', 's', 't', 'a', 't', 'i', 'c', 3,   'c', 'o', 'm', 0};

static uint32_t ip(void) {
    const uint8_t b[4] = {0xC0, 0xA8, 0x02, 0x7A};
    uint32_t v;
    memcpy(&v, b, 4);
    return v;
}

// Builds a query with the given qtype; returns its length.
static size_t mkquery(uint8_t *q, uint16_t qtype) {
    memset(q, 0, 12);
    q[0] = 0xBE;
    q[1] = 0xEF;
    q[2] = 0x01; // RD
    q[5] = 1;    // QDCOUNT
    memcpy(q + 12, NAME, sizeof(NAME));
    size_t n = 12 + sizeof(NAME);
    q[n++] = qtype >> 8;
    q[n++] = qtype & 0xff;
    q[n++] = 0;
    q[n++] = 1;
    return n;
}

static void test_a_answered(void) {
    uint8_t q[128], out[128];
    size_t ql = mkquery(q, 1);
    int n = dns_build_reply(q, ql, ip(), out, sizeof(out));
    CHECK(n == (int)ql + 16);
    CHECK(out[0] == 0xBE && out[1] == 0xEF);
    CHECK(out[2] == 0x81 && out[3] == 0x80);
    CHECK(out[4] == 0 && out[5] == 1);
    CHECK(out[6] == 0 && out[7] == 1);
    CHECK(out[8] == 0 && out[9] == 0 && out[10] == 0 && out[11] == 0);
    CHECK(memcmp(out + 12, q + 12, ql - 12) == 0);
    static const uint8_t ans[16] = {0xC0, 0x0C, 0, 1, 0, 1, 0, 0, 0, 0x3C, 0, 4, 0xC0, 0xA8, 0x02, 0x7A};
    CHECK(memcmp(out + ql, ans, 16) == 0);
}

static void test_aaaa_no_answer(void) {
    uint8_t q[128], out[128];
    size_t ql = mkquery(q, 28);
    int n = dns_build_reply(q, ql, ip(), out, sizeof(out));
    CHECK(n == (int)ql);
    CHECK(out[2] == 0x81 && out[3] == 0x80);
    CHECK(out[4] == 0 && out[5] == 1);
    CHECK(out[6] == 0 && out[7] == 0);
    CHECK(memcmp(out + 12, q + 12, ql - 12) == 0);
}

static void test_malformed_dropped(void) {
    uint8_t q[128], out[128];
    size_t ql = mkquery(q, 1);

    CHECK(dns_build_reply(q, 11, ip(), out, sizeof(out)) == -1);
    CHECK(dns_build_reply(q, 0, ip(), out, sizeof(out)) == -1);

    uint8_t t[128];
    memcpy(t, q, ql);
    t[2] |= 0x80; // QR set
    CHECK(dns_build_reply(t, ql, ip(), out, sizeof(out)) == -1);

    memcpy(t, q, ql);
    t[5] = 0; // QDCOUNT 0
    CHECK(dns_build_reply(t, ql, ip(), out, sizeof(out)) == -1);
    t[5] = 2; // QDCOUNT 2
    CHECK(dns_build_reply(t, ql, ip(), out, sizeof(out)) == -1);

    memcpy(t, q, ql);
    t[12] = 64; // label too long
    CHECK(dns_build_reply(t, ql, ip(), out, sizeof(out)) == -1);
    t[12] = 0xC0; // compression pointer in question
    CHECK(dns_build_reply(t, ql, ip(), out, sizeof(out)) == -1);

    memcpy(t, q, ql);
    t[2] |= 0x08; // opcode 1
    CHECK(dns_build_reply(t, ql, ip(), out, sizeof(out)) == -1);

    // name runs past qlen, at every truncation point
    for (size_t l = 12; l < ql; l++)
        CHECK(dns_build_reply(q, l, ip(), out, sizeof(out)) == -1);
}

static void test_cap(void) {
    uint8_t q[128], out[128];
    size_t ql = mkquery(q, 1);
    CHECK(dns_build_reply(q, ql, ip(), out, ql + 15) == -1);
    CHECK(dns_build_reply(q, ql, ip(), out, ql + 16) == (int)ql + 16);
    CHECK(dns_build_reply(q, ql, ip(), out, 5) == -1);
    ql = mkquery(q, 28);
    CHECK(dns_build_reply(q, ql, ip(), out, ql - 1) == -1);
    CHECK(dns_build_reply(q, ql, ip(), out, ql) == (int)ql);
}

int main(void) {
    test_a_answered();
    test_aaaa_no_answer();
    test_malformed_dropped();
    test_cap();
    printf("PASS test_dns\n");
    return 0;
}
