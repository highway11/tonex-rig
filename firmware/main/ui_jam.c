// The touchscreen in Jam mode: a tile for each of the ten footswitches, as they lie on the floor, and beside the two at
// the back the amps that play and what the expression pedals move.
#include <stdio.h>
#include <string.h>

#include "foot.h"
#include "ui_parts.h"

extern const lv_img_dsc_t FX_ICON[17];           // fx_icons.c

#define C_AMP  0xF25A48
#define C_NO   0x8E1B1B
#define TILE_W 190
#define TILE_H 132

static lv_obj_t *s_all, *s_chain, *s_look, *s_look_label, *s_keep, *s_board, *s_amp, *s_line, *s_bpm, *s_beat, *s_cpu, *s_exp[EXP_PEDALS], *s_bar[EXP_PEDALS];
static struct { lv_obj_t *box, *icon, *name, *state, *number; } s_tile[JAM_SWITCHES];
static lv_obj_t *s_edit_btn, *s_edit_label, *s_open[1 + EXP_PEDALS];     // while editing: the amps and the pedals
static bool s_edit, s_force;
static uint16_t s_amp_was;               // before the press that is held
static bool s_was_on;
static stage_jam_t s_was;
static char s_note[96];

uint32_t ui_fx_color(uint8_t cat)
{
    static const uint32_t C[16] = { C_AMP, 0x9AA5B1, 0x2EC4B6, 0xF5A524, 0x8B9DFF, 0x7ED957, 0xB46CFF, 0xD36CFF, 0xFF6FB5, 0x2FA8FF, 0x5B7CFF,
                                    0xD8B26E, 0x9EE7FF, 0xFF7A45, 0xFF5C8A, 0x5FD0E8 };
    return C[cat & 15];
}

static void show(lv_obj_t *o, bool on)
{
    if (on) lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

void jam_edit(bool on)
{
    s_edit = on;
    s_force = true;
}

static void on_edit(lv_event_t *e)
{
    (void)e;
    jam_edit(!s_edit);
}

static void on_open(lv_event_t *e)       // 0 = the amps, 1.. = a pedal
{
    if (DATA(e)) page_pedal(DATA(e) - 1);
    else page_amps();
}

static void on_look(lv_event_t *e)
{
    (void)e;
    stage_jam_look_set(!stage_jam_look());
    s_force = true;
}

static const char *sound_named(const char *name)
{
    const char *wrong = ui_name_error(stage_jam_sound_keep(name));
    if (!wrong) ui_close();              // the note says it is saved
    return wrong;
}

static void on_keep(lv_event_t *e)
{
    (void)e;
    char name[TONE_NAME_MAX];
    stage_jam_sound_name(name);
    if (name[0]) ui_ask("Save as a sound: its name", name, sound_named);
}

static void touched(lv_event_code_t c, int n)            // a tile, here or in the chain: pressed, or held
{
    static stage_jam_t v;
    stage_jam_view(&v);
    const uint8_t job = v.tile[n].job;
    if (c == LV_EVENT_PRESSED) {
        s_was_on = v.tile[n].on;
        s_amp_was = v.amp_id;
        stage_jam_press(n, true);
    } else if (job == SW_FAV) {
        if (v.tile[n].on != s_was_on) stage_jam_press(n, true);  // held: not meant to switch it
        page_switch(n);
    } else if (job == SW_AMP_DOWN || job == SW_AMP_UP) {
        if (s_amp_was && s_amp_was != v.amp_id) stage_jam_amp(s_amp_was);
        page_amps();
    }
}

static void on_tile(lv_event_t *e)
{
    const lv_event_code_t c = lv_event_get_code(e);
    if (s_edit && c == LV_EVENT_CLICKED) page_switch(DATA(e));
    else if (!s_edit && (c == LV_EVENT_PRESSED || c == LV_EVENT_LONG_PRESSED)) touched(c, DATA(e));
}

static void on_song(lv_event_t *e)
{
    (void)e;
    stage_jam(-1);
}

static void open_boards(lv_event_t *e)
{
    (void)e;
    page_boards();
}

static void draw_tile(int i, const stage_jam_t *v)
{
    static const char *const JOB[SW_JOBS] = { "", "", "Amp down", "Amp up", "Tap", "Tuner" };
    const uint8_t job = v->tile[i].job;
    const bool amp = job == SW_AMP_UP || job == SW_AMP_DOWN, fav = job == SW_FAV, on = v->tile[i].on, no = v->tile[i].no;
    const uint32_t hue = ui_fx_color(amp ? 0 : v->tile[i].cat), ink = no ? C_TEXT : on ? 0 : C_TEXT;
    lv_obj_set_style_bg_color(s_tile[i].box, lv_color_hex(no ? C_NO : on ? hue : job ? C_OFF : C_DIM), 0);
    lv_obj_set_style_img_recolor(s_tile[i].icon, lv_color_hex(no ? C_TEXT : on ? 0 : hue), 0);
    lv_img_set_src(s_tile[i].icon, &FX_ICON[amp ? 0 : v->tile[i].cat & 15]);
    show(s_tile[i].icon, fav || amp);
    lv_obj_set_style_text_color(s_tile[i].name, lv_color_hex(ink), 0);
    lv_obj_set_style_text_color(s_tile[i].state, lv_color_hex(no || on ? ink : C_SOFT), 0);
    lv_obj_set_style_text_color(s_tile[i].number, lv_color_hex(no || on ? ink : C_SOFT), 0);
    lv_label_set_text(s_tile[i].name, v->tile[i].name[0] ? v->tile[i].name : JOB[job]);
    lv_obj_set_style_border_width(s_tile[i].box, s_edit ? 3 : 0, 0);
    lv_obj_set_style_pad_all(s_tile[i].box, s_edit ? 7 : 10, 0);         // the border counts too
    lv_label_set_text(s_tile[i].state, no ? "CPU full" : fav ? v->tile[i].changed ? on ? "ON *" : "*" : on ? "ON" : "" : job == SW_AMP_UP ? LV_SYMBOL_RIGHT : job == SW_AMP_DOWN ? LV_SYMBOL_LEFT : "");
}

void jam_refresh(const stage_view_t *stage)
{
    static stage_jam_t v;
    stage_jam_view(&v);
    v.on = v.on && !foot_learning();             // the stage view says which switch to press
    if (v.on == lv_obj_has_flag(s_all, LV_OBJ_FLAG_HIDDEN)) show(s_all, v.on);
    if (!v.on) {
        s_was.on = false;
        return;
    }
    const bool all = !s_was.on || s_force;
    s_force = false;
    const char *note = !board_switches_ok() ? "Footswitch board not found" : stage->note[0] || !s_edit ? stage->note : "Tap a switch to change it";
    if (all) {
        lv_label_set_text(s_edit_label, s_edit ? "Done" : "Edit");
        lv_obj_set_style_bg_color(s_edit_btn, lv_color_hex(s_edit ? C_WAIT : C_OFF), 0);
        for (int i = 0; i <= EXP_PEDALS; i++) show(s_open[i], s_edit);
        lv_label_set_text(s_look_label, stage_jam_look() ? "Tiles" : "Chain");
        show(s_look, !s_edit);
        show(s_chain, stage_jam_look() && !s_edit);      // it covers the tiles, which edit the switches as they lie on the floor
    }
    if (stage_jam_look() && !s_edit) jam_chain_refresh(&v, note, all);
    if (all || strcmp(v.board, s_was.board) != 0) lv_label_set_text(s_board, v.board);
    if (all || strcmp(v.amp, s_was.amp) != 0 || v.wait != s_was.wait) {
        const lv_coord_t w = lv_txt_get_width(v.amp, strlen(v.amp), &lv_font_montserrat_48, 0, LV_TEXT_FLAG_NONE);
        lv_obj_set_style_text_font(s_amp, w > 376 ? &lv_font_montserrat_28 : &lv_font_montserrat_48, 0);
        lv_obj_set_style_pad_top(s_amp, w > 376 ? 12 : 0, 0);
        lv_obj_set_style_text_color(s_amp, lv_color_hex(v.wait ? C_WAIT : C_TEXT), 0);
        lv_label_set_text(s_amp, v.amp);
    }
    if (all || strcmp(note, s_note) != 0 || v.wait != s_was.wait || v.amp_at != s_was.amp_at || v.amps != s_was.amps || v.amp_changed != s_was.amp_changed) {
        strcpy(s_note, note);
        lv_obj_set_height(s_line, s_note[0] && !s_edit ? 78 : 24);       // a message takes the place of the pedals
        for (int i = 0; i < EXP_PEDALS; i++) {
            show(s_exp[i], !s_note[0] && !s_edit);
            show(s_bar[i], !s_note[0] && !s_edit && v.exp[i].name[0]);
        }
        lv_obj_set_style_text_color(s_line, lv_color_hex(s_note[0] ? C_WAIT : C_SOFT), 0);
        if (s_note[0]) lv_label_set_text(s_line, s_note);
        else if (v.wait) lv_label_set_text(s_line, "Loading...");
        else if (v.amps) lv_label_set_text_fmt(s_line, "Amp preset %d of %d%s", v.amp_at, v.amps, v.amp_changed ? ", changed *" : "");
        else lv_label_set_text(s_line, "The song's amps: no presets yet");
    }
    if (all || v.bpm_x10 != s_was.bpm_x10) lv_label_set_text_fmt(s_bpm, "%d BPM", (v.bpm_x10 + 5) / 10);
    if (all || v.beat != s_was.beat) lv_obj_set_style_bg_color(s_beat, lv_color_hex(v.beat ? C_WAIT : C_OFF), 0);
    if (all || v.cpu != s_was.cpu) {
        lv_label_set_text_fmt(s_cpu, "CPU %d%%", v.cpu);
        lv_obj_set_style_text_color(s_cpu, lv_color_hex(v.cpu >= JAM_CPU_MOST ? 0xFF6B5E : v.cpu >= 85 ? C_WAIT : C_SOFT), 0);
    }
    for (int i = 0; i < EXP_PEDALS; i++) {
        if (!all && memcmp(&v.exp[i], &s_was.exp[i], sizeof(v.exp[i])) == 0) continue;
        lv_label_set_text_fmt(s_exp[i], "%c  %s", 'A' + i, v.exp[i].name[0] ? v.exp[i].name : "-");
        show(s_bar[i], v.exp[i].name[0] && !s_note[0] && !s_edit);
        lv_bar_set_value(s_bar[i], v.exp[i].at < 0 ? 0 : v.exp[i].at, LV_ANIM_OFF);
    }
    for (int i = 0; i < JAM_SWITCHES; i++) if (all || memcmp(&v.tile[i], &s_was.tile[i], sizeof(v.tile[i])) != 0) draw_tile(i, &v);
    s_was = v;
}

static lv_obj_t *plain(lv_obj_t *parent, int x, int y, int w, int h, uint32_t color)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_set_size(o, w, h);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_radius(o, 0, 0);
    lv_obj_set_style_pad_all(o, 0, 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

void jam_build_view(lv_event_cb_t on_menu)
{
    lv_obj_t *p = s_all = plain(lv_scr_act(), 0, 0, LCD_W, LCD_H, 0);
    lv_obj_add_flag(p, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_size(ui_button(p, LV_SYMBOL_LIST "  Menu", LV_ALIGN_TOP_LEFT, 8, 6, on_menu, 0, NULL), 102, 48);
    lv_obj_t *b = ui_button(p, "", LV_ALIGN_TOP_LEFT, 116, 6, open_boards, 0, NULL);
    lv_obj_set_size(b, 184, 48);
    lv_obj_del(lv_obj_get_child(b, 0));
    s_board = ui_label(b, &lv_font_montserrat_28, C_TEXT, LV_ALIGN_LEFT_MID, 0, 0, 130);
    lv_obj_set_height(s_board, 32);
    lv_label_set_text(ui_label(b, &lv_font_montserrat_20, C_SOFT, LV_ALIGN_RIGHT_MID, 0, 0, 0), LV_SYMBOL_DOWN);
    s_beat = plain(p, 305, 13, 14, 14, C_OFF);
    lv_obj_set_style_radius(s_beat, LV_RADIUS_CIRCLE, 0);
    s_bpm = ui_label(p, &lv_font_montserrat_20, C_SOFT, LV_ALIGN_TOP_LEFT, 323, 8, 0);
    s_cpu = ui_label(p, &lv_font_montserrat_20, C_SOFT, LV_ALIGN_TOP_LEFT, 323, 32, 0);
    lv_obj_set_size(ui_button(p, "Song mode", LV_ALIGN_TOP_RIGHT, -8, 6, on_song, 0, NULL), 128, 48);
    s_keep = ui_button(p, LV_SYMBOL_SAVE " Save", LV_ALIGN_TOP_RIGHT, -142, 6, on_keep, 0, NULL);
    lv_obj_set_size(s_keep, 88, 48);
    s_edit_btn = ui_button(p, "", LV_ALIGN_TOP_RIGHT, -236, 6, on_edit, 0, &s_edit_label);
    lv_obj_set_size(s_edit_btn, 66, 48);
    s_look = ui_button(p, "", LV_ALIGN_TOP_RIGHT, -308, 6, on_look, 0, &s_look_label);
    lv_obj_set_size(s_look, 70, 48);

    s_amp = ui_label(p, &lv_font_montserrat_48, C_TEXT, LV_ALIGN_TOP_LEFT, 12, 62, 380);
    lv_obj_set_height(s_amp, 54);
    s_line = ui_label(p, &lv_font_montserrat_20, C_SOFT, LV_ALIGN_TOP_LEFT, 12, 116, 380);
    lv_obj_set_height(s_line, 24);
    for (int i = 0; i < EXP_PEDALS; i++) {
        s_exp[i] = ui_label(p, &lv_font_montserrat_20, C_SOFT, LV_ALIGN_TOP_LEFT, 12, 144 + 26 * i, 262);
        lv_obj_set_height(s_exp[i], 24);
        s_bar[i] = lv_bar_create(p);
        lv_obj_set_size(s_bar[i], 110, 10);
        lv_obj_set_pos(s_bar[i], 282, 151 + 26 * i);
        lv_bar_set_range(s_bar[i], 0, 127);
        lv_obj_set_style_bg_color(s_bar[i], lv_color_hex(C_OFF), 0);
        lv_obj_set_style_bg_opa(s_bar[i], LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(s_bar[i], lv_color_hex(C_FX), LV_PART_INDICATOR);
    }
    for (int i = 0; i <= EXP_PEDALS; i++) {
        static const char *const NAME[] = { "Amps", "Pedal A", "Pedal B" };
        s_open[i] = ui_button(p, NAME[i], LV_ALIGN_TOP_LEFT, 8 + 130 * i, 144, on_open, i, NULL);
        lv_obj_set_size(s_open[i], 122, 50);
        lv_obj_set_style_border_color(s_open[i], lv_color_hex(C_WAIT), 0);
        lv_obj_set_style_border_width(s_open[i], 3, 0);
    }
    for (int i = 0; i < JAM_SWITCHES; i++) {
        static const uint8_t COL[JAM_SWITCHES] = { 0, 1, 2, 0, 1, 2, 3, 3, 2, 3 }, ROW[JAM_SWITCHES] = { 1, 1, 1, 2, 2, 2, 1, 2, 0, 0 };
        lv_obj_t *t = s_tile[i].box = plain(p, 8 + 198 * COL[i], 62 + 139 * ROW[i], TILE_W, TILE_H, C_OFF);
        lv_obj_set_style_radius(t, 8, 0);
        lv_obj_set_style_pad_all(t, 10, 0);
        lv_obj_set_style_border_color(t, lv_color_hex(C_WAIT), 0);
        lv_obj_add_event_cb(t, on_tile, LV_EVENT_ALL, (void *)(intptr_t)i);
        s_tile[i].icon = lv_img_create(t);
        lv_img_set_src(s_tile[i].icon, &FX_ICON[0]);
        lv_obj_set_style_img_recolor_opa(s_tile[i].icon, LV_OPA_COVER, 0);
        s_tile[i].state = ui_label(t, &lv_font_montserrat_20, C_SOFT, LV_ALIGN_TOP_RIGHT, 0, 8, 0);
        s_tile[i].number = ui_label(t, &lv_font_montserrat_28, C_SOFT, LV_ALIGN_TOP_MID, 0, 6, 0);
        lv_label_set_text_fmt(s_tile[i].number, "%d", JAM_NUMBER[i]);
        s_tile[i].name = ui_label(t, &lv_font_montserrat_28, C_TEXT, LV_ALIGN_BOTTOM_LEFT, 0, 4, TILE_W - 16);
        lv_obj_set_style_text_line_space(s_tile[i].name, -4, 0);
        lv_obj_set_height(s_tile[i].name, 62);
    }
    s_chain = jam_chain_build(p, touched);
}
