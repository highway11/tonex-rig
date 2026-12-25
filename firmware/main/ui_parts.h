// Shared by ui.c (stage view and lists) and ui_pages.c (sliders and tuner).
#pragma once

#include "board.h"
#include "lvgl.h"
#include "stage.h"

#define C_OFF    0x2A3038
#define C_DIM    0x15181C
#define C_PLAY   0x1F8A4C
#define C_FX     0x1F6FB2
#define C_WAIT   0xC77800
#define C_TEXT   0xFFFFFF
#define C_SOFT   0xB8C0CA
#define C_FAINT  0x6A737D

#define DATA(e) ((int)(intptr_t)lv_event_get_user_data(e))

lv_obj_t *ui_label(lv_obj_t *parent, const lv_font_t *font, uint32_t color, lv_align_t align, int x, int y, int w);
lv_obj_t *ui_button(lv_obj_t *parent, const char *text, lv_align_t align, int x, int y, lv_event_cb_t cb, int data,
                    lv_obj_t **text_obj);

// One panel at a time covers the stage view. Opening one closes the last.
lv_obj_t *ui_panel(const char *title);           // empty
void ui_list(const char *title);                 // with a list for ui_item and ui_heading
void ui_close(void);
lv_obj_t *ui_open(void);                         // the panel showing now, or NULL
void ui_heading(const char *text);
lv_obj_t *ui_item(const char *text, bool marked, lv_event_cb_t cb, int data);

// ui_pages.c
void page_part(void);                            // the sounds in the part playing, to adjust
void page_block(int block);                      // one of them
void page_master(void);
void page_wifi(void);
void page_pedals(void);                          // a test: what the expression pedals send
void pages_refresh(const stage_view_t *v);       // every screen refresh

// ui_jam.c: the screen in Jam mode, over the stage view and under the panels
void jam_build_view(lv_event_cb_t on_menu);
void jam_refresh(const stage_view_t *v);         // every screen refresh
uint32_t ui_fx_color(uint8_t cat);               // of an effect's category; 0 = an amp
