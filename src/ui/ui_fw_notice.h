#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>

#include <lvgl/lvgl.h>

typedef enum {
    FW_NOTICE_KEY_UP,
    FW_NOTICE_KEY_DOWN,
    FW_NOTICE_KEY_CLICK,
    FW_NOTICE_KEY_BACK,
} fw_notice_key_t;

// Compiled in unless the tree has a FIRMWARE_LINE file at its root. Without it
// every call below is an empty stub, so the call sites need no #ifdef.
#if !defined(HDZ_FW_NOTICE) && defined(__has_include)
#if !__has_include("../FIRMWARE_LINE")
#define HDZ_FW_NOTICE 1
#endif
#endif

#ifdef HDZ_FW_NOTICE

// Once, after the menu is built: highlight the Firmware entry and put the
// "available" line along the top of the menu pane. Both are always on.
void fw_notice_menu_init(lv_obj_t *menu, lv_obj_t *firmware_label);

// Every main loop pass, with lvgl_mutex held. Once per boot it shows the popup
// over the menu (10 s) or the OSD line over video (10 s).
void fw_notice_tick(void);

// While the popup is up it owns the dial and the left button.
bool fw_notice_popup_active(void);
bool fw_notice_handle_key(fw_notice_key_t key);

#else

static inline void fw_notice_menu_init(lv_obj_t *menu, lv_obj_t *firmware_label) {
    (void)menu;
    (void)firmware_label;
}
static inline void fw_notice_tick(void) {}
static inline bool fw_notice_popup_active(void) {
    return false;
}
static inline bool fw_notice_handle_key(fw_notice_key_t key) {
    (void)key;
    return false;
}

#endif

#ifdef __cplusplus
}
#endif
