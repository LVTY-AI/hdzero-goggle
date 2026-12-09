#include "page_portal.h"

#include <stdio.h>
#include <string.h>

#include <log/log.h>

#include "../conf/ui.h"

#include "core/portal_pin.h"
#include "core/settings.h"
#include "lang/language.h"
#include "ui/page_common.h"
#include "ui/page_wifi.h"
#include "ui/ui_keyboard.h"
#include "ui/ui_style.h"

/* Selectable rows. ROW_BACK must stay last: the menu exits on a click there. */
enum { ROW_PIN = 0, ROW_BACK, ROW_COUNT };

static lv_coord_t col_dsc[] = {UI_WIFI_COLS};
static lv_coord_t row_dsc[] = {UI_WIFI_ROWS};

static struct {
    lv_obj_t *pin_input;
    lv_obj_t *pin_status;
    lv_obj_t *note;
} page_portal;

static char INVALID_PIN_STR[64];

static void page_portal_mask(void) {
    ui_mask_text(page_portal.pin_input, strlen(g_setting.portal.pin));
}

/* Mirrors the WiFi page's stream note: where to open the portal, or why it isn't running. */
static void page_portal_update_note(void) {
    static char buf[512];
    char usage[128];
    snprintf(usage, sizeof(usage), "%s.", _lang("PIN protects recording management"));

    if (!g_setting.wifi.enable) {
        snprintf(buf, sizeof(buf), "%s.\n%s",
                 _lang("Portal needs WiFi, enable it on the WiFi page"),
                 usage);
    } else {
        char address[WIFI_NETWORK_MAX];
        page_wifi_get_address(address, sizeof(address));
        snprintf(buf, sizeof(buf), "%s:\n    1. %s: %s\n    2. %s:\n        http://%s/\n%s",
                 _lang("Portal"),
                 _lang("Connect to WiFi network"),
                 g_setting.wifi.ssid[g_setting.wifi.mode],
                 _lang("Open in a web browser"),
                 address, usage);
    }
    lv_label_set_text(page_portal.note, buf);
}

static lv_obj_t *page_portal_create(lv_obj_t *parent, panel_arr_t *arr) {
    snprintf(INVALID_PIN_STR, sizeof(INVALID_PIN_STR), "#FF0000 %s#", _lang("Invalid PIN"));

    char buf[256];
    lv_obj_t *page = lv_menu_page_create(parent, NULL);
    lv_obj_clear_flag(page, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(page, UI_PAGE_VIEW_SIZE);
    lv_obj_add_style(page, &style_subpage, LV_PART_MAIN);

    lv_obj_t *section = lv_menu_section_create(page);
    lv_obj_add_style(section, &style_submenu, LV_PART_MAIN);
    lv_obj_set_size(section, UI_PAGE_VIEW_SIZE);

    snprintf(buf, sizeof(buf), "%s:", _lang("Portal"));
    create_text(NULL, section, false, buf, LV_MENU_ITEM_BUILDER_VARIANT_2);

    lv_obj_t *cont = lv_obj_create(section);
    lv_obj_set_size(cont, UI_PAGE_VIEW_SIZE);
    lv_obj_set_pos(cont, 0, 0);
    lv_obj_set_layout(cont, LV_LAYOUT_GRID);
    lv_obj_clear_flag(cont, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_style(cont, &style_context, LV_PART_MAIN);
    lv_obj_set_style_grid_column_dsc_array(cont, col_dsc, 0);
    lv_obj_set_style_grid_row_dsc_array(cont, row_dsc, 0);

    create_select_item(arr, cont);

    create_label_item(cont, _lang("PIN"), 1, ROW_PIN, 1);
    page_portal.pin_input = create_label_item(cont, "", 2, ROW_PIN, 2);
    page_portal.pin_status = create_label_item(cont, "", 4, ROW_PIN, 2);
    page_portal_mask();

    snprintf(buf, sizeof(buf), "< %s", _lang("Back"));
    create_label_item(cont, buf, 1, ROW_BACK, 1);

    page_portal.note = lv_label_create(cont);
    lv_obj_set_style_text_font(page_portal.note, UI_PAGE_LABEL_FONT, 0);
    lv_obj_set_style_text_align(page_portal.note, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_set_style_text_color(page_portal.note, lv_color_hex(TEXT_COLOR_DEFAULT), 0);
    lv_obj_set_style_pad_top(page_portal.note, UI_PAGE_TEXT_PAD, 0);
    lv_label_set_long_mode(page_portal.note, LV_LABEL_LONG_WRAP);
    lv_obj_set_grid_cell(page_portal.note, LV_GRID_ALIGN_START, 1, 4, LV_GRID_ALIGN_START, ROW_BACK + 1, 2);
    page_portal_update_note();

    return page;
}

static void page_portal_close_keyboard(void) {
    keyboard_close();
    pp_portal.p_arr.max = ROW_COUNT; // restore row navigation
}

static void page_portal_exit(void) {
    page_portal_close_keyboard();
    lv_label_set_text(page_portal.pin_status, "");
    page_portal_mask();
}

static void page_portal_on_roller(uint8_t key) {
    if (keyboard_active())
        keyboard_scroll(key);
}

static void page_portal_on_click(uint8_t key, int sel) {
    if (sel != ROW_PIN)
        return;
    if (keyboard_active()) {
        keyboard_press();
        return;
    }
    lv_label_set_text(page_portal.pin_status, "");
    keyboard_set_text(g_setting.portal.pin);
    keyboard_open();
    pp_portal.p_arr.max = 0; // roller drives the keyboard, click can't hit Back
}

/* Short press confirms the keyboard; long press clears its text (as on the WiFi page). */
static void page_portal_on_right_button(bool is_short) {
    if (!keyboard_active())
        return;
    if (!is_short) {
        keyboard_clear_text();
        return;
    }

    char text[PORTAL_PIN_MAX * 2 + 2];
    if (keyboard_get_text(text, sizeof(text)) > 0) {
        if (!portal_pin_valid(text)) {
            lv_label_set_text(page_portal.pin_status, INVALID_PIN_STR);
        } else if (!portal_pin_save(SETTING_INI, text)) {
            LOGE("portal: saving PIN failed");
            lv_label_set_text(page_portal.pin_status, INVALID_PIN_STR);
        } else {
            memcpy(g_setting.portal.pin, text, strlen(text) + 1);
            lv_label_set_text(page_portal.pin_status, "");
        }
    }
    page_portal_mask();
    page_portal_close_keyboard();
}

page_pack_t pp_portal = {
    .p_arr = {
        .cur = 0,
        .max = ROW_COUNT,
    },
    .name = "Portal",
    .create = page_portal_create,
    .enter = page_portal_update_note,
    .exit = page_portal_exit,
    .on_created = NULL,
    .on_update = NULL,
    .on_roller = page_portal_on_roller,
    .on_click = page_portal_on_click,
    .on_right_button = page_portal_on_right_button,
};
