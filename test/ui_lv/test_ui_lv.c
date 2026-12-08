// The OSD and status bar are refreshed on every main-loop pass. In LVGL 8.3,
// lv_img_set_src(), lv_label_set_text(), lv_obj_clear_flag(HIDDEN) and the
// style setters invalidate the object even when nothing changes, and an image
// redraw re-reads its BMP from flash (image cache is off). The ui_lv helpers
// must call into LVGL only on a real change.

#include <stdio.h>
#include <string.h>

#include <lvgl/lvgl.h>

#include "ui/ui_lv.h"

// ---- LVGL stubs: one fake object that is an image, a label and has flags/styles

static const void *cur_src;
static char cur_path[128];
static char cur_text[128];
static bool hidden;
static bool has_local_color;
static lv_color_t local_color;
static int set_src_calls, set_text_calls, clear_flag_calls, set_color_calls;

lv_img_src_t lv_img_src_get_type(const void *src) {
    const uint8_t *u8 = src;
    if (src == NULL)
        return LV_IMG_SRC_UNKNOWN;
    if (u8[0] >= 0x20 && u8[0] <= 0x7F)
        return LV_IMG_SRC_FILE;
    return LV_IMG_SRC_VARIABLE;
}

const void *lv_img_get_src(lv_obj_t *obj) { return cur_src; }

void lv_img_set_src(lv_obj_t *obj, const void *src) {
    set_src_calls++;
    if (lv_img_src_get_type(src) == LV_IMG_SRC_FILE) {
        snprintf(cur_path, sizeof cur_path, "%s", (const char *)src);
        cur_src = cur_path; // LVGL keeps its own copy of the string
    } else {
        cur_src = src;
    }
}

char *lv_label_get_text(const lv_obj_t *obj) { return cur_text; }

void lv_label_set_text(lv_obj_t *obj, const char *text) {
    set_text_calls++;
    snprintf(cur_text, sizeof cur_text, "%s", text);
}

bool lv_obj_has_flag(const lv_obj_t *obj, lv_obj_flag_t f) { return (f & LV_OBJ_FLAG_HIDDEN) && hidden; }

void lv_obj_clear_flag(lv_obj_t *obj, lv_obj_flag_t f) {
    clear_flag_calls++;
    if (f & LV_OBJ_FLAG_HIDDEN)
        hidden = false;
}

lv_style_res_t lv_obj_get_local_style_prop(lv_obj_t *obj, lv_style_prop_t prop, lv_style_value_t *value,
                                           lv_style_selector_t selector) {
    if (prop != LV_STYLE_TEXT_COLOR || selector != 0 || !has_local_color)
        return LV_STYLE_RES_NOT_FOUND;
    value->color = local_color;
    return LV_STYLE_RES_FOUND;
}

void lv_obj_set_style_text_color(lv_obj_t *obj, lv_color_t value, lv_style_selector_t selector) {
    set_color_calls++;
    has_local_color = true;
    local_color = value;
}

// ----

static int failures;

static void check(int cond, const char *what) {
    if (!cond) {
        printf("FAIL %s\n", what);
        failures++;
    }
}

static void test_img_file(lv_obj_t *obj) {
    char path[64];

    cur_src = NULL;
    set_src_calls = 0;
    check(ui_img_set_file(obj, "/mnt/app/ant6.bmp") && set_src_calls == 1, "img file: first source is set");

    // Same path from a different buffer (callers rebuild it each pass) -> skip.
    snprintf(path, sizeof path, "/mnt/app/%s", "ant6.bmp");
    set_src_calls = 0;
    check(!ui_img_set_file(obj, path) && set_src_calls == 0, "img file: unchanged path is skipped");

    set_src_calls = 0;
    check(ui_img_set_file(obj, "/mnt/app/ant5.bmp") && set_src_calls == 1, "img file: changed path is set");
    check(strcmp(cur_path, "/mnt/app/ant5.bmp") == 0, "img file: changed path reaches LVGL");

    static const uint8_t img_data[4] = {0x04, 0, 0, 0};
    cur_src = img_data;
    set_src_calls = 0;
    check(ui_img_set_file(obj, "/mnt/app/ant5.bmp") && set_src_calls == 1, "img file: path replaces data source");

    set_src_calls = 0;
    check(!ui_img_set_file(NULL, "/mnt/app/ant5.bmp") && set_src_calls == 0, "img file: NULL object ignored");
}

static void test_img_data(lv_obj_t *obj) {
    static const uint8_t bat[4] = {0x04, 1, 0, 0};
    static const uint8_t low[4] = {0x04, 2, 0, 0};

    cur_src = NULL;
    set_src_calls = 0;
    ui_img_set_data(obj, bat);
    check(set_src_calls == 1 && cur_src == bat, "img data: first source is set");

    set_src_calls = 0;
    ui_img_set_data(obj, bat);
    check(set_src_calls == 0, "img data: unchanged source is skipped");

    set_src_calls = 0;
    ui_img_set_data(obj, low);
    check(set_src_calls == 1 && cur_src == low, "img data: changed source is set");

    set_src_calls = 0;
    ui_img_set_data(NULL, bat);
    check(set_src_calls == 0, "img data: NULL object ignored");
}

static void test_label(lv_obj_t *obj) {
    char buf[32];

    cur_text[0] = '\0';
    set_text_calls = 0;
    ui_label_set_text(obj, "1S 4.2V");
    check(set_text_calls == 1 && strcmp(cur_text, "1S 4.2V") == 0, "label: new text is set");

    snprintf(buf, sizeof buf, "1S %.1fV", 4.2);
    set_text_calls = 0;
    ui_label_set_text(obj, buf);
    check(set_text_calls == 0, "label: unchanged text is skipped");

    set_text_calls = 0;
    ui_label_set_text(obj, "1S 4.1V");
    check(set_text_calls == 1 && strcmp(cur_text, "1S 4.1V") == 0, "label: changed text is set");

    set_text_calls = 0;
    ui_label_set_text(NULL, "x");
    check(set_text_calls == 0, "label: NULL object ignored");
}

static void test_show(lv_obj_t *obj) {
    hidden = true;
    clear_flag_calls = 0;
    ui_obj_show(obj);
    check(clear_flag_calls == 1 && !hidden, "show: hidden object is shown");

    clear_flag_calls = 0;
    ui_obj_show(obj);
    check(clear_flag_calls == 0, "show: visible object is left alone");

    clear_flag_calls = 0;
    ui_obj_show(NULL);
    check(clear_flag_calls == 0, "show: NULL object ignored");
}

static void test_text_color(lv_obj_t *obj) {
    has_local_color = false;
    set_color_calls = 0;
    ui_obj_set_text_color(obj, lv_color_make(255, 0, 0));
    check(set_color_calls == 1, "color: no local color yet -> set");

    set_color_calls = 0;
    ui_obj_set_text_color(obj, lv_color_make(255, 0, 0));
    check(set_color_calls == 0, "color: unchanged color is skipped");

    set_color_calls = 0;
    ui_obj_set_text_color(obj, lv_color_make(255, 128, 0));
    check(set_color_calls == 1, "color: changed color is set");

    set_color_calls = 0;
    ui_obj_set_text_color(NULL, lv_color_make(255, 0, 0));
    check(set_color_calls == 0, "color: NULL object ignored");
}

int main(void) {
    lv_obj_t *obj = (lv_obj_t *)&cur_src; // never dereferenced by the stubs

    test_img_file(obj);
    test_img_data(obj);
    test_label(obj);
    test_show(obj);
    test_text_color(obj);

    if (failures)
        return 1;
    printf("PASS test_ui_lv\n");
    return 0;
}
