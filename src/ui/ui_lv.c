#include "ui/ui_lv.h"

#include <string.h>

bool ui_img_set_file(lv_obj_t *obj, const char *path) {
    if (obj == NULL)
        return false;
    const void *cur = lv_img_get_src(obj);
    if (cur != NULL && lv_img_src_get_type(cur) == LV_IMG_SRC_FILE && strcmp((const char *)cur, path) == 0)
        return false;
    lv_img_set_src(obj, path);
    return true;
}

void ui_img_set_data(lv_obj_t *obj, const void *src) {
    if (obj == NULL || lv_img_get_src(obj) == src)
        return;
    lv_img_set_src(obj, src);
}

void ui_label_set_text(lv_obj_t *obj, const char *text) {
    if (obj == NULL)
        return;
    const char *cur = lv_label_get_text(obj);
    if (cur != NULL && strcmp(cur, text) == 0)
        return;
    lv_label_set_text(obj, text);
}

void ui_obj_show(lv_obj_t *obj) {
    if (obj == NULL || !lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN))
        return;
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

void ui_obj_set_text_color(lv_obj_t *obj, lv_color_t color) {
    if (obj == NULL)
        return;
    lv_style_value_t cur;
    if (lv_obj_get_local_style_prop(obj, LV_STYLE_TEXT_COLOR, &cur, 0) == LV_STYLE_RES_FOUND &&
        lv_color_to32(cur.color) == lv_color_to32(color))
        return;
    lv_obj_set_style_text_color(obj, color, 0);
}
