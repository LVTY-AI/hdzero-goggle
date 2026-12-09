#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Portal PIN: [A-Za-z0-9], case-sensitive, 4..32 chars. Stored as [portal] pin. */
#define PORTAL_PIN_MIN     4
#define PORTAL_PIN_MAX     32 /* chars, excl. NUL */
#define PORTAL_PIN_GEN_LEN 6

typedef bool (*portal_pin_rand_fn)(uint8_t *buf, size_t n); /* false = RNG failure */

bool portal_pin_valid(const char *pin);

/* Random PORTAL_PIN_GEN_LEN-digit PIN. false (and out = "") on RNG failure. */
bool portal_pin_generate(char out[PORTAL_PIN_MAX + 1], portal_pin_rand_fn rnd);

bool portal_pin_urandom(uint8_t *buf, size_t n);

/* Reads [portal] pin from ini_path into out. If missing or invalid: generates
 * one, writes it back and returns it. false (out = "") only if generation or
 * the write fails. */
bool portal_pin_load(const char *ini_path, char out[PORTAL_PIN_MAX + 1], portal_pin_rand_fn rnd);

/* false if pin is invalid (file untouched) or the write fails. */
bool portal_pin_save(const char *ini_path, const char *pin);

#ifdef __cplusplus
}
#endif
