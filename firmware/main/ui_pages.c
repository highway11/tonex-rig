// Pages with sliders: the settings of the part being played, the master volume and EQ. And the tuner.
#include <stdio.h>
#include <string.h>

#include "crash.h"
#include "esp_attr.h"
#include "esp_timer.h"
#include "net.h"
#include "orl_session.h"
#include "ui_parts.h"

static enum { NO_PAGE, PART, BLOCK, MASTER, WIFI, PEDALS, INPUT } s_page;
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

lv_obj_t *ui_slider(lv_obj_t *p, int y, const char *name, int value, uint32_t color, lv_event_cb_t cb, int data, lv_obj_t **value_obj)
{
    lv_label_set_text(ui_label(p, &lv_font_montserrat_28, C_TEXT, LV_ALIGN_TOP_LEFT, 20, y, 150), name);
    *value_obj = ui_label(p, &lv_font_montserrat_28, C_SOFT, LV_ALIGN_TOP_RIGHT, -16, y, 0);
    lv_obj_t *s = lv_slider_create(p);
    lv_obj_set_size(s, 430, 18);
    lv_obj_set_pos(s, 196, y + 8);
    lv_obj_set_ext_click_area(s, 20);
    lv_obj_set_style_bg_color(s, lv_color_hex(C_OFF), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s, lv_color_hex(color), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s, lv_color_hex(C_TEXT), LV_PART_KNOB);
    lv_obj_set_style_pad_all(s, 12, LV_PART_KNOB);
    lv_slider_set_range(s, 0, 127);
    lv_slider_set_value(s, value, LV_ANIM_OFF);
    lv_obj_add_event_cb(s, cb, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)data);
    return s;
}

static lv_obj_t *slider(lv_obj_t *p, int y, const char *name, int row, int value, lv_event_cb_t cb)
{
    lv_obj_t *s = ui_slider(p, y, name, value, C_FX, cb, row, &s_value[row]);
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

// ---- into Jam mode

static bool s_taken;                     // just saved: the button says so

static const char *amps_named(const char *name)
{
    const char *wrong = ui_name_error(stage_amps_from(name));
    s_taken = !wrong;
    if (!wrong) page_part();
    return wrong;
}

static const char *effect_named(const char *name)
{
    const char *wrong = ui_name_error(stage_fav_from(s_block, name));
    s_taken = !wrong;
    if (!wrong) page_block(s_block);
    return wrong;
}

static void on_take(lv_event_t *e)       // data: 0 = the amps, 1 = the effect on the page
{
    stage_chain_t c;
    const char *name = "";
    stage_chain(&c);
    for (int i = 0; i < c.count; i++) if (c.fx[i].block == s_block) name = fx_model_name(c.fx[i].cat, c.fx[i].model);
    if (DATA(e)) ui_ask("Name of the favorite", name, effect_named);
    else ui_ask("Name of the amp preset", c.tone, amps_named);
}

static void on_reset(lv_event_t *e)
{
    (void)e;
    stage_part_reset();
    page_part();
}

static EXT_RAM_BSS_ATTR stage_chain_t s_chain;            // screen task only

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
            ui_item_color(b, ui_fx_color(f->cat < FX_AMP ? f->cat : 0));
            if (!on) lv_obj_set_style_text_color(b, lv_color_hex(C_FAINT), 0);
        }
    }
    if (s_chain.mixer) ui_item_color(ui_item("Mixer of the two paths", false, on_block, TWEAK_MIX), ui_fx_color(0));
    if (s_chain.count) ui_item(s_taken ? LV_SYMBOL_OK "  Saved as an amp preset" : LV_SYMBOL_SAVE "  Save the amps as a preset for Jam mode", false, on_take, 0);
    s_taken = false;
    if (s_chain.own) {
        snprintf(t, sizeof(t), LV_SYMBOL_REFRESH "  Drop this part's own settings, back to %s", s_chain.tone);
        ui_item(t, false, on_reset, 0);
    }
}

static void set_part(int field, uint8_t v) { stage_tweak(s_block, field, v); }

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
    const bool mixer = block == TWEAK_MIX && s_chain.mixer;
    if ((!f && !mixer) || s_chain.elsewhere) {
        page_part();
        return;
    }
    s_block = block;
    const bool effect = f && f->cat < FX_AMP, fav = effect && f->cat >= 2;
    const uint32_t color = ui_fx_color(effect ? f->cat : 0);
    char kind[96];
    snprintf(kind, sizeof(kind), "%s%s%s", effect ? fx_category_name(f->cat) : "", effect ? ", in " : "In ", s_chain.part);
    lv_obj_t *p = ui_effect_panel(mixer ? "Mixer of the two paths" : effect ? fx_model_name(f->cat, f->model) : f->name, kind, effect ? f->cat : 0, fav ? 284 : 440, NULL);
    opened(BLOCK);
    if (f) ui_on_off(p, f->on, color, on_switch);
    if (fav) {
        lv_obj_t *b = ui_button(p, s_taken ? LV_SYMBOL_OK "  Saved" : LV_SYMBOL_SAVE "  Favorite", LV_ALIGN_TOP_RIGHT, -278, 6, on_take, 1, NULL);
        lv_obj_set_width(b, 150);
    }
    s_taken = false;
    ui_controls(p, &s_chain.st, block, s_where, false, f && f->song ? "The song's" : NULL, color, set_part);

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

// ---- the input level: the pedal's trim, and how loud the guitar is

#define IN_X     30
#define IN_W     740
#define IN_LOW   19                       // the meter starts at -54 dB; 127 is 0 dB
#define IN_FALL  3                        // steps of 0.5 dB each time the pedal tells: 40 dB/s
#define IN_WAIT  200                      // ms after a change that what comes in is still from before it
static struct {
    lv_obj_t *slider, *value, *bar, *top, *peak, *says;
    uint32_t  since, heard, changed;      // changed, heard: lv_tick
    int       trim, now, high, shown;     // high: the highest since the trim was changed. shown: what `says` says
} s_in;

static void in_text(char *t, size_t n, float db)          // "+3.5 dB", and never "-0.0"
{
    const int tenths = (int)(db * 10 + (db < 0 ? -0.5f : 0.5f));
    snprintf(t, n, "%s%d.%d dB", tenths < 0 ? "-" : tenths > 0 ? "+" : "", LV_ABS(tenths) / 10, LV_ABS(tenths) % 10);
}

static void in_draw(void)                 // the meter, the peak and what it means
{
    char t[24], g[24];
    orl_status_t st;
    orl_get_status(&st);
    float guitar;
    const orl_input_t in = orl_input((uint8_t)s_in.high, (uint8_t)s_in.trim, &guitar);
    const bool some = s_in.high > 0;
    lv_bar_set_value(s_in.bar, LV_MAX(s_in.now, IN_LOW), LV_ANIM_OFF);
    const int says = st.link != ORL_READY ? -1 : some ? s_in.high : 0;
    if (says == s_in.shown) return;      // 25 times a second: only what is different is drawn again
    s_in.shown = says;
    const uint32_t color = !some || in == ORL_IN_FINE ? C_PLAY : in == ORL_IN_LOUD ? C_WAIT : 0xD0342C;
    lv_obj_set_style_bg_color(s_in.bar, lv_color_hex(color), LV_PART_INDICATOR);
    if (some) lv_obj_clear_flag(s_in.top, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s_in.top, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_x(s_in.top, IN_X + (IN_W - 4) * (LV_MAX(s_in.high, IN_LOW) - IN_LOW) / (127 - IN_LOW));
    in_text(t, sizeof(t), (s_in.high - 127) * 0.5f);
    in_text(g, sizeof(g), guitar);
    lv_label_set_text_fmt(s_in.peak, some ? "Peak  %s%s" : "Peak  -", t, s_in.high == 127 ? " or more" : "");
    lv_obj_set_style_text_color(s_in.says, lv_color_hex(says <= 0 || in == ORL_IN_FINE ? C_SOFT : color == C_WAIT ? 0xF5A524 : 0xFF6B5E), 0);
    if (says < 0) lv_label_set_text(s_in.says, lv_obj_has_state(s_in.slider, LV_STATE_DISABLED) ? "Connect the pedal to set this." : "No pedal connected. It gets this setting once it is.");
    else if (!some) lv_label_set_text(s_in.says, "Play as hard as you ever do. The peak should stay below 0 dB.");
    else if (in == ORL_IN_OVER) lv_label_set_text(s_in.says, "Your guitar overloads the pedal's input. Turning this down can't undo that: turn down the guitar, or a boost before the pedal.");
    else if (in == ORL_IN_LOUD) lv_label_set_text(s_in.says, "Too loud with this setting. Turn it down until the peak stays below 0 dB.");
    else lv_label_set_text_fmt(s_in.says, "Below 0 dB: good. Before this setting the guitar reaches %s.", g);
}

static void in_changed(int trim)          // a new setting: what was heard before says nothing about it
{
    char t[24];
    s_in.trim = trim;
    s_in.now = s_in.high = 0;
    s_in.shown = -2;
    s_in.changed = lv_tick_get();
    in_text(t, sizeof(t), orl_trim_db((uint8_t)trim));
    lv_label_set_text(s_in.value, t);
    in_draw();
}

static void on_input(lv_event_t *e)
{
    const int v = lv_slider_get_value(lv_event_get_target(e));
    if (v == s_in.trim) return;
    stage_trim_set((uint8_t)v);
    in_changed(v);
}

static void on_input_button(lv_event_t *e)      // 0 = 0 dB, 1 = forget the peak
{
    if (!DATA(e)) {
        if (lv_obj_has_state(s_in.slider, LV_STATE_DISABLED)) return;
        stage_trim_set(ORL_TRIM_0);
        lv_slider_set_value(s_in.slider, ORL_TRIM_0, LV_ANIM_OFF);
    }
    in_changed(DATA(e) ? s_in.trim : ORL_TRIM_0);
}

void page_input(void)
{
    uint8_t trim;
    const bool known = stage_trim(&trim);
    lv_obj_t *p = ui_panel("Input level, for every sound");
    opened(INPUT);
    memset(&s_in, 0, sizeof(s_in));
    s_in.since = UINT32_MAX;
    lv_label_set_text(ui_label(p, &lv_font_montserrat_20, C_SOFT, LV_ALIGN_TOP_LEFT, IN_X, 98, 480), "How hard your guitar hits the amps and effects");
    s_in.value = ui_label(p, &lv_font_montserrat_48, C_TEXT, LV_ALIGN_TOP_RIGHT, -IN_X, 78, 0);
    lv_obj_t *l = s_in.slider = lv_slider_create(p);
    lv_obj_set_size(l, IN_W, 26);
    lv_obj_set_pos(l, IN_X, 156);
    lv_obj_set_ext_click_area(l, 22);
    lv_obj_set_style_bg_color(l, lv_color_hex(C_OFF), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(l, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(l, lv_color_hex(C_FX), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(l, lv_color_hex(C_TEXT), LV_PART_KNOB);
    lv_obj_set_style_pad_all(l, 12, LV_PART_KNOB);
    lv_slider_set_range(l, 0, 127);
    lv_slider_set_value(l, trim, LV_ANIM_OFF);
    lv_obj_add_event_cb(l, on_input, LV_EVENT_VALUE_CHANGED, NULL);
    if (!known) {
        lv_obj_add_state(l, LV_STATE_DISABLED);
        lv_obj_clear_flag(l, LV_OBJ_FLAG_CLICKABLE);
    }
    lv_label_set_text(ui_label(p, &lv_font_montserrat_20, C_FAINT, LV_ALIGN_TOP_LEFT, IN_X, 204, 0), "-15");
    lv_label_set_text(ui_label(p, &lv_font_montserrat_20, C_FAINT, LV_ALIGN_TOP_MID, 3, 204, 0), "0");
    lv_label_set_text(ui_label(p, &lv_font_montserrat_20, C_FAINT, LV_ALIGN_TOP_RIGHT, -IN_X, 204, 0), "+15");

    lv_label_set_text(ui_label(p, &lv_font_montserrat_28, C_TEXT, LV_ALIGN_TOP_LEFT, IN_X, 244, 0), "Guitar");
    s_in.peak = ui_label(p, &lv_font_montserrat_28, C_TEXT, LV_ALIGN_TOP_RIGHT, -IN_X, 244, 0);
    s_in.bar = lv_bar_create(p);
    lv_obj_set_size(s_in.bar, IN_W, 28);
    lv_obj_set_pos(s_in.bar, IN_X, 284);
    lv_obj_set_style_radius(s_in.bar, 4, 0);
    lv_obj_set_style_radius(s_in.bar, 4, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_in.bar, lv_color_hex(C_OFF), 0);
    lv_obj_set_style_bg_opa(s_in.bar, LV_OPA_COVER, 0);
    lv_bar_set_range(s_in.bar, IN_LOW, 127);
    s_in.top = lv_obj_create(p);
    lv_obj_set_size(s_in.top, 4, 40);
    lv_obj_set_pos(s_in.top, IN_X, 278);
    lv_obj_set_style_bg_color(s_in.top, lv_color_hex(C_TEXT), 0);
    lv_obj_set_style_border_width(s_in.top, 0, 0);
    lv_obj_set_style_radius(s_in.top, 0, 0);
    s_in.says = ui_label(p, &lv_font_montserrat_20, C_SOFT, LV_ALIGN_TOP_LEFT, IN_X, 334, IN_W);
    lv_label_set_long_mode(s_in.says, LV_LABEL_LONG_WRAP);
    ui_button(p, "0 dB", LV_ALIGN_BOTTOM_LEFT, 12, -10, on_input_button, 0, NULL);
    lv_obj_set_width(ui_button(p, "Clear the peak", LV_ALIGN_BOTTOM_LEFT, 148, -10, on_input_button, 1, NULL), 176);
    in_changed(trim);
    if (!known) lv_label_set_text(s_in.value, "-");
}

static void input_refresh(bool touched)
{
    uint8_t trim, v[ORL_METERS];
    const bool known = stage_trim(&trim);
    if (known == lv_obj_has_state(s_in.slider, LV_STATE_DISABLED)) {
        page_input();                    // the first pedal is there, or gone again
        return;
    }
    if (!touched && known && trim != s_in.trim) {        // set on the web page, or by a knob on the pedal
        lv_slider_set_value(s_in.slider, trim, LV_ANIM_OFF);
        in_changed(trim);
    }
    const uint32_t n = orl_levels(s_in.since, v);
    if (n != s_in.since) {
        s_in.since = n;
        s_in.heard = lv_tick_get();
        if (lv_tick_elaps(s_in.changed) >= IN_WAIT) {
            s_in.now = LV_MAX(v[0], s_in.now - IN_FALL);
            s_in.high = LV_MAX(s_in.high, v[0]);
        }
    } else if (s_in.now && lv_tick_elaps(s_in.heard) > 500) {
        s_in.now = 0;                    // the pedal has stopped telling
    }
    in_draw();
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

LV_FONT_DECLARE(big_font);                // 112 px: digits and "tonex.local" only (tools/gen_big_font.py)

static void qr(lv_obj_t *p, int y, int size, const char *title, const char *data)       // in the right-hand column
{
    lv_label_set_text(ui_label(p, &lv_font_montserrat_20, C_SOFT, LV_ALIGN_TOP_RIGHT, -12, y, 0), title);
    lv_obj_t *q = lv_qrcode_create(p, size, lv_color_black(), lv_color_white());
    lv_qrcode_update(q, data, strlen(data));
    lv_obj_set_style_border_color(q, lv_color_white(), 0);
    lv_obj_set_style_border_width(q, 8, 0);
    lv_obj_align(q, LV_ALIGN_TOP_RIGHT, -12, y + 26);
}

static void wifi_text(lv_obj_t *p, const lv_font_t *font, uint32_t color, int x, int y, int w, const char *text)
{
    lv_label_set_text(ui_label(p, font, color, LV_ALIGN_TOP_LEFT, x, y, w), text);
}

static void wifi_button(lv_obj_t *p, const char *text, int x, int w, int what)
{
    lv_obj_t *l;
    lv_obj_set_width(ui_button(p, text, LV_ALIGN_BOTTOM_LEFT, x, -10, on_wifi, what, &l), w);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_28, 0);
}

// Everything to type elsewhere is as big as it fits, to read it from where the computer is.
void page_wifi(void)
{
    char t[300];
    net_get(&s_net);
    const net_info_t *n = &s_net;
    if (n->state == NET_HOME) snprintf(t, sizeof(t), "On the WiFi \"%s\"", n->name);
    lv_obj_t *p = ui_panel(n->state == NET_HOME ? t : "WiFi and web page");
    opened(WIFI);
    if (n->state == NET_OFF) {
        wifi_text(p, &lv_font_montserrat_48, C_TEXT, 20, 84, 760, "WiFi is off");
        lv_obj_t *l = ui_label(p, &lv_font_montserrat_28, C_SOFT, LV_ALIGN_TOP_LEFT, 20, 160, 760);
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
        lv_label_set_text(l, crash_wifi_off() ? "The controller crashed twice in a row,\nand WiFi could have been the reason.\n\n"
                                                "Turn it on to edit songs and setlists,\nmake a backup or update this controller."
                                              : "Turn it on to edit songs and setlists,\nmake a backup or update this controller\n"
                                                "from a phone or a computer.");
        wifi_button(p, "Turn on", 12, 160, 1);
        return;
    }
    wifi_button(p, "Turn off", 12, 160, 0);
    if (n->state == NET_STARTING) {
        snprintf(t, sizeof(t), "Joining %s...", n->name);
        lv_obj_t *l = ui_label(p, &lv_font_montserrat_48, C_TEXT, LV_ALIGN_TOP_LEFT, 20, 110, 760);
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
        lv_label_set_text(l, n->name[0] ? t : "Starting...");
        return;
    }
    char page[80];
    snprintf(page, sizeof(page), "http://%s/#%s", n->ip, n->code);
    if (n->state == NET_HOME) {
        wifi_text(p, &lv_font_montserrat_28, C_SOFT, 20, 140, 0, "http://");
        wifi_text(p, &big_font, C_TEXT, 128, 76, 0, "tonex.local");
        snprintf(t, sizeof(t), "or %s", n->ip);
        wifi_text(p, &lv_font_montserrat_48, C_SOFT, 20, 200, 0, t);
        wifi_text(p, &lv_font_montserrat_28, C_SOFT, 20, 340, 0, "Code");
        wifi_text(p, &big_font, C_TEXT, 112, 276, 0, n->code);
        qr(p, 212, 200, "Or scan this", page);
        wifi_button(p, "Use own hotspot", 184, 270, 2);
        return;
    }
    if (n->home_failed) {
        snprintf(t, sizeof(t), "Could not join %s. Out of reach, or a wrong password?", n->home);
        wifi_text(p, &lv_font_montserrat_20, C_WAIT, 16, 50, 640, t);
    }
    const char *const what[][2] = { { "1. Join this WiFi", n->name }, { "Password", n->pass }, { "2. Open this page", t }, { "Code", n->code } };
    snprintf(t, sizeof(t), "http://%s", n->ip);
    for (int i = 0; i < 4; i++) {
        wifi_text(p, &lv_font_montserrat_20, C_SOFT, 20, 78 + i * 82, 0, what[i][0]);
        wifi_text(p, &lv_font_montserrat_48, C_TEXT, 20, 100 + i * 82, 570, what[i][1]);
    }
    char join[200];
    snprintf(join, sizeof(join), "WIFI:T:WPA;S:%s;P:%s;;", n->name, n->pass);
    qr(p, 78, 150, "1. Join", join);
    qr(p, 276, 150, "2. Open", page);
    if (n->home[0]) wifi_button(p, "Use home WiFi", 184, 250, 3);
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
        s_page = NO_PAGE;
        board_pedals_watch(PEDALS_PAGE, false);
        return;
    }
    if (s_page == PEDALS) {
        pedals_refresh();
        return;
    }
    const bool touched = lv_indev_get_next(NULL) && lv_indev_get_next(NULL)->proc.state == LV_INDEV_STATE_PRESSED;
    if (s_page == INPUT) {
        input_refresh(touched);
        return;
    }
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
