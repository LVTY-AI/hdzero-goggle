#ifndef PORTAL_AUTH_H
#define PORTAL_AUTH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AUTH_TOKEN_HEX    32
#define AUTH_MAX_SESSIONS 8
#define AUTH_IDLE_MS      (12u * 3600u * 1000u)
#define AUTH_MAX_FAILS    5
#define AUTH_LOCKOUT_MS   60000u

typedef bool (*auth_rand_fn)(uint8_t *buf, size_t n); /* false = RNG failure */

typedef struct {
    struct {
        char token[AUTH_TOKEN_HEX + 1];
        uint32_t last_ms;
        bool used;
    } sessions[AUTH_MAX_SESSIONS];
    int fails;
    bool locked;
    uint32_t locked_until;
    auth_rand_fn rnd;
} auth_t;

typedef enum { AUTH_OK, AUTH_BAD_PIN, AUTH_LOCKED, AUTH_ERROR } auth_result_t;

void auth_init(auth_t *a, auth_rand_fn rnd);
auth_result_t auth_login(auth_t *a, const char *pin_try, const char *pin, uint32_t now_ms,
                         char token[AUTH_TOKEN_HEX + 1]);
uint32_t auth_retry_after_s(const auth_t *a, uint32_t now_ms); /* 0 if not locked; rounds up */
bool auth_check(auth_t *a, const char *token, uint32_t now_ms); /* refreshes last_ms on success */
void auth_logout(auth_t *a, const char *token);
void auth_logout_all(auth_t *a); /* ends every session; keeps rnd, fail count and lockout */
bool auth_urandom(uint8_t *buf, size_t n); /* reads /dev/urandom */

#ifdef __cplusplus
}
#endif

#endif
