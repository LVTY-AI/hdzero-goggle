#ifndef PORTAL_PIN_H
#define PORTAL_PIN_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The goggle app owns the PIN ([portal] pin in its setting.ini); the portal only reads it. */
#define PIN_DEFAULT_INI "/mnt/app/setting.ini"

/* Selects the settings file and forgets anything cached. */
void pin_init(const char *ini_path);

/* Current PIN, or "" if the file is missing or the stored PIN is invalid ("" never
 * logs in). Re-reads the file on every call. */
const char *pin_get(void);

/* Bumps each time the PIN value changes after the first read: sessions made with
 * the old PIN must end. */
uint32_t pin_generation(void);

#ifdef __cplusplus
}
#endif

#endif
