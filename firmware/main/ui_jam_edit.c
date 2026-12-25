// The pages of the touchscreen that change a jam board, its favourite effects and the amp presets. Everything is heard at
// once. What a favourite or a preset has is only changed by Save; a board's switches and pedals are at once.
#include <stdio.h>
#include <string.h>

#include "ui_parts.h"

static enum { NO_PAGE, EFFECT, AMPS, AMP, PEDAL } s_page;
static lv_obj_t *s_on;                   // the panel s_page belongs to
static int s_sw, s_block, s_ped;         // what it shows
static uint16_t s_fav;
static stage_chain_t s_amps;             // screen task only
static fav_t s_f;                        // the favourite on the page
static bool s_lit, s_changed;            // as drawn
static lv_obj_t *s_value[4], *s_sub;
static char s_what[96];               // below the title, when there is no message

static const char *const PLACE[JAM_SWITCHES] = { "Top 1", "Top 2", "Top 3", "Bottom 1", "Bottom 2", "Bottom 3", "Top 4", "Bottom 4", "Back left", "Back right" };

static void opened(int page)
{
    s_page = page;
    s_on = ui_open();
}

static void percent(lv_obj_t *l, int v) { lv_label_set_text_fmt(l, "%d%%", (v * 100 + 63) / 127); }

// Buttons along the bottom, one behind the other
static lv_obj_t *s_bar;
static int s_bar_x;
static void bar_start(lv_obj_t *p) { s_bar = p, s_bar_x = 12; }
static void bar_add(const char *text, int w, uint32_t color, lv_event_cb_t cb, int data)
{
    lv_obj_t *b = ui_button(s_bar, text, LV_ALIGN_BOTTOM_LEFT, s_bar_x, -10, cb, data, NULL);
    lv_obj_set_width(b, w);
    lv_obj_set_style_bg_color(b, lv_color_hex(color), 0);
    lv_obj_set_style_pad_hor(b, 4, 0);
    s_bar_x += w + 8;
}

// ---- the switch's effect

static bool with_tempo(const fav_t *f)   // kinds that can follow it
{
    const uint8_t cat = fav_category(f), type = orl_sub(f->model);
    return (cat == FX_DELAY && type != 6) || cat == FX_MOD1 || cat == FX_MOD2 || (cat == FX_EXT && type == 3);
}

static void on_param(lv_event_t *e)
{
    const int v = lv_slider_get_value(lv_event_get_target(e));
    percent(s_value[DATA(e)], v);
    s_f.p[DATA(e)] = (uint8_t)v;
    stage_fav_try(&s_f);
}

static void on_effect(lv_event_t *e)
{
    (void)e;
    stage_jam_press(s_sw, true);
}

static const char *effect_named(const char *name)
{
    const char *wrong = ui_name_error(stage_fav_keep(s_fav, name));
    if (!wrong) page_switch(s_sw);
    return wrong;
}

static const char *effect_renamed(const char *name)
{
    const char *wrong = ui_name_error(stage_fav_rename(s_fav, name));
    if (!wrong) page_switch(s_sw);
    return wrong;
}

static void on_div(lv_event_t *e)
{
    s_f.div = (uint8_t)DATA(e);
    stage_fav_try(&s_f);
    page_switch(s_sw);
}

static void on_delete(lv_event_t *e)
{
    (void)e;
    stage_fav_delete(s_fav);
    ui_close();
}

static void on_effect_bar(lv_event_t *e)
{
    char t[80];
    switch (DATA(e)) {
    case 0: page_job(s_sw); break;
    case 1:
        ui_list(fav_category(&s_f) == FX_DELAY || fav_category(&s_f) == FX_EXT ? "Delay time" : "Speed");
        for (int d = 0; d < TONE_DIVS; d++) ui_item(d ? TONE_DIV_NAME[d] : "Set by hand", d == s_f.div, on_div, d);
        break;
    case 2:
        ui_list(s_f.name);
        ui_item(LV_SYMBOL_EDIT "  Rename", false, on_effect_bar, 6);
        ui_heading("Its place in the chain");
        ui_item("Before the amps", s_f.before, on_effect_bar, 7);
        ui_item("After the amps", !s_f.before, on_effect_bar, 8);
        ui_heading("The favorite, on every board");
        ui_item(LV_SYMBOL_TRASH "  Delete it", false, on_effect_bar, 9);
        break;
    case 3:
        stage_fav_keep(s_fav, NULL);
        page_switch(s_sw);
        break;
    case 4: ui_ask("Name of the new favorite", s_f.name, effect_named); break;
    case 5:
        stage_fav_undo(s_fav);
        page_switch(s_sw);
        break;
    case 6: ui_ask("Name of the favorite", s_f.name, effect_renamed); break;
    case 7:
    case 8:
        s_f.before = DATA(e) == 7;
        stage_fav_try(&s_f);
        page_switch(s_sw);
        break;
    default:
        snprintf(t, sizeof(t), "Delete \"%s\"?", s_f.name);
        ui_list(t);
        ui_heading("It also goes from your jam boards. Song sounds it was used in don't change.");
        ui_item(LV_SYMBOL_TRASH "  Delete", false, on_delete, 0);
    }
}

void page_switch(int n)
{
    static stage_jam_t v;
    stage_jam_view(&v);
    s_sw = n;
    if (v.tile[n].job == SW_AMP_DOWN || v.tile[n].job == SW_AMP_UP || !stage_fav(v.tile[n].fav, &s_f)) {
        page_job(n);
        return;
    }
    const uint8_t cat = fav_category(&s_f), type = orl_sub(s_f.model);
    char t[80];
    s_fav = s_f.id;
    s_lit = v.tile[n].on;
    s_changed = v.tile[n].changed;
    snprintf(t, sizeof(t), "%s: %s%s", fx_category_name(cat), fx_model_name(cat, type), s_changed ? ", changed" : "");
    snprintf(s_what, sizeof(s_what), "%s", t);
    lv_obj_t *p = ui_effect_panel(s_f.name, s_what, cat, 440, &s_sub);
    opened(EFFECT);
    ui_on_off(p, s_lit, ui_fx_color(cat), on_effect);
    int rows = 0;
    for (int i = 0; i < 4; i++) {
        const char *name = fx_param_name(cat, type, i);
        if (!name) continue;
        const int y = 96 + 70 * rows++;
        if (i == 0 && s_f.div && with_tempo(&s_f)) {
            lv_label_set_text(ui_label(p, &lv_font_montserrat_28, C_TEXT, LV_ALIGN_TOP_LEFT, 20, y, 150), name);
            lv_label_set_text_fmt(ui_label(p, &lv_font_montserrat_28, C_SOFT, LV_ALIGN_TOP_LEFT, 196, y, 0), "%s of the tempo", TONE_DIV_NAME[s_f.div]);
        } else {
            ui_slider(p, y, name, s_f.p[i], ui_fx_color(cat), on_param, i, &s_value[i]);
            percent(s_value[i], s_f.p[i]);
        }
    }
    if (!rows) lv_label_set_text(ui_label(p, &lv_font_montserrat_28, C_SOFT, LV_ALIGN_CENTER, 0, 0, 0), "Edit this one on the web page");
    bar_start(p);
    bar_add(LV_SYMBOL_SETTINGS "  Switch", 132, C_OFF, on_effect_bar, 0);
    if (with_tempo(&s_f)) bar_add("Tempo", 108, C_OFF, on_effect_bar, 1);
    bar_add("More", 100, C_OFF, on_effect_bar, 2);
    if (s_changed) {
        bar_add("Save", 108, C_PLAY, on_effect_bar, 3);
        bar_add("Save as new", 156, C_PLAY, on_effect_bar, 4);
        bar_add("Undo", 108, C_OFF, on_effect_bar, 5);
    }
}

// ---- what a switch does

static void set_job(uint8_t job, uint16_t fav)
{
    stage_lock();
    board_t *b = stage_board();
    const jam_switch_t was = b->sw[s_sw];
    for (int i = 0; i < JAM_SWITCHES && job == SW_FAV; i++) {
        if (i != s_sw && b->sw[i].job == SW_FAV && b->sw[i].fav == fav) b->sw[i] = was;      // an effect is on one switch: they trade
    }
    b->sw[s_sw] = (jam_switch_t){ job, fav };
    stage_edited();
    stage_unlock();
    if (job == SW_FAV) page_switch(s_sw);
    else ui_close();
}

static void on_job(lv_event_t *e) { set_job((uint8_t)DATA(e), 0); }
static void on_fav(lv_event_t *e) { set_job(SW_FAV, (uint16_t)DATA(e)); }

static void on_type(lv_event_t *e)       // a new favourite, to be heard straight away
{
    static stage_jam_t v;
    fav_t f;
    if (!fav_start(&f, (uint8_t)(DATA(e) >> 8), (uint8_t)DATA(e)) || stage_fav_add(&f) != ESP_OK) {
        page_job(s_sw);
        return;
    }
    set_job(SW_FAV, f.id);
    stage_jam_view(&v);
    if (!v.tile[s_sw].on) stage_jam_press(s_sw, true);
    page_switch(s_sw);
}

static void on_kind(lv_event_t *e)
{
    char t[48];
    const uint8_t cat = (uint8_t)DATA(e);
    fav_t f;
    snprintf(t, sizeof(t), "New effect: %s", fx_category_name(cat));
    ui_list(t);
    for (int i = 0; i < 16; i++) if (fav_start(&f, cat, (uint8_t)i)) ui_item(f.name, false, on_type, cat << 8 | i);
}

void page_job(int n)
{
    static const uint8_t KIND[] = { FX_DELAY, FX_REVERB, FX_MOD1, FX_MOD2, FX_DRIVE, FX_BOOST, FX_PITCH, FX_FILTER, FX_COMP, FX_EQ, FX_ACOUSTIC,
                                    FX_FREEZE, FX_FEEDBACK, FX_EXT };
    static const struct { uint8_t job; const char *name; } JOB[] = { { SW_AMP_DOWN, LV_SYMBOL_LEFT "  Previous amp preset" }, { SW_AMP_UP, LV_SYMBOL_RIGHT "  Next amp preset" },
                                                                     { SW_TAP, "Tap tempo" }, { SW_TUNER, LV_SYMBOL_BELL "  Tuner" }, { SW_NOTHING, "Nothing" } };
    static stage_jam_t v;
    char t[80];
    stage_jam_view(&v);
    s_sw = n;
    snprintf(t, sizeof(t), "What does switch %s do?", PLACE[n]);
    ui_list(t);
    stage_lock();
    const bool room = lib.favs < MAX_FAVS;
    if (lib.favs) ui_heading("Favorite effects");
    for (size_t k = 0; k < sizeof(KIND); k++) {
        for (int i = 0; i < lib.favs; i++) {
            const fav_t *f = &lib.fav[i];
            if (fav_category(f) != KIND[k]) continue;
            snprintf(t, sizeof(t), "%s", f->name);
            lv_obj_t *b = ui_item(t, v.tile[n].fav == f->id, on_fav, f->id);
            ui_item_color(b, ui_fx_color(KIND[k]));
        }
    }
    stage_unlock();
    ui_heading("Something else");
    for (size_t k = 0; k < sizeof(JOB) / sizeof(JOB[0]); k++) ui_item(JOB[k].name, !v.tile[n].fav && v.tile[n].job == JOB[k].job, on_job, JOB[k].job);
    ui_heading(room ? "A new effect" : "There are 60 favorites: delete one to make another");
    for (size_t k = 0; room && k < sizeof(KIND); k++) {
        snprintf(t, sizeof(t), LV_SYMBOL_PLUS "  %s", fx_category_name(KIND[k]));
        ui_item(t, false, on_kind, KIND[k]);
    }
}

// ---- the amps

static const char *amps_named(const char *name)
{
    const char *wrong = ui_name_error(stage_jam_amps_keep(name));
    if (!wrong) page_amps();
    return wrong;
}

static const char *amps_renamed(const char *name)
{
    const char *wrong = ui_name_error(stage_tone_rename(s_amps.id, name));
    if (!wrong) page_amps();
    return wrong;
}

static void on_amps(lv_event_t *e)
{
    char t[80];
    switch (DATA(e)) {
    case 0:
        stage_jam_amps_keep(NULL);
        page_amps();
        break;
    case 1: ui_ask("Name of the new amp preset", s_amps.tone, amps_named); break;
    case 2:
        stage_jam_amps_undo();
        page_amps();
        break;
    case 3: ui_ask("Name of the amp preset", s_amps.tone, amps_renamed); break;
    case 4:
        snprintf(t, sizeof(t), "Delete \"%s\"?", s_amps.tone);
        ui_list(t);
        ui_heading("Sounds made with it stay as they are.");
        ui_item(LV_SYMBOL_TRASH "  Delete", false, on_amps, 5);
        break;
    case 5:
        stage_tone_delete(s_amps.id);
        page_amps();
        break;
    default: page_amps();                // back
    }
}

static void page_amp(int block);
static void on_amp(lv_event_t *e) { page_amp(DATA(e)); }

static void on_preset(lv_event_t *e)
{
    stage_jam_amp((uint16_t)DATA(e));
    page_amps();
}

void page_amps(void)
{
    char t[96];
    stage_jam_amps(&s_amps);
    snprintf(t, sizeof(t), "%s%s", s_amps.count ? s_amps.tone : "No sounds yet", s_amps.unsaved ? "  (changed)" : "");
    ui_list(t);
    opened(AMPS);
    s_changed = s_amps.unsaved;
    if (!s_amps.count) return;
    if (s_amps.unsaved && s_amps.preset) ui_item(LV_SYMBOL_SAVE "  Save the changes", false, on_amps, 0);
    if (s_amps.unsaved) ui_item(LV_SYMBOL_CLOSE "  Undo the changes", false, on_amps, 2);
    if (!s_amps.preset) ui_heading("These are the amps of a song. Save them to have your first amp preset.");
    ui_item(s_amps.preset ? LV_SYMBOL_PLUS "  Save as a new amp preset" : LV_SYMBOL_SAVE "  Save as an amp preset", false, on_amps, 1);
    ui_heading("Settings");
    for (int i = 0; i < s_amps.count; i++) {
        const stage_fx_t *f = &s_amps.fx[i];
        snprintf(t, sizeof(t), "%s%s", f->name, f->on ? "" : "   (off)");
        lv_obj_t *b = ui_item(t, false, on_amp, f->block);
        ui_item_color(b, ui_fx_color(f->cat < FX_AMP ? f->cat : 0));
        if (!f->on) lv_obj_set_style_text_color(b, lv_color_hex(C_FAINT), 0);
    }
    if (s_amps.blend >= 0) ui_item_color(ui_item("Blend of the amps", false, on_amp, TWEAK_BLEND), ui_fx_color(0));
    if (!s_amps.preset) return;
    ui_heading("Amp presets");
    uint8_t at[MAX_TONES];
    stage_lock();
    lib_tone_order(at);
    for (int i = 0; i < lib.tones; i++) {
        const tone_t *o = &lib.tone[at[i]];
        if (!o->amp) continue;
        lv_obj_t *b = ui_item(o->name, false, on_preset, o->id);         // marking it would scroll down to it
        if (o->id == s_amps.id) lv_obj_set_style_bg_color(b, lv_color_hex(C_PLAY), 0);
    }
    stage_unlock();
    ui_heading("This one");
    ui_item(LV_SYMBOL_EDIT "  Rename", false, on_amps, 3);
    ui_item(LV_SYMBOL_TRASH "  Delete", false, on_amps, 4);
}

static void on_amp_param(lv_event_t *e)
{
    const int v = lv_slider_get_value(lv_event_get_target(e));
    percent(s_value[DATA(e)], v);
    stage_jam_tweak(s_block, TWEAK_P0 + DATA(e), (uint8_t)v);
}

static void on_amp_switch(lv_event_t *e)
{
    stage_jam_tweak(s_block, TWEAK_ON, (uint8_t)DATA(e));
    page_amp(s_block);
}

static void on_amp_bar(lv_event_t *e)
{
    if (DATA(e) == 0) stage_jam_amps_keep(NULL);
    else stage_jam_amps_undo();
    page_amp(s_block);
}

static void page_amp(int block)          // one of the amps, cabs, gate or EQs, or the blend
{
    stage_jam_amps(&s_amps);
    const stage_fx_t *f = NULL;
    char t[64];
    for (int i = 0; i < s_amps.count; i++) if (s_amps.fx[i].block == block) f = &s_amps.fx[i];
    if (!f && !(block == TWEAK_BLEND && s_amps.blend >= 0)) {
        page_amps();
        return;
    }
    s_block = block;
    s_changed = s_amps.unsaved;
    snprintf(t, sizeof(t), "%s%s", s_amps.tone, s_changed ? ", changed" : "");
    const uint8_t cat = f && f->cat < FX_AMP ? f->cat : 0;
    snprintf(s_what, sizeof(s_what), "%s", t);
    lv_obj_t *p = ui_effect_panel(f ? f->name : "Blend of the amps", s_what, cat, 440, &s_sub);
    opened(AMP);
    int rows = 0;
    if (!f) {
        ui_slider(p, 166, "A / B", s_amps.blend, ui_fx_color(0), on_amp_param, 0, &s_value[0]);
        percent(s_value[0], s_amps.blend);
        lv_label_set_text(ui_label(p, &lv_font_montserrat_20, C_SOFT, LV_ALIGN_TOP_LEFT, 196, 220, 430), "Left: only path A. Right: only path B.");
        rows = 1;
    } else if (f->cat >= FX_AMP) {
        ui_on_off(p, f->on, ui_fx_color(0), on_amp_switch);
    }
    for (int i = 0; i < 4 && f; i++) {
        const char *name = fx_param_name(f->cat, f->model, i);
        if (!name) continue;
        ui_slider(p, 96 + 70 * rows++, name, f->p[i], ui_fx_color(cat), on_amp_param, i, &s_value[i]);
        percent(s_value[i], f->p[i]);
    }
    if (!rows) lv_label_set_text(ui_label(p, &lv_font_montserrat_28, C_SOFT, LV_ALIGN_CENTER, 0, 0, 0), "Edit this one on the web page");
    bar_start(p);
    bar_add(LV_SYMBOL_LEFT "  Amps", 124, C_OFF, on_amps, 6);
    if (!s_changed) return;
    if (s_amps.preset) bar_add("Save", 108, C_PLAY, on_amp_bar, 0);
    bar_add("Save as new", 156, C_PLAY, on_amps, 1);
    bar_add("Undo", 108, C_OFF, on_amp_bar, 1);
}

// ---- an expression pedal

static bool can_move(const fav_t *f, int i)              // not a time that follows the tempo, nor a 4-tap's
{
    const uint8_t cat = fav_category(f), type = orl_sub(f->model);
    return fx_param_name(cat, type, i) && !(i == 0 && (f->div || (cat == FX_DELAY && type == 6)));
}

static void set_pedal(const jam_exp_t *x)
{
    stage_lock();
    stage_board()->exp[s_ped] = *x;
    stage_edited();
    stage_unlock();
}

static jam_exp_t pedal_now(void)
{
    stage_lock();
    const jam_exp_t x = stage_board()->exp[s_ped];
    stage_unlock();
    return x;
}

static uint8_t toe(const fav_t *f, int i) { return f->p[i] ? f->p[i] : 127; }       // as the favourite has it

static void on_moves(lv_event_t *e)      // data: job, or JEXP_FAV | id << 8
{
    jam_exp_t x = { .job = (uint8_t)DATA(e), .hi = 127 };
    fav_t f;
    if (x.job == JEXP_FAV) {
        x.fav = (uint16_t)(DATA(e) >> 8);
        if (!stage_fav(x.fav, &f)) return;
        while (x.i < 3 && !can_move(&f, x.i)) x.i++;
        x.hi = toe(&f, x.i);
    }
    set_pedal(&x);
    page_pedal(s_ped);
}

static void on_control(lv_event_t *e)
{
    jam_exp_t x = pedal_now();
    fav_t f;
    x.i = (uint8_t)DATA(e);
    x.lo = 0;
    x.hi = x.job == JEXP_FAV && stage_fav(x.fav, &f) ? toe(&f, x.i) : 127;
    set_pedal(&x);
    page_pedal(s_ped);
}

static void on_end(lv_event_t *e)        // 0 = heel, 1 = toe
{
    const int v = lv_slider_get_value(lv_event_get_target(e));
    jam_exp_t x = pedal_now();
    percent(s_value[DATA(e)], v);
    if (DATA(e)) x.hi = (uint8_t)v;
    else x.lo = (uint8_t)v;
    set_pedal(&x);
}

static const char *const AMP_CONTROL[] = { "Input, or Gain of a built-in amp", "Output, or Master of a built-in amp", "Mix, or Presence of a built-in amp" };
static const struct { uint8_t job; const char *name; } MOVES[] = { { EXP_NOTHING, "Nothing" }, { EXP_VOLUME, "Volume" }, { EXP_VOLUME_SLOW, "Volume, slower start" },
    { EXP_VOLUME_LINEAR, "Volume, linear" }, { EXP_WAH, "Wah" }, { JEXP_AMP1, "Amp 1" }, { JEXP_AMP2, "Amp 2" }, { JEXP_AMPS, "Both amps" }, { JEXP_BLEND, "Blend of the amps" } };

static void on_pedal_bar(lv_event_t *e)
{
    static stage_jam_t v;
    const jam_exp_t x = pedal_now();
    fav_t f;
    if (DATA(e) == 0) {
        ui_list("What does it move?");
        for (size_t k = 0; k < sizeof(MOVES) / sizeof(MOVES[0]); k++) ui_item(MOVES[k].name, x.job == MOVES[k].job, on_moves, MOVES[k].job);
        ui_heading("Effects on this board");
        stage_jam_view(&v);
        for (int i = 0; i < JAM_SWITCHES; i++) {
            if (!v.tile[i].fav || !stage_fav(v.tile[i].fav, &f)) continue;
            bool any = false;
            for (int k = 0; k < 4; k++) any |= can_move(&f, k);
            if (any) ui_item(f.name, x.job == JEXP_FAV && x.fav == f.id, on_moves, JEXP_FAV | f.id << 8);
        }
    } else {
        ui_list("Which control?");
        const bool fav = x.job == JEXP_FAV && stage_fav(x.fav, &f);
        for (int i = 0; i < (fav ? 4 : 3); i++) {
            if (!fav || can_move(&f, i)) ui_item(fav ? fx_param_name(fav_category(&f), orl_sub(f.model), i) : AMP_CONTROL[i], x.i == i, on_control, i);
        }
    }
}

void page_pedal(int n)
{
    char t[80];
    fav_t f;
    s_ped = n;
    const jam_exp_t x = pedal_now();
    const bool fav = x.job == JEXP_FAV && stage_fav(x.fav, &f), amp = x.job >= JEXP_AMP1 && x.job <= JEXP_AMPS;
    snprintf(t, sizeof(t), "Expression pedal %c", 'A' + n);
    lv_obj_t *p = ui_panel(t);
    opened(PEDAL);
    const char *what = fav ? f.name : "Nothing";
    for (size_t k = 0; k < sizeof(MOVES) / sizeof(MOVES[0]); k++) if (x.job == MOVES[k].job) what = MOVES[k].name;
    snprintf(t, sizeof(t), "Moves:  %s", what);
    lv_obj_set_size(ui_button(p, t, LV_ALIGN_TOP_LEFT, 16, 92, on_pedal_bar, 0, NULL), fav || amp ? 376 : 768, 60);
    if (fav || amp) {
        const char *name = fav ? fx_param_name(fav_category(&f), orl_sub(f.model), x.i) : AMP_CONTROL[x.i % 3];
        snprintf(t, sizeof(t), "%s", name ? name : "?");
        lv_obj_set_size(ui_button(p, t, LV_ALIGN_TOP_LEFT, 408, 92, on_pedal_bar, 1, NULL), 376, 60);
    }
    if (fav || amp || x.job == JEXP_BLEND) {
        ui_slider(p, 200, "Heel", x.lo, C_FX, on_end, 0, &s_value[0]);
        ui_slider(p, 280, "Toe", x.hi, C_FX, on_end, 1, &s_value[1]);
        percent(s_value[0], x.lo);
        percent(s_value[1], x.hi);
        lv_label_set_text(ui_label(p, &lv_font_montserrat_20, C_SOFT, LV_ALIGN_TOP_LEFT, 20, 350, 760),
                          x.job == JEXP_BLEND ? "0% is only path A, 100% only path B." : "Its value with the heel down and with the toe down.");
    } else if (x.job == EXP_WAH) {
        lv_label_set_text(ui_label(p, &lv_font_montserrat_20, C_SOFT, LV_ALIGN_TOP_LEFT, 20, 180, 760), "Moves a CryBaby Wah that is on this board.");
    } else if (x.job) {
        lv_label_set_text(ui_label(p, &lv_font_montserrat_20, C_SOFT, LV_ALIGN_TOP_LEFT, 20, 180, 760), "Heel down is silent, toe down is as loud as without a pedal.");
    }
}

// ---- boards

static void on_board(lv_event_t *e)
{
    stage_jam(DATA(e));
    ui_close();
}

static int add_board(const char *name, bool copy)        // its id, 0 = no room
{
    int id = 0;
    stage_lock();
    if (lib.boards < MAX_BOARDS) {
        board_t b;
        if (copy) b = *stage_board();
        else board_default(&b, lib.fav, lib.favs);
        for (int i = 0; i < lib.boards; i++) if (lib.board[i].id > id) id = lib.board[i].id;
        b.id = (uint16_t)++id;
        snprintf(b.name, sizeof(b.name), "%s", name);
        lib.board[lib.boards++] = b;
        stage_edited();
    }
    stage_unlock();
    if (id) stage_jam(id);
    return id;
}

static const char *new_named(const char *name)
{
    if (!add_board(name, false)) return "20 boards is the limit";
    ui_close();
    jam_edit(true);                      // to fill it
    return NULL;
}

static const char *copy_named(const char *name)
{
    if (!add_board(name, true)) return "20 boards is the limit";
    ui_close();
    return NULL;
}

static const char *board_renamed(const char *name)
{
    stage_lock();
    snprintf(stage_board()->name, sizeof(lib.board[0].name), "%s", name);
    stage_edited();
    stage_unlock();
    ui_close();
    return NULL;
}

static void on_start(lv_event_t *e)
{
    stage_lock();
    stage_board()->amp = (uint16_t)DATA(e);
    stage_edited();
    stage_unlock();
    page_boards();
}

static void on_boards(lv_event_t *e)
{
    char t[80], name[FAV_NAME_MAX];
    uint8_t at[MAX_TONES];
    stage_lock();
    const board_t b = *stage_board();
    stage_unlock();
    switch (DATA(e)) {
    case 0: ui_ask("Name of the new board", "", new_named); break;
    case 1: ui_ask("Name of the board", b.name, board_renamed); break;
    case 2:
        ui_list("Which amps does it start with?");
        ui_item("The last ones used", !b.amp, on_start, 0);
        stage_lock();
        lib_tone_order(at);
        for (int i = 0; i < lib.tones; i++) if (lib.tone[at[i]].amp) ui_item(lib.tone[at[i]].name, lib.tone[at[i]].id == b.amp, on_start, lib.tone[at[i]].id);
        stage_unlock();
        break;
    case 3:
        snprintf(name, sizeof(name), "%.21s 2", b.name);
        ui_ask("Name of the copy", name, copy_named);
        break;
    case 4:
        snprintf(t, sizeof(t), "Delete the board \"%s\"?", b.name);
        ui_list(t);
        ui_heading("Its favorites and amp presets stay.");
        ui_item(LV_SYMBOL_TRASH "  Delete", false, on_boards, 5);
        break;
    default:
        stage_lock();
        for (int i = 0; i < lib.boards; i++) {
            if (lib.board[i].id != b.id) continue;
            memmove(&lib.board[i], &lib.board[i + 1], (size_t)(lib.boards - i - 1) * sizeof(board_t));
            lib.boards--;
        }
        stage_edited();
        stage_unlock();
        stage_jam(0);
        ui_close();
    }
}

void page_boards(void)
{
    char t[80];
    const int now = stage_jam_board();
    stage_lock();
    ui_list("Jam boards");
    const tone_t *amp = NULL;
    for (int i = 0; i < lib.boards; i++) {
        lv_obj_t *b = ui_item(lib.board[i].name, false, on_board, lib.board[i].id);
        if (lib.board[i].id != now) continue;
        lv_obj_set_style_bg_color(b, lv_color_hex(C_PLAY), 0);
        amp = lib_tone(lib.board[i].amp);
    }
    if (!lib.boards) ui_heading("This one has your first eight favorites. Change something, and it is yours.");
    ui_item(LV_SYMBOL_PLUS "  New board", false, on_boards, 0);
    ui_heading("The board you're on");
    ui_item(LV_SYMBOL_EDIT "  Rename", false, on_boards, 1);
    snprintf(t, sizeof(t), LV_SYMBOL_AUDIO "  Starts with:  %s", amp ? amp->name : "the last amps used");
    ui_item(t, false, on_boards, 2);
    ui_item(LV_SYMBOL_COPY "  Make a copy", false, on_boards, 3);
    if (lib.boards) ui_item(LV_SYMBOL_TRASH "  Delete", false, on_boards, 4);
    stage_unlock();
}

// ---- keeps an open page true: the feet may switch the effect or the amps

void jam_edit_refresh(const stage_view_t *stage)
{
    static stage_jam_t v;
    if (s_page == NO_PAGE) return;
    if (ui_open() != s_on) {
        s_page = NO_PAGE;
        return;
    }
    if (!stage_jamming()) {
        ui_close();
        return;
    }
    if (s_page == EFFECT || s_page == AMP) {             // why it stays off, say
        const char *say = stage->note[0] ? stage->note : s_what;
        if (strcmp(lv_label_get_text(s_sub), say) != 0) {
            lv_label_set_text(s_sub, say);
            lv_obj_set_style_text_color(s_sub, lv_color_hex(stage->note[0] ? C_WAIT : C_SOFT), 0);
        }
    }
    if (lv_indev_get_next(NULL) && lv_indev_get_next(NULL)->proc.state == LV_INDEV_STATE_PRESSED) return;       // not under a finger
    stage_jam_view(&v);
    if (s_page == EFFECT) {
        if (v.tile[s_sw].fav != s_fav) ui_close();
        else if (v.tile[s_sw].on != s_lit || v.tile[s_sw].changed != s_changed) page_switch(s_sw);
    } else if (s_page == AMPS || s_page == AMP) {
        if (v.amp_changed == s_changed && strcmp(v.amp, s_amps.tone) == 0) return;
        if (s_page == AMP) page_amp(s_block);
        else page_amps();
    }
}
