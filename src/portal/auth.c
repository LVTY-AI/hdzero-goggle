#include "auth.h"

#include <stdio.h>
#include <string.h>

/* Constant-time over the stored length; false on length mismatch. */
static bool ct_equal(const char *given, const char *stored) {
    size_t n = strlen(stored);
    if (strlen(given) != n) return false;
    unsigned char diff = 0;
    for (size_t i = 0; i < n; i++) diff |= (unsigned char)(given[i] ^ stored[i]);
    return diff == 0;
}

/* true if "now" is at or after "then", tolerant of uint32 wrap. */
static bool reached(uint32_t now, uint32_t then) {
    return (uint32_t)(now - then) < 0x80000000u;
}

void auth_init(auth_t *a, auth_rand_fn rnd) {
    memset(a, 0, sizeof *a);
    a->rnd = rnd;
}

auth_result_t auth_login(auth_t *a, const char *pin_try, const char *pin, uint32_t now_ms,
                         char token[AUTH_TOKEN_HEX + 1]) {
    if (a->locked) {
        if (!reached(now_ms, a->locked_until)) return AUTH_LOCKED;
        a->locked = false;
        a->fails = 0;
    }

    /* an empty stored PIN means "no PIN readable": nothing may log in */
    if (!pin_try || !pin || !pin[0] || !ct_equal(pin_try, pin)) {
        if (++a->fails >= AUTH_MAX_FAILS) {
            a->locked = true;
            a->locked_until = now_ms + AUTH_LOCKOUT_MS;
        }
        return AUTH_BAD_PIN;
    }
    a->fails = 0;

    uint8_t raw[AUTH_TOKEN_HEX / 2];
    if (!a->rnd || !a->rnd(raw, sizeof raw)) return AUTH_ERROR;

    /* free slot, else evict the least recently used (also reclaims expired ones) */
    int slot = -1;
    uint32_t oldest_age = 0;
    for (int i = 0; i < AUTH_MAX_SESSIONS; i++) {
        if (!a->sessions[i].used) {
            slot = i;
            break;
        }
        uint32_t age = (uint32_t)(now_ms - a->sessions[i].last_ms);
        if (slot < 0 || age > oldest_age) {
            slot = i;
            oldest_age = age;
        }
    }

    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < sizeof raw; i++) {
        a->sessions[slot].token[2 * i] = hex[raw[i] >> 4];
        a->sessions[slot].token[2 * i + 1] = hex[raw[i] & 0xF];
    }
    a->sessions[slot].token[AUTH_TOKEN_HEX] = '\0';
    a->sessions[slot].last_ms = now_ms;
    a->sessions[slot].used = true;
    memcpy(token, a->sessions[slot].token, AUTH_TOKEN_HEX + 1);
    return AUTH_OK;
}

uint32_t auth_retry_after_s(const auth_t *a, uint32_t now_ms) {
    if (!a->locked || reached(now_ms, a->locked_until)) return 0;
    uint32_t left = (uint32_t)(a->locked_until - now_ms);
    return (left + 999u) / 1000u;
}

/* Index of the live session matching token, or -1. Scans every slot. */
static int find_session(const auth_t *a, const char *token) {
    if (!token || strlen(token) != AUTH_TOKEN_HEX) return -1;
    int found = -1;
    for (int i = 0; i < AUTH_MAX_SESSIONS; i++) {
        if (a->sessions[i].used && ct_equal(token, a->sessions[i].token)) found = i;
    }
    return found;
}

bool auth_check(auth_t *a, const char *token, uint32_t now_ms) {
    int i = find_session(a, token);
    if (i < 0) return false;
    if ((uint32_t)(now_ms - a->sessions[i].last_ms) >= AUTH_IDLE_MS) {
        a->sessions[i].used = false;
        return false;
    }
    a->sessions[i].last_ms = now_ms;
    return true;
}

void auth_logout(auth_t *a, const char *token) {
    int i = find_session(a, token);
    if (i >= 0) {
        memset(&a->sessions[i], 0, sizeof a->sessions[i]);
    }
}

bool auth_urandom(uint8_t *buf, size_t n) {
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f) return false;
    size_t got = fread(buf, 1, n, f);
    fclose(f);
    return got == n;
}

void auth_logout_all(auth_t *a) {
    memset(a->sessions, 0, sizeof a->sessions);
}
