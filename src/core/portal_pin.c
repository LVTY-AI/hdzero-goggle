#include "portal_pin.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include <minIni.h>

#define PIN_SECTION "portal"
#define PIN_KEY     "pin"

bool portal_pin_valid(const char *pin) {
    if (!pin) return false;
    size_t n = strlen(pin);
    if (n < PORTAL_PIN_MIN || n > PORTAL_PIN_MAX) return false;
    for (size_t i = 0; i < n; i++)
        if (!isalnum((unsigned char)pin[i])) return false;
    return true;
}

bool portal_pin_generate(char out[PORTAL_PIN_MAX + 1], portal_pin_rand_fn rnd) {
    size_t len = 0;
    out[0] = '\0';
    while (len < PORTAL_PIN_GEN_LEN) {
        uint8_t b[16];
        if (!rnd || !rnd(b, sizeof b)) {
            out[0] = '\0';
            return false;
        }
        for (size_t i = 0; i < sizeof b && len < PORTAL_PIN_GEN_LEN; i++) {
            if (b[i] >= 250) continue; /* 250 = 25 * 10: keeps b % 10 unbiased */
            out[len++] = (char)('0' + b[i] % 10);
        }
    }
    out[len] = '\0';
    return true;
}

bool portal_pin_urandom(uint8_t *buf, size_t n) {
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f) return false;
    size_t got = fread(buf, 1, n, f);
    fclose(f);
    return got == n;
}

bool portal_pin_save(const char *ini_path, const char *pin) {
    if (!portal_pin_valid(pin)) return false;
    return ini_puts(PIN_SECTION, PIN_KEY, pin, ini_path) != 0;
}

bool portal_pin_load(const char *ini_path, char out[PORTAL_PIN_MAX + 1], portal_pin_rand_fn rnd) {
    /* Larger than a valid PIN so over-long values read as invalid, not truncated. */
    char buf[PORTAL_PIN_MAX * 2 + 2];
    ini_gets(PIN_SECTION, PIN_KEY, "", buf, sizeof buf, ini_path);
    if (portal_pin_valid(buf)) {
        memcpy(out, buf, strlen(buf) + 1); /* valid => fits */
        return true;
    }
    if (!portal_pin_generate(out, rnd) || !portal_pin_save(ini_path, out)) {
        out[0] = '\0';
        return false;
    }
    return true;
}
