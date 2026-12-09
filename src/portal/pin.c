#include "pin.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <minIni.h>

/* Same rule as the goggle app's portal_pin_valid() (src/core/portal_pin.c). */
#define PIN_MIN 4
#define PIN_MAX 32

static struct {
    char path[256];
    bool loaded; /* pin holds a value read from path */
    char pin[PIN_MAX + 1];
    uint32_t gen;
} g;

static bool valid(const char *s) {
    size_t n = strlen(s);
    if (n < PIN_MIN || n > PIN_MAX) return false;
    for (size_t i = 0; i < n; i++)
        if (!isalnum((unsigned char)s[i])) return false;
    return true;
}

void pin_init(const char *ini_path) {
    snprintf(g.path, sizeof g.path, "%s", ini_path ? ini_path : "");
    g.loaded = false;
    g.pin[0] = '\0';
}

/* Re-reads on every call. No stat cache: minIni rewrites a same-length value in
 * place (same inode and size), and on a coarse-timestamp filesystem the mtime
 * may not move either, so file identity cannot tell a PIN change apart. The file
 * is small and portal requests are rare. */
const char *pin_get(void) {
    char next[PIN_MAX + 1] = "";
    char buf[PIN_MAX * 2 + 2]; /* oversized: long values read as invalid, not truncated */
    ini_gets("portal", "pin", "", buf, sizeof buf, g.path);
    if (valid(buf)) memcpy(next, buf, strlen(buf) + 1);
    if (g.loaded && strcmp(next, g.pin) != 0) g.gen++;
    memcpy(g.pin, next, sizeof g.pin);
    g.loaded = true;
    return g.pin;
}

uint32_t pin_generation(void) { return g.gen; }
