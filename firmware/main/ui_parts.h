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

// Asks for a name with a keyboard on the screen. `then` gets it, and opens what comes next; or returns what is wrong
// with it, to show there while the keyboard stays.
void ui_ask(const char *title, const char *name, const char *(*then)(const char *name));
const char *ui_name_error(esp_err_t err);        // for `then`: NULL = none
// A row with a name, a slider for 0-127 and its value. cb gets LV_EVENT_VALUE_CHANGED
lv_obj_t *ui_slider(lv_obj_t *parent, int y, const char *name, int value, uint32_t color, lv_event_cb_t cb, int data, lv_obj_t **value_obj);

// An effect's page: a header in the colour of its category (0 = an amp) with its icon, the title, w wide, and `kind` below it.
// Then its ON / OFF button, whose data is the new state. And that colour on an item of a list.
lv_obj_t *ui_effect_panel(const char *title, const char *kind, uint8_t cat, int w, lv_obj_t **kind_obj);
void ui_effect_say(lv_obj_t *kind_obj, uint32_t color, const char *kind, const char *note);       // the note, while there is one
void ui_on_off(lv_obj_t *panel, bool on, uint32_t color, lv_event_cb_t cb);
void ui_item_color(lv_obj_t *item, uint32_t color);

// ui_ctl.c: every control of a block of `st` (rig_ctl.h) as bars, under an effect panel's header and above its buttons. `set` gets
// each change, when ui_controls_state has it already. who: the page of controls stays open while this is the same. fav: not
// what a favourite can't have. tempo: what is said instead of its first setting, which the song's tempo sets; NULL = the player.
void ui_controls(lv_obj_t *panel, const orl_state_t *st, int block, uint32_t who, bool fav, const char *tempo, uint32_t color, void (*set)(int field, uint8_t value));
const orl_state_t *ui_controls_state(void);

// ui_pages.c
void page_part(void);                            // the sounds in the part playing, to adjust
void page_block(int block);                      // one of them
void page_master(void);
void page_input(void);                           // the guitar's level into every sound
void page_wifi(void);
void page_pedals(void);                          // a test: what the expression pedals send
void pages_refresh(const stage_view_t *v);       // every screen refresh

// ui_exp.c: what the expression pedals move and where they are, over a square of the stage view that does nothing
void exp_build(lv_obj_t *parent, int w, int h);
void exp_refresh(lv_obj_t *const box[SONG_BUTTONS], bool show);  // every screen refresh

// ui_jam.c: the screen in Jam mode, over the stage view and under the panels
void jam_build_view(lv_event_cb_t on_menu);
void jam_refresh(const stage_view_t *v);         // every screen refresh
void jam_edit(bool on);                          // tiles and the rest open what changes them
// ui_jam_chain.c: the chain instead of the tiles. press: as a tile does with LV_EVENT_PRESSED and LV_EVENT_LONG_PRESSED
lv_obj_t *jam_chain_build(lv_obj_t *parent, void (*press)(lv_event_code_t code, int sw));
void jam_chain_refresh(const stage_jam_t *v, const char *note, bool all);
bool jam_chain_find(int sw, int block, lv_point_t *p);
uint32_t ui_fx_color(uint8_t cat);               // of an effect's category; 0 = an amp

// ui_jam_edit.c: its pages, to change the board, its favourites and the amps
void page_switch(int n);                         // the effect on a switch, or else what the switch does
void page_job(int n);                            // what it does
void page_amps(void);
void page_amp(int block);                        // one of the amps, cabs, gate and EQs, or TWEAK_MIX: the blend
void page_pedal(int n);
void page_boards(void);
void jam_edit_refresh(const stage_view_t *v);    // every screen refresh
