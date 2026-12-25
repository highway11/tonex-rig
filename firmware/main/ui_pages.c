// Pages with sliders: the settings of the part being played, the master volume and EQ. And the tuner.
#include <stdio.h>
#include <string.h>

#include "crash.h"
#include "esp_timer.h"
#include "net.h"
#include "orl_session.h"
#include "ui_parts.h"

static enum { NO_PAGE, PART, BLOCK, MASTER, WIFI, PEDALS, SWAP } s_page;
static lv_obj_t *s_on;                   // the panel s_page belongs to
static int s_block;
static bool s_unsaved;                   // what the open page shows
static uint32_t s_where;
static lv_obj_t *s_volume, *s_value[MASTER_BANDS + 1], *s_info;

#define VOLUME MASTER_BANDS              // row number of the volume slider

static void opened(int page)
{
    stage_view_t v;
    stage_view(&v);
    s_page = page;
    s_on = ui_open();
    s_where = v.where;
    s_unsaved = v.unsaved;
    if (page != PEDALS) board_pedals_watch(PEDALS_PAGE, false);
}

// ---- a slider with its name and value

static void show_value(int row, int v)
{
    if (s_page == MASTER && row < MASTER_BANDS) {
        const float db = master_band_db((uint8_t)v);
        const int tenths = (int)(db * 10 + (db < 0 ? -0.5f : 0.5f));
        lv_label_set_text_fmt(s_value[row], "%s%d.%d dB", tenths < 0 ? "-" : tenths > 0 ? "+" : "", LV_ABS(tenths) / 10, LV_ABS(tenths) % 10);
    } else {
        lv_label_set_text_fmt(s_value[row], "%d%%", (v * 100 + 63) / 127);
    }
}

static lv_obj_t *slider(lv_obj_t *p, int y, const char *name, int row, int value, lv_event_cb_t cb)
{
    lv_label_set_text(ui_label(p, &lv_font_montserrat_28, C_TEXT, LV_ALIGN_TOP_LEFT, 20, y, 150), name);
    s_value[row] = ui_label(p, &lv_font_montserrat_28, C_SOFT, LV_ALIGN_TOP_RIGHT, -16, y, 0);
    lv_obj_t *s = lv_slider_create(p);
    lv_obj_set_size(s, 430, 18);
    lv_obj_set_pos(s, 196, y + 8);
    lv_obj_set_ext_click_area(s, 20);
    lv_obj_set_style_bg_color(s, lv_color_hex(C_OFF), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s, lv_color_hex(C_FX), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s, lv_color_hex(C_TEXT), LV_PART_KNOB);
    lv_obj_set_style_pad_all(s, 12, LV_PART_KNOB);
    lv_slider_set_range(s, 0, 127);
    lv_slider_set_value(s, value, LV_ANIM_OFF);
    lv_obj_add_event_cb(s, cb, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)row);
    show_value(row, value);
    return s;
}

// ---- keeping or undoing

static void reopen(void)
{
    if (s_page == BLOCK) page_block(s_block);
    else page_part();
}

static void on_keep(lv_event_t *e)
{
    stage_tweak_end(DATA(e));
    reopen();
}

static void keep_items(const stage_chain_t *c)
{
    char t[128];
    snprintf(t, sizeof(t), "Changes to %s in %s, not kept yet:", c->unsaved_part, c->unsaved_song);
    ui_heading(t);
    snprintf(t, sizeof(t), LV_SYMBOL_SAVE "  Keep for this part (%s)", c->unsaved_part);
    ui_item(t, false, on_keep, KEEP_PART);
    ui_item(LV_SYMBOL_SAVE "  Keep for the whole song", false, on_keep, KEEP_SONG);
    snprintf(t, sizeof(t), LV_SYMBOL_SAVE "  Keep everywhere: %s", c->unsaved_tone);
    ui_item(t, false, on_keep, KEEP_TONE);
    ui_item(LV_SYMBOL_CLOSE "  Undo", false, on_keep, KEEP_NOT);
}

// ---- the part

static void on_block(lv_event_t *e) { page_block(DATA(e)); }

static void on_reset(lv_event_t *e)
{
    (void)e;
    stage_part_reset();
    page_part();
}

static stage_chain_t s_chain;            // screen task only

void page_part(void)
{
    char t[96];
    stage_chain(&s_chain);
    snprintf(t, sizeof(t), "%s:  %s", s_chain.part, s_chain.count ? s_chain.tone : "no sound yet");
    ui_list(s_chain.part[0] ? t : "No song");
    opened(PART);
    if (s_chain.unsaved) keep_items(&s_chain);
    if (s_chain.elsewhere) return;       // one thing at a time
    if (s_chain.unsaved) ui_heading("Settings");
    for (int on = 1; on >= 0; on--) {    // what you hear comes first
        for (int i = 0; i < s_chain.count; i++) {
            const stage_fx_t *f = &s_chain.fx[i];
            if (f->on != on) continue;
            snprintf(t, sizeof(t), "%s%s", f->name, on ? "" : "   (off)");
            lv_obj_t *b = ui_item(t, false, on_block, f->block);
            if (!on) lv_obj_set_style_text_color(b, lv_color_hex(C_FAINT), 0);
        }
    }
    if (s_chain.own) {
        snprintf(t, sizeof(t), LV_SYMBOL_REFRESH "  Drop this part's own settings, back to %s", s_chain.tone);
        ui_item(t, false, on_reset, 0);
    }
}

static void on_param(lv_event_t *e)
{
    const int v = lv_slider_get_value(lv_event_get_target(e));
    show_value(DATA(e), v);
    stage_tweak(s_block, TWEAK_P0 + DATA(e), v);
}

static void on_switch(lv_event_t *e)
{
    stage_tweak(s_block, TWEAK_ON, DATA(e));
    page_block(s_block);
}

static void on_back(lv_event_t *e)
{
    (void)e;
    page_part();
}

void page_block(int block)
{
    stage_chain(&s_chain);
    const stage_fx_t *f = NULL;
    for (int i = 0; i < s_chain.count; i++) if (s_chain.fx[i].block == block) f = &s_chain.fx[i];
    if (!f || s_chain.elsewhere) {
        page_part();
        return;
    }
    s_block = block;
    lv_obj_t *p = ui_panel(f->name);
    opened(BLOCK);
    lv_obj_t *on = ui_button(p, f->on ? "ON" : "OFF", LV_ALIGN_TOP_RIGHT, -144, 6, on_switch, !f->on, NULL);
    lv_obj_set_style_bg_color(on, lv_color_hex(f->on ? C_FX : C_OFF), 0);
    int rows = 0;
    for (int i = 0; i < 4; i++) {
        const char *name = fx_param_name(f->cat, f->model, i);
        if (!name) continue;
        const int y = 96 + 70 * rows++;
        if (i == 0 && f->tempo) {
            lv_label_set_text(ui_label(p, &lv_font_montserrat_28, C_TEXT, LV_ALIGN_TOP_LEFT, 20, y, 150), name);
            lv_label_set_text(ui_label(p, &lv_font_montserrat_28, C_SOFT, LV_ALIGN_TOP_LEFT, 196, y, 0), "follows the song's tempo");
        } else {
            slider(p, y, name, i, f->p[i], on_param);
        }
    }
    if (!rows) lv_label_set_text(ui_label(p, &lv_font_montserrat_28, C_SOFT, LV_ALIGN_CENTER, 0, 0, 0), "Edit this one in OpenRig");

    ui_button(p, LV_SYMBOL_LEFT "  Part", LV_ALIGN_BOTTOM_LEFT, 12, -10, on_back, 0, NULL);
    static const char *const TEXT[] = { "This part", "Whole song", "Everywhere", "Undo" };
    if (s_chain.unsaved) {
        lv_label_set_text(ui_label(p, &lv_font_montserrat_20, C_SOFT, LV_ALIGN_BOTTOM_LEFT, 146, -28, 0), "Keep for:");
        for (int k = KEEP_PART; k <= KEEP_NOT; k++) {
            lv_obj_t *b = ui_button(p, TEXT[k], LV_ALIGN_BOTTOM_LEFT, 240 + k * 138, -10, on_keep, k, NULL);
            lv_obj_set_width(b, 132);
            lv_obj_set_style_bg_color(b, lv_color_hex(k == KEEP_NOT ? C_OFF : C_PLAY), 0);
            lv_obj_set_style_pad_hor(b, 4, 0);
        }
    }
}

// ---- master

static void on_master(lv_event_t *e)
{
    const int v = lv_slider_get_value(lv_event_get_target(e));
    show_value(DATA(e), v);
    if (DATA(e) == VOLUME) {
        orl_volume(v);
        return;
    }
    master_eq_t eq;
    bool fits, on;
    stage_master(&eq, &fits, &on);
    eq.ext[DATA(e) * 3 + 1] = (uint8_t)v;
    stage_master_set(&eq);
}

static void on_flat(lv_event_t *e)
{
    (void)e;
    master_eq_t eq;
    bool fits, on;
    stage_master(&eq, &fits, &on);
    master_eq_level(&eq);
    stage_master_set(&eq);
    page_master();
}

static void on_eq_on(lv_event_t *e)           // to hear it with and without, the settings kept
{
    (void)e;
    master_eq_t eq;
    bool fits, on;
    stage_master(&eq, &fits, &on);
    stage_master_on(!on);
    page_master();
}

// The gain of each band, named by its frequency. The rest (frequencies, widths, shapes, cuts) on the web page.
void page_master(void)
{
    master_eq_t eq;
    bool fits, on;
    char name[32];
    orl_status_t st;
    orl_get_status(&st);
    stage_master(&eq, &fits, &on);
    lv_obj_t *p = ui_panel("Volume and EQ for every song");
    opened(MASTER);
    s_volume = slider(p, 86, "Volume", VOLUME, st.params.volume, on_master);
    if (!st.params.known || !st.params.one_volume) {
        lv_obj_add_state(s_volume, LV_STATE_DISABLED);
        lv_obj_clear_flag(s_volume, LV_OBJ_FLAG_CLICKABLE);
        lv_label_set_text(s_value[VOLUME], "-");
    }
    for (int i = 0; i < MASTER_BANDS; i++) {
        const float hz = master_band_hz(eq.ext[i * 3]);
        if (hz < 1000) snprintf(name, sizeof(name), "%d Hz", (int)(hz + 0.5f));
        else snprintf(name, sizeof(name), "%d.%d kHz", (int)(hz / 100 + 0.5f) / 10, (int)(hz / 100 + 0.5f) % 10);
        slider(p, 140 + 54 * i, name, i, eq.ext[i * 3 + 1], on_master);
    }
    lv_obj_t *b = ui_button(p, on ? "EQ on" : "EQ off", LV_ALIGN_BOTTOM_LEFT, 12, -10, on_eq_on, 0, NULL);
    lv_obj_set_style_bg_color(b, lv_color_hex(on ? C_FX : C_OFF), 0);
    ui_button(p, "EQ flat", LV_ALIGN_BOTTOM_LEFT, 148, -10, on_flat, 0, NULL);
    s_info = ui_label(p, &lv_font_montserrat_20, C_SOFT, LV_ALIGN_BOTTOM_LEFT, 290, -18, 500);
    lv_label_set_text(s_info, !st.params.known ? "No pedal connected"
                            : !st.params.one_volume ? "Volume is set per preset in OpenRig: no master volume."
                            : !fits && orl_fw(st.ping.fw) >= ORL_FW_81 ? "No room in this part (no free block): the EQ can't reach it."
                            : !fits ? "No room in this part (no free block, or its own band EQ): the EQ can't reach it."
                            : !on ? "Off: every song plays without the EQ. The settings stay."
                            : "Volume is the pedal's knob. Frequencies, widths and cuts: on the web page.");
}

// ---- WiFi

static net_info_t s_net;

static void on_wifi(lv_event_t *e)
{
    switch (DATA(e)) {
    case 0: net_on(false); break;
    case 1: net_on(true); break;
    case 2: net_use_hotspot(true); break;
    case 3: net_use_hotspot(false); break;
    }
}

static void qr(lv_obj_t *p, int x, const char *title, const char *data)
{
    lv_label_set_text(ui_label(p, &lv_font_montserrat_20, C_SOFT, LV_ALIGN_TOP_LEFT, x, 84, 0), title);
    lv_obj_t *q = lv_qrcode_create(p, 190, lv_color_black(), lv_color_white());
    lv_qrcode_update(q, data, strlen(data));
    lv_obj_set_style_border_color(q, lv_color_white(), 0);
    lv_obj_set_style_border_width(q, 8, 0);
    lv_obj_align(q, LV_ALIGN_TOP_LEFT, x, 114);
}

void page_wifi(void)
{
    char t[300];
    net_get(&s_net);
    const net_info_t *n = &s_net;
    lv_obj_t *p = ui_panel("WiFi and web page");
    opened(WIFI);
    if (n->state == NET_OFF) {
        lv_obj_t *l = ui_label(p, &lv_font_montserrat_28, C_SOFT, LV_ALIGN_TOP_LEFT, 20, 110, 760);
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
        lv_label_set_text(l, crash_wifi_off() ? "WiFi is off: the controller crashed twice in a row,\nand WiFi could have been the reason.\n\n"
                                                "Turn it on to edit songs and setlists,\nmake a backup or update this controller."
                                              : "WiFi is off.\n\nTurn it on to edit songs and setlists,\nmake a backup or update this controller\n"
                                                "from a phone or a computer.");
        ui_button(p, "Turn on", LV_ALIGN_BOTTOM_LEFT, 12, -10, on_wifi, 1, NULL);
        return;
    }
    ui_button(p, "Turn off", LV_ALIGN_BOTTOM_LEFT, 12, -10, on_wifi, 0, NULL);
    if (n->state == NET_STARTING) {
        snprintf(t, sizeof(t), "Joining %s...", n->name);
        lv_label_set_text(ui_label(p, &lv_font_montserrat_28, C_SOFT, LV_ALIGN_TOP_LEFT, 20, 110, 760), n->name[0] ? t : "Starting...");
        return;
    }
    const bool hot = n->state == NET_HOTSPOT;
    int x = 20;
    if (hot) {
        snprintf(t, sizeof(t), "WIFI:T:WPA;S:%s;P:%s;;", n->name, n->pass);
        qr(p, x, "1. Join this WiFi", t);
        x += 240;
    }
    snprintf(t, sizeof(t), "http://%s/#%s", n->ip, n->code);
    qr(p, x, hot ? "2. Open the page" : "Open the page", t);
    x += 240;
    if (hot) snprintf(t, sizeof(t), "WiFi: %s\nPassword: %s\n\nPage: http://%s\nCode: %s", n->name, n->pass, n->ip, n->code);
    else snprintf(t, sizeof(t), "On the WiFi \"%s\"\n\nPage: http://tonex.local\nor http://%s\nCode: %s", n->name, n->ip, n->code);
    lv_obj_t *l = ui_label(p, &lv_font_montserrat_20, C_TEXT, LV_ALIGN_TOP_LEFT, x, 114, LCD_W - x - 10);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_label_set_text(l, t);
    if (hot && n->home[0]) {
        lv_obj_set_width(ui_button(p, "Use home WiFi", LV_ALIGN_BOTTOM_LEFT, 146, -10, on_wifi, 3, NULL), 180);
        if (n->home_failed) {
            snprintf(t, sizeof(t), "Could not join %s. Out of reach, or a wrong password?", n->home);
            lv_label_set_text(ui_label(p, &lv_font_montserrat_20, C_WAIT, LV_ALIGN_TOP_LEFT, 20, 354, 760), t);
        }
    } else if (!hot) {
        lv_obj_set_width(ui_button(p, "Use own hotspot", LV_ALIGN_BOTTOM_LEFT, 146, -10, on_wifi, 2, NULL), 180);
    }
}

// ---- expression pedals: a test of the wiring and the throw

#define P_TOP_MV 3300                    // the supply, so the bar's full width
#define P_POINTS 250                     // the curve: 20 ms each, 5 s

static struct { lv_obj_t *bar, *percent, *volts; lv_chart_series_t *line; int lo, hi; } s_ped[BOARD_PEDALS];
static lv_obj_t *s_curve, *s_ped_note;

static void pedals_forget(void) { for (int i = 0; i < BOARD_PEDALS; i++) s_ped[i].lo = P_TOP_MV * 2, s_ped[i].hi = 0; }

static void on_again(lv_event_t *e)
{
    (void)e;
    pedals_forget();
}

void page_pedals(void)
{
    static const uint32_t COLOR[BOARD_PEDALS] = { 0x33D17A, 0xB98CFF };
    lv_obj_t *p = ui_panel("Expression pedals: test");
    opened(PEDALS);
    pedals_forget();
    s_curve = lv_chart_create(p);
    lv_obj_set_size(s_curve, LCD_W - 40, 140);
    lv_obj_set_pos(s_curve, 20, 256);
    lv_obj_set_style_bg_color(s_curve, lv_color_hex(C_DIM), 0);
    lv_obj_set_style_border_width(s_curve, 0, 0);
    lv_obj_set_style_line_color(s_curve, lv_color_hex(C_OFF), LV_PART_MAIN);
    lv_obj_set_style_size(s_curve, 0, LV_PART_INDICATOR);       // a line without dots
    lv_obj_clear_flag(s_curve, LV_OBJ_FLAG_CLICKABLE);
    lv_chart_set_range(s_curve, LV_CHART_AXIS_PRIMARY_Y, 0, P_TOP_MV);
    lv_chart_set_point_count(s_curve, P_POINTS);
    for (int i = 0; i < BOARD_PEDALS; i++) {
        const int y = 84 + 84 * i;
        lv_label_set_text_fmt(ui_label(p, &lv_font_montserrat_28, COLOR[i], LV_ALIGN_TOP_LEFT, 20, y, 0), "Pedal %c", 'A' + i);
        s_ped[i].bar = lv_bar_create(p);
        lv_obj_set_size(s_ped[i].bar, 490, 28);
        lv_obj_set_pos(s_ped[i].bar, 160, y + 3);
        lv_obj_set_style_bg_color(s_ped[i].bar, lv_color_hex(C_OFF), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(s_ped[i].bar, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_bg_color(s_ped[i].bar, lv_color_hex(COLOR[i]), LV_PART_INDICATOR);
        lv_obj_set_style_radius(s_ped[i].bar, 4, LV_PART_MAIN);
        lv_obj_set_style_radius(s_ped[i].bar, 0, LV_PART_INDICATOR);
        lv_bar_set_range(s_ped[i].bar, 0, P_TOP_MV);
        s_ped[i].percent = ui_label(p, &lv_font_montserrat_28, C_TEXT, LV_ALIGN_TOP_RIGHT, -20, y, 0);
        s_ped[i].volts = ui_label(p, &lv_font_montserrat_20, C_SOFT, LV_ALIGN_TOP_LEFT, 160, y + 40, 0);
        s_ped[i].line = lv_chart_add_series(s_curve, lv_color_hex(COLOR[i]), LV_CHART_AXIS_PRIMARY_Y);
    }
    lv_obj_set_width(ui_button(p, LV_SYMBOL_REFRESH "  Start again", LV_ALIGN_BOTTOM_LEFT, 12, -10, on_again, 0, NULL), 170);
    s_ped_note = ui_label(p, &lv_font_montserrat_20, C_SOFT, LV_ALIGN_BOTTOM_LEFT, 200, -16, 0);
    board_pedals_watch(PEDALS_PAGE, true);
}

static void pedals_refresh(void)
{
    uint16_t mv[BOARD_PEDALS];
    const bool ok = board_pedals(mv);
    static const char *const NOTE[] = { "The ADS1115 doesn't answer. Switch off, then check\nVDD, GND, SCL and SDA, and that ADDR goes to GND.",
                                        "Move a pedal all the way both ways, slowly.\nAn unconnected input shows random numbers." };
    if (strcmp(lv_label_get_text(s_ped_note), NOTE[ok]) != 0) lv_label_set_text_static(s_ped_note, NOTE[ok]);
    for (int i = 0; i < BOARD_PEDALS; i++) {
        if (!ok) {
            lv_bar_set_value(s_ped[i].bar, 0, LV_ANIM_OFF);
            lv_label_set_text(s_ped[i].percent, "-");
            lv_label_set_text(s_ped[i].volts, "");
            continue;
        }
        const int v = mv[i], lo = s_ped[i].lo = LV_MIN(s_ped[i].lo, v), hi = s_ped[i].hi = LV_MAX(s_ped[i].hi, v);
        lv_bar_set_value(s_ped[i].bar, v, LV_ANIM_OFF);
        lv_chart_set_next_value(s_curve, s_ped[i].line, v);
        if (hi - lo < 200) lv_label_set_text(s_ped[i].percent, "-");      // not moved yet
        else lv_label_set_text_fmt(s_ped[i].percent, "%d%%", ((v - lo) * 100 + (hi - lo) / 2) / (hi - lo));
        lv_label_set_text_fmt(s_ped[i].volts, "%d.%02d V now      lowest %d.%02d V      highest %d.%02d V", v / 1000, v % 1000 / 10,
                              lo / 1000, lo % 1000 / 10, hi / 1000, hi % 1000 / 10);
    }
}

// ---- the effect swap test: a tile for each footswitch, as they lie on the floor

static struct { lv_obj_t *box, *name, *sub; } s_tile[SWAP_TILES];
static lv_obj_t *s_swap_cpu;
static stage_swap_t s_swap_was;

static uint32_t cat_color(uint8_t cat)
{
    static const uint32_t C[] = { 0x9AA5B1, 0x9AA5B1, 0x2EC4B6, 0xF5A524, 0x8B9DFF, 0x7ED957, 0xB46CFF, 0xD36CFF, 0xFF6FB5, 0x2FA8FF, 0x5B7CFF,
                                  0xD8B26E, 0x9EE7FF, 0xFF7A45, 0xFF5C8A, 0x5FD0E8 };
    return C[cat < sizeof(C) / sizeof(C[0]) ? cat : 0];
}

static void on_tile(lv_event_t *e) { stage_swap_press(DATA(e)); }

static void tiles_draw(const stage_swap_t *v)
{
    for (int i = 0; i < SWAP_TILES - 2; i++) {
        const bool on = v->tile[i].on, there = v->tile[i].block >= 0;
        lv_obj_set_style_bg_color(s_tile[i].box, lv_color_hex(on ? cat_color(v->tile[i].cat) : there ? C_OFF : C_DIM), 0);
        lv_obj_set_style_text_color(s_tile[i].name, lv_color_hex(on ? 0 : there ? C_TEXT : C_FAINT), 0);
        lv_obj_set_style_text_color(s_tile[i].sub, lv_color_hex(on ? 0 : C_SOFT), 0);
        lv_label_set_text(s_tile[i].name, v->tile[i].name);
        if (there) lv_label_set_text_fmt(s_tile[i].sub, "%s, block %d", on ? "ON" : "off", v->tile[i].block + 1);
        else lv_label_set_text(s_tile[i].sub, "not loaded");
    }
    lv_label_set_text(s_tile[8].name, "All off");       // not _static: LVGL writes dots into the text of a label with a width
    lv_label_set_text(s_tile[9].name, "Blocks");
    lv_label_set_text_fmt(s_tile[9].sub, "%d of %d shared", v->blocks, v->most);
}

void page_swap(void)
{
    if (!stage_swap_start()) {
        lv_obj_t *l = ui_label(ui_panel("Effect swaps: test"), &lv_font_montserrat_28, C_SOFT, LV_ALIGN_CENTER, 0, 0, 0);
        lv_label_set_text_static(l, "Play a song part first, then open this again.");
        return;
    }
    lv_obj_t *p = ui_panel("Effect swaps: test");
    opened(SWAP);
    for (int i = 0; i < SWAP_TILES; i++) {
        static const uint8_t COL[SWAP_TILES] = { 0, 1, 2, 0, 1, 2, 3, 3, 2, 3 }, ROW[SWAP_TILES] = { 1, 1, 1, 2, 2, 2, 1, 2, 0, 0 };
        lv_obj_t *b = s_tile[i].box = lv_obj_create(p);
        lv_obj_set_size(b, 190, 126);
        lv_obj_set_pos(b, 8 + 198 * COL[i], 76 + 134 * ROW[i]);
        lv_obj_set_style_bg_color(b, lv_color_hex(C_OFF), 0);
        lv_obj_set_style_border_width(b, 0, 0);
        lv_obj_set_style_radius(b, 6, 0);
        lv_obj_set_style_pad_all(b, 12, 0);
        lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(b, on_tile, LV_EVENT_PRESSED, (void *)(intptr_t)i);
        s_tile[i].name = ui_label(b, &lv_font_montserrat_28, C_TEXT, LV_ALIGN_TOP_LEFT, 0, 8, 170);
        lv_obj_set_height(s_tile[i].name, 34);
        s_tile[i].sub = ui_label(b, &lv_font_montserrat_20, C_SOFT, LV_ALIGN_BOTTOM_LEFT, 0, 0, 170);
    }
    lv_label_set_text_static(ui_label(p, &lv_font_montserrat_20, C_SOFT, LV_ALIGN_TOP_LEFT, 16, 82, 0),
                             "Your amps, gate and EQs only.\nHold a chord and press switches.");
    s_swap_cpu = ui_label(p, &lv_font_montserrat_28, C_TEXT, LV_ALIGN_TOP_LEFT, 16, 158, 0);
    stage_swap_view(&s_swap_was);
    tiles_draw(&s_swap_was);
}

static void swap_refresh(void)
{
    stage_swap_t v;
    orl_status_t st;
    static int cpu;
    stage_swap_view(&v);
    if (!v.on) {                         // a part change from the web page, or the pedal went away
        stage_swap_end();
        s_page = NO_PAGE;
        ui_close();
        return;
    }
    orl_get_status(&st);
    if (cpu != st.ping.cpu || !lv_label_get_text(s_swap_cpu)[0]) lv_label_set_text_fmt(s_swap_cpu, "CPU %d%%", cpu = st.ping.cpu);
    if (memcmp(&v, &s_swap_was, sizeof(v)) != 0) tiles_draw(&v);
    s_swap_was = v;
}

// ---- tuner: shows while the pedal's tuner is on, whoever started it

extern const lv_img_dsc_t *const NOTE_GLYPH[7], *const NOTE_SHARP;
#define T_HALF  360                      // pixels for 50 cents
#define T_OK    3                        // cents
#define DARK_US (300 * 1000000LL)        // no string for this long: the screen goes dark until the tuner is left

static lv_obj_t *s_tuner, *s_note, *s_sharp, *s_octave, *s_cents, *s_mark;

static void on_tuner_off(lv_event_t *e)
{
    (void)e;
    orl_tuner(false);
}

static lv_obj_t *bar(lv_obj_t *p, int w, int h, int x, int y, uint32_t color)      // x from the middle
{
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, w, h);
    lv_obj_align(o, LV_ALIGN_TOP_MID, x, y);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
}

static void tuner_build(void)
{
    s_tuner = lv_obj_create(lv_scr_act());
    lv_obj_remove_style_all(s_tuner);
    lv_obj_set_size(s_tuner, LCD_W, LCD_H);
    lv_obj_set_style_bg_opa(s_tuner, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s_tuner, lv_color_black(), 0);
    lv_obj_add_event_cb(s_tuner, on_tuner_off, LV_EVENT_CLICKED, NULL);
    s_note = lv_img_create(s_tuner);
    s_sharp = lv_img_create(s_tuner);
    lv_img_set_src(s_sharp, NOTE_SHARP);
    lv_obj_set_style_img_recolor_opa(s_note, LV_OPA_COVER, 0);
    lv_obj_set_style_img_recolor_opa(s_sharp, LV_OPA_COVER, 0);
    s_octave = ui_label(s_tuner, &lv_font_montserrat_48, C_SOFT, LV_ALIGN_TOP_MID, 150, 190, 0);
    for (int c = -50; c <= 50; c += 10) bar(s_tuner, 3, c == 0 ? 90 : 40, c * T_HALF / 50, c == 0 ? 290 : 315, C_FAINT);
    bar(s_tuner, 2 * T_OK * T_HALF / 50, 10, 0, 384, C_PLAY);
    s_mark = bar(s_tuner, 18, 90, 0, 290, C_TEXT);
    s_cents = ui_label(s_tuner, &lv_font_montserrat_28, C_SOFT, LV_ALIGN_BOTTOM_LEFT, 20, -20, 0);
    lv_label_set_text(ui_label(s_tuner, &lv_font_montserrat_20, C_SOFT, LV_ALIGN_BOTTOM_RIGHT, -20, -24, 0),
                      "Press any switch to leave");
}

// The muted pedal hardly works while its tuner is on, so with the screen dark this is the rig's standby.
static void tuner_light(const orl_tuner_t *t)
{
    static bool dark;
    static int64_t heard;                // the last string, or when the tuner came on
    const int64_t now = esp_timer_get_time();
    if (!t->on || !s_tuner || (t->locked && !dark)) heard = now;       // a noise doesn't light it again
    const bool want = now - heard > DARK_US;
    if (want != dark && board_backlight(!want) == ESP_OK) dark = want;       // failed: again at the next refresh
}

static void tuner_refresh(void)
{
    static const uint8_t LETTER[12] = { 0, 0, 1, 1, 2, 3, 3, 4, 4, 5, 5, 6 };
    static const uint16_t SHARP = 1 << 1 | 1 << 3 | 1 << 6 | 1 << 8 | 1 << 10;
    static orl_tuner_t old;
    orl_status_t st;
    orl_get_status(&st);
    const orl_tuner_t t = st.tuner;
    tuner_light(&t);
    if (t.on == (s_tuner != NULL) && (!t.on || (t.locked == old.locked && t.note == old.note && t.cents == old.cents))) return;
    old = t;
    if (!t.on) {
        lv_obj_del(s_tuner);
        s_tuner = NULL;
        return;
    }
    if (!s_tuner) tuner_build();
    lv_obj_t *const hide[] = { s_note, s_sharp, s_octave, s_mark };
    for (int i = 0; i < 4; i++) {
        if (t.locked) lv_obj_clear_flag(hide[i], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(hide[i], LV_OBJ_FLAG_HIDDEN);
    }
    if (!t.locked) {
        lv_label_set_text(s_cents, "Play a string");
        return;
    }
    const int c = LV_CLAMP(-50, t.cents, 50), n = t.note % 12;
    const lv_color_t color = lv_color_hex(LV_ABS(t.cents) <= T_OK ? 0x33D17A : C_TEXT);
    const lv_img_dsc_t *g = NOTE_GLYPH[LETTER[n]];
    lv_img_set_src(s_note, g);
    lv_obj_align(s_note, LV_ALIGN_TOP_MID, 0, 50);
    lv_obj_align(s_sharp, LV_ALIGN_TOP_LEFT, LCD_W / 2 + g->header.w / 2 + 12, 46);
    lv_obj_align(s_octave, LV_ALIGN_TOP_LEFT, LCD_W / 2 + g->header.w / 2 + 16, 190);
    if (!(SHARP >> n & 1)) lv_obj_add_flag(s_sharp, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_img_recolor(s_note, color, 0);
    lv_obj_set_style_img_recolor(s_sharp, color, 0);
    lv_obj_set_style_bg_color(s_mark, color, 0);
    lv_obj_align(s_mark, LV_ALIGN_TOP_MID, c * T_HALF / 50, 290);
    lv_label_set_text_fmt(s_octave, "%d", t.note / 12 - 1);
    if (LV_ABS(t.cents) <= T_OK) lv_label_set_text(s_cents, "In tune");
    else lv_label_set_text_fmt(s_cents, "%d cents %s", LV_ABS(t.cents), t.cents < 0 ? "flat" : "sharp");
}

// ---- keeps an open page true: the feet may change the part, and the pedal's knob the volume

void pages_refresh(const stage_view_t *v)
{
    tuner_refresh();
    if (s_page == NO_PAGE) return;
    if (ui_open() != s_on) {
        if (s_page == SWAP) stage_swap_end();
        s_page = NO_PAGE;
        board_pedals_watch(PEDALS_PAGE, false);
        return;
    }
    if (s_page == PEDALS) {
        pedals_refresh();
        return;
    }
    if (s_page == SWAP) {
        swap_refresh();
        return;
    }
    const bool touched = lv_indev_get_next(NULL) && lv_indev_get_next(NULL)->proc.state == LV_INDEV_STATE_PRESSED;
    if (touched) return;                 // not under a finger
    if (s_page == WIFI) {
        net_info_t n;
        net_get(&n);
        if (memcmp(&n, &s_net, sizeof(n)) != 0) page_wifi();
    } else if (s_page == MASTER) {
        orl_status_t st;
        orl_get_status(&st);
        if (st.params.known && st.params.one_volume && lv_slider_get_value(s_volume) != st.params.volume) {
            lv_slider_set_value(s_volume, st.params.volume, LV_ANIM_OFF);
            show_value(VOLUME, st.params.volume);
        }
        if (v->where != s_where) page_master();
    } else if (v->where != s_where || v->unsaved != s_unsaved) {
        reopen();
    }
}
