#include "session.h"

#define NOT_IDLE UINT32_MAX

static bool reached(uint32_t now, uint32_t t) {
    return (int32_t)(now - t) >= 0;
}

void session_init(session_t *s) {
    s->connected = false;
    s->idle_since_ms = NOT_IDLE;
    s->retry_at_ms = 0;
}

session_action_t session_update(session_t *s, int viewers, uint32_t now_ms) {
    if (!s->connected) {
        if (viewers > 0 && (s->retry_at_ms == 0 || reached(now_ms, s->retry_at_ms))) {
            s->connected = true;
            s->idle_since_ms = NOT_IDLE;
            s->retry_at_ms = 0;
            return SESSION_CONNECT;
        }
        return SESSION_NONE;
    }
    if (viewers > 0) {
        s->idle_since_ms = NOT_IDLE;
        return SESSION_NONE;
    }
    if (s->idle_since_ms == NOT_IDLE) {
        s->idle_since_ms = now_ms;
        return SESSION_NONE;
    }
    if (now_ms - s->idle_since_ms >= SESSION_LINGER_MS) {
        s->connected = false;
        s->idle_since_ms = NOT_IDLE;
        return SESSION_DISCONNECT;
    }
    return SESSION_NONE;
}

void session_lost(session_t *s, uint32_t now_ms) {
    s->connected = false;
    s->idle_since_ms = NOT_IDLE;
    s->retry_at_ms = now_ms + SESSION_BACKOFF_MS;
    if (s->retry_at_ms == 0)
        s->retry_at_ms = 1;
}
