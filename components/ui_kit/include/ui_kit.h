// Shared building blocks for list-style app pages on the round screen:
// a title at the top (tappable to go back) and a centred, vertically
// scrolling column of pill-shaped rows below it.
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

#define UI_ROW_W 320
#define UI_ROW_H 58
#define UI_COL_ROW 0x1C1C1C
#define UI_COL_DIM 0x9E9E9E
#define UI_COL_FAINT 0x757575
#define UI_COL_GOOD 0x66BB6A
#define UI_COL_WARN 0xFFA726
#define UI_COL_BAD 0xEF5350

// A full-screen page on parent. back_cb != NULL makes the title "< title" and
// tappable. Returns the page; *list (if given) receives the scrolling column.
lv_obj_t *ui_page(lv_obj_t *parent, const char *title, lv_event_cb_t back_cb, lv_obj_t **list);

// A tappable row: "text ........ value". ui_row_value() returns the value label.
lv_obj_t *ui_row(lv_obj_t *list, const char *text, const char *value, lv_event_cb_t cb, void *user_data);
lv_obj_t *ui_row_value(lv_obj_t *row);
lv_obj_t *ui_row_text(lv_obj_t *row);

lv_obj_t *ui_text(lv_obj_t *list, const char *text, uint32_t color);           // centred, wrapping
lv_obj_t *ui_button(lv_obj_t *list, const char *text, uint32_t color, lv_event_cb_t cb, void *user_data);
lv_obj_t *ui_label(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t color);

// Zoom-then-tap keyboard typing into textarea (see ui_keyboard.c). It fills
// the lower part of the screen (y 134-394); put the text field above y 130.
// done runs when OK is tapped; it may delete the page the keyboard is on.
typedef void (*ui_keyboard_done_cb_t)(const char *text, void *user_data);
lv_obj_t *ui_keyboard_create(lv_obj_t *parent, lv_obj_t *textarea, ui_keyboard_done_cb_t done, void *user_data);
// A tap at a screen point, as if touched (for tests).
void ui_keyboard_tap(lv_obj_t *keyboard, int32_t x, int32_t y);

#ifdef __cplusplus
}
#endif
