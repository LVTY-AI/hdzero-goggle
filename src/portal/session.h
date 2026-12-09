#pragma once
#include <stdbool.h>
#include <stdint.h>

#define SESSION_LINGER_MS  10000
#define SESSION_BACKOFF_MS 1000

typedef enum { SESSION_NONE, SESSION_CONNECT, SESSION_DISCONNECT } session_action_t;

// Times are uint32_t ms from a monotonic clock (wraparound-safe comparisons).
typedef struct {
    bool connected;
    uint32_t idle_since_ms; // UINT32_MAX = viewers present / not idle
    uint32_t retry_at_ms;   // 0 = no backoff pending
} session_t;

void session_init(session_t *s);
session_action_t session_update(session_t *s, int viewers, uint32_t now_ms);
void session_lost(session_t *s, uint32_t now_ms); // RTSP failed / ended
