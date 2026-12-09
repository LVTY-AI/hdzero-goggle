#include "dns.h"

#include <string.h>

#define HDR_LEN 12
#define ANSWER_LEN 16

int dns_build_reply(const uint8_t *query, size_t qlen, uint32_t ipv4, uint8_t *out, size_t cap) {
    if (qlen < HDR_LEN)
        return -1;

    uint16_t flags = (uint16_t)((query[2] << 8) | query[3]);
    if (flags & 0x8000) // QR: a response, not a query
        return -1;
    if (flags & 0x7800) // opcode != QUERY
        return -1;
    if (query[4] != 0 || query[5] != 1) // QDCOUNT must be exactly 1
        return -1;

    // Walk the question name. Compression pointers (>= 0xC0) and reserved
    // label types (> 63) are not valid in a question here.
    size_t pos = HDR_LEN;
    for (;;) {
        if (pos >= qlen)
            return -1;
        uint8_t l = query[pos++];
        if (l == 0)
            break;
        if (l > 63 || l > qlen - pos)
            return -1;
        pos += l;
    }
    if (qlen - pos < 4) // QTYPE + QCLASS
        return -1;
    uint16_t qtype = (uint16_t)((query[pos] << 8) | query[pos + 1]);
    uint16_t qclass = (uint16_t)((query[pos + 2] << 8) | query[pos + 3]);
    size_t qend = pos + 4;

    int answer = (qtype == 1 && qclass == 1);
    size_t total = qend + (answer ? ANSWER_LEN : 0);
    if (total > cap)
        return -1;

    out[0] = query[0];
    out[1] = query[1];
    out[2] = (uint8_t)(0x80 | (query[2] & 0x01)); // QR, opcode 0, RD copied
    out[3] = 0x80;                                // RA, RCODE 0
    out[4] = 0;
    out[5] = 1;
    out[6] = 0;
    out[7] = (uint8_t)answer;
    memset(out + 8, 0, 4);
    memcpy(out + HDR_LEN, query + HDR_LEN, qend - HDR_LEN);

    if (answer) {
        static const uint8_t hdr[12] = {0xC0, 0x0C, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4};
        memcpy(out + qend, hdr, sizeof(hdr));
        memcpy(out + qend + sizeof(hdr), &ipv4, 4);
    }
    return (int)total;
}
