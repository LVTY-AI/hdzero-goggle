#pragma once

#include <stdbool.h>

#include <lvgl/lvgl.h>

#ifdef __cplusplus
extern "C" {
#endif

// Change-only wrappers for LVGL setters used by code that runs on every
// main-loop pass (OSD, status bar). In LVGL 8.3 lv_img_set_src(),
// lv_label_set_text(), lv_obj_clear_flag(HIDDEN) and the style setters
// invalidate the object even when nothing changes; every redraw then re-reads
// BMP images from flash (image cache is off), keeping the CPU busy.

// Sets an image's source to a file path unless it already shows that path.
// Returns true if the source changed.
bool ui_img_set_file(lv_obj_t *obj, const char *path);

// Sets an image's source to in-memory image data (an lv_img_dsc_t) unless it
// already shows it.
void ui_img_set_data(lv_obj_t *obj, const void *src);

// Sets a label's text unless it already shows that text.
void ui_label_set_text(lv_obj_t *obj, const char *text);

// Clears LV_OBJ_FLAG_HIDDEN unless the object is already visible.
void ui_obj_show(lv_obj_t *obj);

// Sets the local text color of the main part (selector 0) unless it is
// already that color.
void ui_obj_set_text_color(lv_obj_t *obj, lv_color_t color);

#ifdef __cplusplus
}
#endif
