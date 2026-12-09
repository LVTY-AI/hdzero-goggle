#pragma once
#include <stddef.h>
#include <stdint.h>

// Builds a catch-all DNS reply: every A/IN query is answered with ipv4
// (network byte order, TTL 60); other types get an empty NOERROR answer.
// Returns reply length, or -1 = drop the packet (malformed, not a standard
// query, or reply does not fit in cap). Never reads past qlen or writes past cap.
int dns_build_reply(const uint8_t *query, size_t qlen, uint32_t ipv4, uint8_t *out, size_t cap);
