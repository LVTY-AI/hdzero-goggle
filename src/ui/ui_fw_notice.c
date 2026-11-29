#include "ui/ui_fw_notice.h"

#ifdef HDZ_FW_NOTICE

#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "../conf/ui.h"

#include "core/app_state.h"
#include "core/common.hh"
#include "core/settings.h"
#include "lang/language.h"
#include "ui/page_common.h"
#include "ui/ui_image_setting.h"
#include "ui/ui_main_menu.h"
#include "util/time.h"

extern pthread_mutex_t lvgl_mutex;

#define FW_NOTICE_VERSION "2.0.0"
#define FW_NOTICE_URL     "lvty.ai/ripples"
#define FW_NOTICE_MS      10000

// The green the Firmware menu entry uses elsewhere (LIGHT_GREEN, 0x00ff00).
#define FW_NOTICE_COLOR LIGHT_GREEN

// QR code for https://lvty.ai/ripples: version 2, error correction M, no quiet
// zone. One uint32_t per row, bit x = column x (bit 0 is the left edge).
#define QR_N     25
#define QR_QUIET 4
static const uint32_t qr_rows[QR_N] = {
    0x1fd2c7f, 0x1049641, 0x1745d5d, 0x175f35d, 0x175575d,
    0x1059341, 0x1fd557f, 0x0011100, 0x07c7c7d, 0x08a4007,
    0x1a79757, 0x1188b95, 0x1d6714d, 0x0ab2427, 0x1bfd855,
    0x11c8c2d, 0x05feb49, 0x0319100, 0x1d5427f, 0x0b15741,
    0x1dff15d, 0x1f7c15d, 0x1633f5d, 0x139ce41, 0x1fe9d7f,
};

///////////////////////////////////////////////////////////////////////////////
// Menu entry and menu line

void fw_notice_menu_init(lv_obj_t *menu, lv_obj_t *firmware_label) {
    static const lv_coord_t root_size[] = {UI_MENU_ROOT_SIZE};
    static const lv_coord_t view_size[] = {UI_PAGE_VIEW_SIZE};
    char buf[160];

    if (firmware_label)
        lv_obj_set_style_text_color(firmware_label, FW_NOTICE_COLOR, 0);

    // Right-aligned along the page's title row, clear of the page title on the
    // left and inside the menu on the right.
    const bool big = lv_disp_get_hor_res(NULL) >= 1600;
    const lv_coord_t margin = 16, title_room = big ? 260 : 200;
    const lv_coord_t menu_w = lv_obj_get_width(menu);
    const lv_coord_t left = root_size[0] + title_room;
    const lv_coord_t right = (root_size[0] + view_size[0] < menu_w ? root_size[0] + view_size[0] : menu_w) - margin;

    lv_obj_t *line = lv_label_create(menu);
    snprintf(buf, sizeof(buf), "v%s %s! %s %s %s.", FW_NOTICE_VERSION, _lang("Available"),
             _lang("Visit"), FW_NOTICE_URL, _lang("to download"));
    lv_label_set_text(line, buf);
    lv_obj_add_flag(line, LV_OBJ_FLAG_FLOATING);
    lv_obj_clear_flag(line, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_text_font(line, UI_PAGE_TEXT_FONT, 0);
    lv_obj_set_style_text_color(line, FW_NOTICE_COLOR, 0);
    lv_obj_set_style_text_align(line, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_long_mode(line, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_set_width(line, right - left);
    lv_obj_set_pos(line, left, 12);
}

///////////////////////////////////////////////////////////////////////////////
// Startup popup (over the menu)

static lv_obj_t *popup;
static lv_obj_t *popup_btn[2]; // 0 = Exit, 1 = Do Not Show Again
static lv_color_t *popup_qr_buf;
static int popup_sel;
static atomic_bool popup_up;

static void popup_apply_focus(void) {
    for (int i = 0; i < 2; i++) {
        bool focused = (i == popup_sel);
        lv_obj_set_style_bg_color(popup_btn[i], focused ? lv_color_make(0, 0xa0, 0) : lv_color_make(0x40, 0x40, 0x40), 0);
        lv_obj_set_style_border_width(popup_btn[i], focused ? 2 : 0, 0);
        lv_obj_set_style_border_color(popup_btn[i], lv_color_white(), 0);
    }
}

static lv_obj_t *popup_label(lv_obj_t *parent, const char *text, lv_color_t color, lv_coord_t width) {
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, width);
    lv_obj_set_style_text_font(l, UI_PAGE_TEXT_FONT, 0);
    lv_obj_set_style_text_color(l, color, 0);
    return l;
}

static lv_obj_t *popup_button(lv_obj_t *parent, const char *text) {
    lv_obj_t *b = lv_obj_create(parent);
    lv_obj_set_size(b, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(b, 8, 0);
    lv_obj_set_style_pad_hor(b, 24, 0);
    lv_obj_set_style_pad_ver(b, 12, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, UI_PAGE_TEXT_FONT, 0);
    lv_obj_set_style_text_color(l, lv_color_white(), 0);
    return b;
}

static void popup_draw_qr(lv_obj_t *canvas, int scale, int side) {
    const lv_color_t dark = lv_color_black(), light = lv_color_white();

    for (int y = 0; y < side; y++) {
        int my = y / scale - QR_QUIET;
        for (int x = 0; x < side; x++) {
            int mx = x / scale - QR_QUIET;
            bool on = mx >= 0 && my >= 0 && mx < QR_N && my < QR_N && ((qr_rows[my] >> mx) & 1);
            popup_qr_buf[y * side + x] = on ? dark : light;
        }
    }
    lv_obj_invalidate(canvas);
}

static void popup_create(void) {
    const bool big = lv_disp_get_hor_res(NULL) >= 1600;
    const int scale = big ? 8 : 5;
    const int side = (QR_N + 2 * QR_QUIET) * scale;
    const lv_coord_t pad = big ? 32 : 24, gap = big ? 32 : 24;
    const lv_coord_t width = big ? 1120 : 800;
    const lv_coord_t col_w = width - 2 * pad - gap - side - 8;
    char buf[160];

    popup = lv_obj_create(lv_layer_top());
    lv_obj_set_size(popup, width, LV_SIZE_CONTENT);
    lv_obj_clear_flag(popup, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(popup, lv_color_make(0x20, 0x20, 0x20), 0);
    lv_obj_set_style_bg_opa(popup, LV_OPA_COVER, 0);
    // Same red as the two lines down the sides of the menu.
    lv_obj_set_style_border_color(popup, lv_color_make(255, 0, 0), 0);
    lv_obj_set_style_border_width(popup, 3, 0);
    lv_obj_set_style_radius(popup, 12, 0);
    lv_obj_set_style_pad_all(popup, pad, 0);
    lv_obj_set_style_pad_column(popup, gap, 0);
    lv_obj_set_flex_flow(popup, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(popup, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_center(popup);

    popup_qr_buf = malloc((size_t)side * side * sizeof(lv_color_t));
    lv_obj_t *qr = lv_canvas_create(popup);
    if (popup_qr_buf) {
        lv_canvas_set_buffer(qr, popup_qr_buf, side, side, LV_IMG_CF_TRUE_COLOR);
        popup_draw_qr(qr, scale, side);
    }

    lv_obj_t *col = lv_obj_create(popup);
    lv_obj_set_size(col, col_w, LV_SIZE_CONTENT);
    lv_obj_clear_flag(col, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_opa(col, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(col, 0, 0);
    lv_obj_set_style_pad_all(col, 0, 0);
    lv_obj_set_style_pad_row(col, big ? 20 : 14, 0);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);

    snprintf(buf, sizeof(buf), "Ripples v%s %s", FW_NOTICE_VERSION, _lang("firmware is available"));
    popup_label(col, buf, FW_NOTICE_COLOR, col_w);
    snprintf(buf, sizeof(buf), "%s %s", _lang("Download it at"), FW_NOTICE_URL);
    popup_label(col, buf, lv_color_white(), col_w);

    lv_obj_t *row = lv_obj_create(col);
    lv_obj_set_size(row, col_w, LV_SIZE_CONTENT);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_set_style_pad_top(row, big ? 16 : 8, 0);
    lv_obj_set_style_pad_column(row, 16, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW_WRAP);
    popup_btn[0] = popup_button(row, _lang("Exit"));
    popup_btn[1] = popup_button(row, _lang("Do Not Show Again"));

    popup_sel = 0;
    popup_apply_focus();
    atomic_store(&popup_up, true);
}

static void popup_destroy(void) {
    if (popup) {
        lv_obj_del(popup);
        popup = NULL;
    }
    free(popup_qr_buf);
    popup_qr_buf = NULL;
    atomic_store(&popup_up, false);
}

bool fw_notice_popup_active(void) {
    return atomic_load(&popup_up);
}

///////////////////////////////////////////////////////////////////////////////
// OSD line (over video)

static lv_obj_t *osd_line;

static void osd_line_show(void) {
    osd_line = lv_label_create(lv_layer_top());
    lv_label_set_text(osd_line, _lang("Update Available"));
    lv_obj_set_style_text_font(osd_line, UI_MENU_ENTRY_FONT, 0);
    lv_obj_set_style_text_color(osd_line, FW_NOTICE_COLOR, 0);
    lv_obj_set_style_bg_color(osd_line, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(osd_line, LV_OPA_70, 0);
    lv_obj_set_style_pad_all(osd_line, 6, 0);
    lv_obj_set_style_radius(osd_line, 4, 0);
    // A fifth of the way down: below the top rows of readouts, above the middle.
    lv_obj_align(osd_line, LV_ALIGN_TOP_MID, 0, lv_disp_get_ver_res(NULL) / 5);
}

static void osd_line_hide(void) {
    if (osd_line) {
        lv_obj_del(osd_line);
        osd_line = NULL;
    }
}

///////////////////////////////////////////////////////////////////////////////
// Once-per-boot logic

typedef enum { NOTICE_PENDING, NOTICE_POPUP, NOTICE_OSD, NOTICE_DONE } notice_state_t;

// setting.ini: [notice] dismissed=true after "Do Not Show Again".

static notice_state_t state = NOTICE_PENDING;
static uint32_t shown_at;

static void notice_dismiss_forever(void) {
    settings_put_bool("notice", "dismissed", true);
}

void fw_notice_tick(void) {
    if (state == NOTICE_DONE || g_init_done == 0)
        return;

    const uint32_t now = time_ms();

    switch (state) {
    case NOTICE_PENDING:
        // Decide once, from wherever the goggle booted to.
        if (settings_get_bool("notice", "dismissed", false)) {
            state = NOTICE_DONE;
        } else if (main_menu_is_shown() && g_app_state != APP_STATE_VIDEO) {
            popup_create();
            shown_at = now;
            state = NOTICE_POPUP;
        } else if (g_app_state == APP_STATE_VIDEO && g_setting.osd.is_visible) {
            osd_line_show();
            shown_at = now;
            state = NOTICE_OSD;
        } else {
            state = NOTICE_DONE;
        }
        break;

    case NOTICE_POPUP:
        // Leaving the menu (into video, sleep, ...) also closes it.
        if (!popup || !main_menu_is_shown() || g_app_state == APP_STATE_VIDEO ||
            now - shown_at >= FW_NOTICE_MS) {
            popup_destroy();
            state = NOTICE_DONE;
        }
        break;

    case NOTICE_OSD:
        if (g_app_state != APP_STATE_VIDEO || now - shown_at >= FW_NOTICE_MS) {
            osd_line_hide();
            state = NOTICE_DONE;
        }
        break;

    case NOTICE_DONE:
        break;
    }
}

bool fw_notice_handle_key(fw_notice_key_t key) {
    bool handled = false;

    pthread_mutex_lock(&lvgl_mutex);
    if (state == NOTICE_POPUP && popup) {
        handled = true;
        switch (key) {
        case FW_NOTICE_KEY_UP:
        case FW_NOTICE_KEY_DOWN:
            popup_sel = !popup_sel;
            popup_apply_focus();
            break;
        case FW_NOTICE_KEY_CLICK:
            if (popup_sel == 1)
                notice_dismiss_forever();
            popup_destroy();
            state = NOTICE_DONE;
            break;
        case FW_NOTICE_KEY_BACK:
            popup_destroy();
            state = NOTICE_DONE;
            break;
        }
    }
    pthread_mutex_unlock(&lvgl_mutex);
    return handled;
}

#else

// Not part of this line: keep the translation unit non-empty.
typedef int fw_notice_not_built_t;

#endif // HDZ_FW_NOTICE
