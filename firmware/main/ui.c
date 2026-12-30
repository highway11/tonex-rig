// The touchscreen: the stage view, and lists on top of it for everything else.
#include "ui.h"

#include <stdio.h>
#include <string.h>

#include "esp_timer.h"
#include "foot.h"
#include "net.h"
#include "orl_session.h"
#include "ui_parts.h"

extern const lv_img_dsc_t FX_ICON[17];           // fx_icons.c

#define LONG_US 600000
#define TITLE_W 600
#define BOX_W   252
#define BOX_H   140

static lv_obj_t *s_note, *s_pos, *s_title, *s_bpm, *s_beat, *s_next, *s_box[SONG_BUTTONS], *s_label[SONG_BUTTONS],
    *s_sub[SONG_BUTTONS], *s_edit_btn, *s_edit_label, *s_menu_label, *s_panel, *s_list;
static bool s_edit;
static bool s_force;                    // redraw although nothing changed
static int s_edit_box;

static volatile int s_nav;              // -1 / +1 while held, 0 = released or already used
static volatile int64_t s_nav_at;

// ---- pieces

lv_obj_t *ui_label(lv_obj_t *parent, const lv_font_t *font, uint32_t color, lv_align_t align, int x, int y, int w)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    if (w) {
        lv_obj_set_width(l, w);
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    }
    lv_obj_align(l, align, x, y);
    lv_label_set_text(l, "");
    return l;
}

lv_obj_t *ui_button(lv_obj_t *parent, const char *text, lv_align_t align, int x, int y, lv_event_cb_t cb, int data,
                    lv_obj_t **text_obj)
{
    lv_obj_t *b = lv_btn_create(parent);
    lv_obj_set_size(b, 124, 60);
    lv_obj_align(b, align, x, y);
    lv_obj_set_style_bg_color(b, lv_color_hex(C_OFF), 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)(intptr_t)data);
    lv_obj_t *l = ui_label(b, &lv_font_montserrat_20, C_TEXT, LV_ALIGN_CENTER, 0, 0, 0);
    lv_label_set_text(l, text);
    if (text_obj) *text_obj = l;
    return b;
}

// ---- lists

void ui_close(void)
{
    if (s_panel) lv_obj_del_async(s_panel);      // not at once: we may be inside one of its events
    s_panel = s_list = NULL;
}
static void on_close(lv_event_t *e)
{
    (void)e;
    ui_close();
}

lv_obj_t *ui_panel(const char *title)
{
    ui_close();
    s_panel = lv_obj_create(lv_scr_act());
    lv_obj_set_size(s_panel, LCD_W, LCD_H);
    lv_obj_set_pos(s_panel, 0, 0);
    lv_obj_set_style_bg_color(s_panel, lv_color_black(), 0);
    lv_obj_set_style_border_width(s_panel, 0, 0);
    lv_obj_set_style_radius(s_panel, 0, 0);
    lv_obj_set_style_pad_all(s_panel, 0, 0);
    lv_obj_clear_flag(s_panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_label_set_text(ui_label(s_panel, &lv_font_montserrat_28, C_TEXT, LV_ALIGN_TOP_LEFT, 16, 18, 620), title);
    ui_button(s_panel, LV_SYMBOL_CLOSE "  Close", LV_ALIGN_TOP_RIGHT, -10, 6, on_close, 0, NULL);
    return s_panel;
}

lv_obj_t *ui_open(void) { return s_panel; }

void ui_list(const char *title)
{
    ui_panel(title);
    s_list = lv_list_create(s_panel);
    lv_obj_set_size(s_list, LCD_W - 20, LCD_H - 82);
    lv_obj_set_pos(s_list, 10, 76);
    lv_obj_set_style_bg_color(s_list, lv_color_black(), 0);
    lv_obj_set_style_border_width(s_list, 0, 0);
    lv_obj_set_style_pad_row(s_list, 6, 0);
}

void ui_heading(const char *text)
{
    lv_obj_t *t = lv_list_add_text(s_list, text);
    lv_obj_set_style_text_font(t, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(t, lv_color_hex(C_SOFT), 0);
    lv_obj_set_style_bg_opa(t, LV_OPA_TRANSP, 0);
}

lv_obj_t *ui_item(const char *text, bool marked, lv_event_cb_t cb, int data)
{
    lv_obj_t *b = lv_list_add_btn(s_list, NULL, text);
    lv_obj_set_style_text_font(b, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(b, lv_color_hex(C_TEXT), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(marked ? C_PLAY : C_OFF), 0);
    lv_obj_set_style_border_width(b, 0, 0);
    lv_obj_set_style_radius(b, 8, 0);
    lv_obj_set_style_pad_ver(b, 14, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)(intptr_t)data);
    if (marked) lv_obj_scroll_to_view(b, LV_ANIM_OFF);
    return b;
}

// ---- a name

static struct { lv_obj_t *text, *error; const char *(*then)(const char *name); } s_ask;

const char *ui_name_error(esp_err_t err)
{
    return err == ESP_OK ? NULL : err == ESP_ERR_NO_MEM ? "There is no room for another one" : err == ESP_ERR_INVALID_ARG ? "Another one has that name" : "It is gone";
}

static void on_ask(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CANCEL) {
        ui_close();
        return;
    }
    char name[FAV_NAME_MAX];
    const char *t = lv_textarea_get_text(s_ask.text);
    while (*t == ' ') t++;
    snprintf(name, sizeof(name), "%s", t);
    for (int n = strlen(name); n > 0 && name[n - 1] == ' ';) name[--n] = 0;
    const char *wrong = name[0] ? s_ask.then(name) : "It needs a name";
    if (wrong) lv_label_set_text(s_ask.error, wrong);            // else the page is another one now
}

void ui_ask(const char *title, const char *name, const char *(*then)(const char *name))
{
    lv_obj_t *p = ui_panel(title);
    s_ask.then = then;
    lv_obj_t *t = s_ask.text = lv_textarea_create(p);
    lv_textarea_set_one_line(t, true);
    lv_textarea_set_max_length(t, FAV_NAME_MAX - 1);
    lv_obj_set_size(t, 500, 60);
    lv_obj_set_pos(t, 16, 82);
    lv_obj_set_style_text_font(t, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(t, lv_color_hex(C_TEXT), 0);
    lv_obj_set_style_bg_color(t, lv_color_hex(C_OFF), 0);
    lv_obj_set_style_border_width(t, 0, 0);
    lv_obj_set_style_border_color(t, lv_color_hex(C_TEXT), LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_textarea_set_text(t, name);
    s_ask.error = ui_label(p, &lv_font_montserrat_20, C_WAIT, LV_ALIGN_TOP_LEFT, 532, 76, 256);
    lv_label_set_long_mode(s_ask.error, LV_LABEL_LONG_WRAP);
    lv_obj_t *k = lv_keyboard_create(p);
    lv_obj_set_size(k, LCD_W, 320);
    lv_obj_set_style_bg_color(k, lv_color_black(), 0);
    lv_obj_set_style_text_font(k, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(k, lv_color_hex(C_TEXT), LV_PART_ITEMS);
    lv_obj_set_style_bg_color(k, lv_color_hex(C_OFF), LV_PART_ITEMS);
    lv_obj_set_style_bg_color(k, lv_color_hex(C_FX), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(k, lv_color_hex(C_FX), LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_text_color(k, lv_color_hex(C_TEXT), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_shadow_width(k, 0, LV_PART_ITEMS);
    lv_keyboard_set_textarea(k, t);
    lv_obj_add_event_cb(k, on_ask, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(k, on_ask, LV_EVENT_CANCEL, NULL);
}

// ---- an effect's page: its icon beside the title, with what kind it is below

lv_obj_t *ui_effect_panel(const char *title, const char *kind, uint8_t cat, int w, lv_obj_t **kind_obj)
{
    lv_obj_t *p = ui_panel(""), *head = lv_obj_create(p), *i = lv_img_create(head);
    lv_obj_set_pos(head, 0, 0);
    lv_obj_set_size(head, 72 + w + 8, 70);
    lv_obj_set_style_bg_color(head, lv_color_hex(ui_fx_color(cat)), 0);
    lv_obj_set_style_border_width(head, 0, 0);
    lv_obj_set_style_radius(head, 4, 0);
    lv_obj_set_style_pad_all(head, 0, 0);
    lv_obj_clear_flag(head, LV_OBJ_FLAG_SCROLLABLE);
    lv_img_set_src(i, &FX_ICON[cat & 15]);
    lv_obj_set_pos(i, 12, 11);
    lv_obj_set_style_img_recolor_opa(i, LV_OPA_COVER, 0);
    lv_obj_set_style_img_recolor(i, lv_color_black(), 0);
    lv_obj_t *t = ui_label(head, &lv_font_montserrat_28, 0, LV_ALIGN_TOP_LEFT, 72, 6, w), *k = ui_label(head, &lv_font_montserrat_20, 0, LV_ALIGN_TOP_LEFT, 72, 40, w);
    lv_obj_set_height(t, 34);
    lv_label_set_text(t, title);
    lv_obj_set_height(k, 26);
    lv_label_set_text(k, kind);
    if (kind_obj) *kind_obj = k;
    return p;
}

void ui_effect_say(lv_obj_t *k, uint32_t color, const char *kind, const char *note)
{
    const char *say = note[0] ? note : kind;
    if (strcmp(lv_label_get_text(k), say) == 0) return;
    lv_label_set_text(k, say);
    lv_obj_t *head = lv_obj_get_parent(k);
    const lv_color_t ink = note[0] ? lv_color_white() : lv_color_black();
    lv_obj_set_style_bg_color(head, lv_color_hex(note[0] ? 0x8E1B1B : color), 0);
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(head); i++) {
        lv_obj_set_style_text_color(lv_obj_get_child(head, i), ink, 0);
        lv_obj_set_style_img_recolor(lv_obj_get_child(head, i), ink, 0);
    }
}

void ui_on_off(lv_obj_t *p, bool on, uint32_t color, lv_event_cb_t cb)
{
    lv_obj_t *b = ui_button(p, on ? "ON" : "OFF", LV_ALIGN_TOP_RIGHT, -144, 6, cb, !on, NULL);
    lv_obj_set_style_bg_color(b, lv_color_hex(on ? color : C_OFF), 0);
    lv_obj_set_style_text_color(lv_obj_get_child(b, 0), lv_color_hex(on ? 0 : C_TEXT), 0);
}

void ui_item_color(lv_obj_t *item, uint32_t color)
{
    lv_obj_set_style_border_side(item, LV_BORDER_SIDE_LEFT, 0);
    lv_obj_set_style_border_width(item, 8, 0);
    lv_obj_set_style_border_color(item, lv_color_hex(color), 0);
    lv_obj_set_style_pad_ver(item, 6, 0);        // the border counts at the top and bottom too
}

// ---- setlists and songs

static void on_song(lv_event_t *e)
{
    int set, pos;
    stage_where(&set, &pos);
    stage_goto(set, DATA(e));
    ui_close();
}

static void open_sets(void);

static void on_sets(lv_event_t *e)
{
    (void)e;
    open_sets();
}

static void open_songs(void)
{
    int set, pos;
    stage_where(&set, &pos);
    stage_lock();
    ui_list(set < 0 ? "All songs" : lib.set[set].name);
    int n = set < 0 ? lib.songs : lib.set[set].count, num = 0;
    ui_item(LV_SYMBOL_LIST "  Other setlists", false, on_sets, 0);
    for (int i = 0; i < n; i++) {
        const song_t *s = set < 0 ? &lib.song[i] : lib_song(lib.set[set].song[i]);
        char t[64];
        if (s) snprintf(t, sizeof(t), "%d.  %s", ++num, s->name);
        else strcpy(t, "Break");
        ui_item(t, i == pos, on_song, i);
    }
    stage_unlock();
}

static void on_set(lv_event_t *e)
{
    stage_goto(DATA(e), 0);
    open_songs();
}

static void open_sets(void)
{
    int set, pos;
    stage_where(&set, &pos);
    stage_lock();
    ui_list("Setlists");
    for (int i = 0; i < lib.sets; i++) ui_item(lib.set[i].name, i == set, on_set, i);
    ui_item("All songs", set < 0, on_set, -1);
    stage_unlock();
}

// ---- choosing a sound: for a role (0-3) or a part (16 + part)

static int s_pick;

static void on_tone(lv_event_t *e)
{
    stage_lock();
    if (s_pick < ROLES) lib.role[s_pick] = DATA(e);
    else stage_set_tone(s_pick - 16, DATA(e));
    stage_edited();
    stage_unlock();
    ui_close();
}

static void open_tones(int pick)
{
    char t[96];
    s_pick = pick;
    stage_lock();
    const song_t *s = stage_song();
    uint16_t now = 0;
    if (pick < ROLES) {
        now = lib.role[pick];
        snprintf(t, sizeof(t), "Sound for every %s part", ROLE_NAME[pick]);
    } else if (s && pick - 16 < s->parts) {
        now = s->part[pick - 16].tone;
        snprintf(t, sizeof(t), "Sound for %s", s->part[pick - 16].name);
    }
    ui_list(t);
    if (pick >= 16 && s) {
        uint8_t role = s->part[pick - 16].role;
        const tone_t *d = lib_tone(lib.role[role]);
        snprintf(t, sizeof(t), "Same as other %s parts (%s)", ROLE_NAME[role], d ? d->name : "none yet");
        ui_item(t, now == 0, on_tone, 0);
        ui_item("No sound yet", now == TONE_NONE, on_tone, TONE_NONE);
    }
    if (lib.tones == 0) ui_heading("No sounds yet. Use Menu > Sounds > Copy the pedal's presets.");
    uint8_t at[MAX_TONES];
    lib_tone_order(at);
    for (int i = 0; i < lib.tones; i++) {
        const tone_t *o = &lib.tone[at[i]];
        if (!o->amp) ui_item(o->name, o->id == now, on_tone, o->id);
    }
    stage_unlock();
}

static void on_role(lv_event_t *e) { open_tones(DATA(e)); }

static void on_copy(lv_event_t *e)
{
    (void)e;
    stage_copy_presets();
    ui_close();                       // the result shows at the top of the stage view
}

static void open_sounds(void)
{
    char t[80];
    stage_lock();
    ui_list("Sounds");
    ui_item(LV_SYMBOL_DOWNLOAD "  Copy the pedal's presets", false, on_copy, 0);
    ui_heading("A preset replaces the sound that has the same name here.");
    ui_heading("Used by every part that follows its kind");
    for (int r = 0; r < ROLES; r++) {
        const tone_t *d = lib_tone(lib.role[r]);
        snprintf(t, sizeof(t), "%s:  %s", ROLE_NAME[r], d ? d->name : r == ROLE_CLEAN ? "not chosen" : "same as Clean");
        ui_item(t, false, on_role, r);
    }
    stage_unlock();
}

// ---- editing a button

static const uint8_t EFFECTS[] = { FX_DELAY, FX_REVERB, FX_MOD1, FX_MOD2, FX_DRIVE, FX_BOOST, FX_PITCH, FX_FILTER,
                                   FX_COMP, FX_EQ, FX_FREEZE, FX_FEEDBACK, FX_EXT };

static void on_job(lv_event_t *e)        // data = type << 8 | arg, or -1 for the standard layout
{
    stage_lock();
    song_t *s = stage_song();
    if (s) {
        btn_t b[SONG_BUTTONS];
        song_buttons(s, b);
        b[s_edit_box] = (btn_t){ (uint8_t)(DATA(e) >> 8), (uint8_t)DATA(e) };
        s->own_buttons = DATA(e) >= 0;
        if (s->own_buttons) memcpy(s->button, b, sizeof(b));
        stage_edited();
    }
    stage_unlock();
    ui_close();
}

static void open_jobs(lv_event_t *e)
{
    (void)e;
    char t[64];
    stage_lock();
    const song_t *s = stage_song();
    if (s) {
        btn_t b[SONG_BUTTONS];
        song_buttons(s, b);
        const btn_t now = b[s_edit_box];
        ui_list("What should this button do?");
        for (int p = 0; p < s->parts; p++) {
            snprintf(t, sizeof(t), "Part:  %s", s->part[p].name);
            ui_item(t, now.type == BTN_PART && now.arg == p, on_job, BTN_PART << 8 | p);
        }
        ui_item("Tap tempo", now.type == BTN_TAP, on_job, BTN_TAP << 8);
        ui_item("Beat 1:  tremolos start when you press it", now.type == BTN_ONE, on_job, BTN_ONE << 8);
        for (size_t i = 0; i < sizeof(EFFECTS); i++) {
            snprintf(t, sizeof(t), "%s on / off", fx_category_name(EFFECTS[i]));
            ui_item(t, now.type == BTN_TOGGLE && now.arg == EFFECTS[i], on_job, BTN_TOGGLE << 8 | EFFECTS[i]);
        }
        for (size_t i = 0; i < sizeof(EFFECTS); i++) {
            snprintf(t, sizeof(t), "%s only while held", fx_category_name(EFFECTS[i]));
            ui_item(t, now.type == BTN_HOLD && now.arg == EFFECTS[i], on_job, BTN_HOLD << 8 | EFFECTS[i]);
        }
        ui_item("Nothing", now.type == BTN_NONE, on_job, BTN_NONE << 8);
        ui_item("Standard layout for this song", false, on_job, -1);
    }
    stage_unlock();
}

static void on_div(lv_event_t *e)
{
    stage_lock();
    song_t *s = stage_song();
    if (s) {
        s->delay_div = DATA(e);
        stage_edited();
    }
    stage_unlock();
    ui_close();
}

static void on_keep_bpm(lv_event_t *e)
{
    stage_lock();
    song_t *s = stage_song();
    if (s) {
        s->bpm_x10 = DATA(e);
        stage_edited();
    }
    stage_unlock();
    ui_close();
}

static void on_part_sound(lv_event_t *e) { open_tones(16 + DATA(e)); }

static void adjust(int box)              // sliders for what this button plays or switches
{
    stage_view_t v;
    stage_view(&v);
    const int block = stage_box_block(box);
    if (block >= 0) page_block(block);
    else if (v.box[box].type == BTN_PART && !v.box[box].dim) page_part();
}

static void on_adjust(lv_event_t *e)
{
    stage_view_t v;
    stage_view(&v);
    if (v.box[s_edit_box].type == BTN_PART && !v.box[s_edit_box].on) {
        stage_button(s_edit_box, true);          // you adjust what you hear
        stage_button(s_edit_box, false);
    }
    (void)e;
    adjust(s_edit_box);
}

static void open_button(int box);
static void on_late(lv_event_t *e)       // the list stays, to go on until it feels right
{
    stage_one_late((int)DATA(e));
    open_button(s_edit_box);
}

static void open_button(int box)
{
    char t[96];
    stage_view_t v;
    stage_view(&v);
    s_edit_box = box;
    const int late = stage_one_late(0);
    stage_lock();
    const song_t *s = stage_song();
    if (s) {
        btn_t b[SONG_BUTTONS];
        song_buttons(s, b);
        const btn_t now = b[box];
        snprintf(t, sizeof(t), "%s", v.box[box].label[0] ? v.box[box].label : "Empty button");
        ui_list(t);
        if (now.type == BTN_PART && now.arg < s->parts) {
            snprintf(t, sizeof(t), LV_SYMBOL_AUDIO "  Sound:  %s", v.box[box].sub);
            ui_item(t, false, on_part_sound, now.arg);
        }
        if ((now.type == BTN_PART && now.arg < s->parts) || now.type == BTN_TOGGLE || now.type == BTN_HOLD) {
            ui_item(LV_SYMBOL_EDIT "  Adjust the settings", false, on_adjust, 0);
        }
        ui_item(LV_SYMBOL_SETTINGS "  Change what this button does", false, open_jobs, 0);
        if (now.type == BTN_TAP && v.tapped && v.bpm_x10 != s->bpm_x10) {
            snprintf(t, sizeof(t), LV_SYMBOL_SAVE "  Keep %d BPM for this song", (v.bpm_x10 + 5) / 10);
            ui_item(t, false, on_keep_bpm, v.bpm_x10);
        }
        if (now.type == BTN_ONE) {
            if (late) snprintf(t, sizeof(t), "Tremolos start %d ms after beat 1", late);
            else strcpy(t, "Tremolos start right on beat 1");
            ui_heading(t);
            ui_item(LV_SYMBOL_RIGHT "  Later (+10 ms)", false, on_late, 10);
            ui_item(LV_SYMBOL_LEFT "  Earlier (-10 ms)", false, on_late, -10);
        }
        if (now.type == BTN_TAP || ((now.type == BTN_TOGGLE || now.type == BTN_HOLD) && now.arg == FX_DELAY)) {
            snprintf(t, sizeof(t), "Delay time in this song (%d BPM)", (v.bpm_x10 + 5) / 10);
            ui_heading(t);
            for (int d = 0; d < TONE_DIVS; d++) ui_item(TONE_DIV_NAME[d], d == s->delay_div, on_div, d);
        }
    }
    stage_unlock();
}

// ---- menu

static void on_update(lv_event_t *e)
{
    (void)e;
    board_download_mode();
}

static void open_update(void)
{
    ui_list("Update from a PC");
    ui_heading("1.  Switch off the 9 V supply and unplug the cable from the pedal.");
    ui_heading("2.  Plug that end into the PC. This screen starts up again.");
    ui_heading("3.  Come back here and press the button. The screen goes dark.");
    ui_item(LV_SYMBOL_USB "  Ready: the PC is connected", false, on_update, 0);
}

static void open_mode(void);
static void on_mode(lv_event_t *e)
{
    stage_mode_set(DATA(e));
    open_mode();
}

static void open_mode(void)              // the pedal's audio mode
{
    int want, is;
    orl_status_t st;
    orl_get_status(&st);
    stage_mode(&want, &is);
    ui_list("Latency");
    if (is < 0) {
        ui_heading(st.link == ORL_READY ? "This pedal firmware works one way only." : "Connect the pedal to choose.");
        if (st.link == ORL_READY) ui_heading("The web page can start a test firmware that has both, under More.");
        return;
    }
    if (want < 0) want = is;
    ui_item("Low Latency", want == 0, on_mode, 0);
    ui_heading("The quickest answer to your playing. For sounds with few effects.");
    ui_item("High Headroom", want == 1, on_mode, 1);
    ui_heading("Less CPU: room for more effects. The sound comes about 3 ms later.");
    ui_heading("For every sound. The pedal is silent for a moment while it changes.");
}

static void on_menu_item(lv_event_t *e)
{
    switch (DATA(e)) {
    case 0: open_sets(); break;
    case 1: open_songs(); break;
    case 2: open_sounds(); break;
    case 4: open_update(); break;
    case 5: page_master(); break;
    case 12: page_input(); break;
    case 13: open_mode(); break;
    case 6:
        orl_tuner(true);                 // the pedal starts it and the page follows
        ui_close();
        break;
    case 7: page_part(); break;
    case 8: page_wifi(); break;
    case 9: page_pedals(); break;
    case 10:
        stage_jam(stage_jamming() ? -1 : stage_jam_board());
        ui_close();
        break;
    case 11:
        foot_learn_extra();
        ui_close();
        break;
    default:
        foot_learn(true);
        ui_close();
    }
}

static void on_menu(lv_event_t *e)
{
    (void)e;
    if (foot_learning()) {               // the button reads "Cancel" or "Done" then
        foot_learn(false);
        return;
    }
    ui_list("Menu");
    const bool jam = stage_jamming();
    ui_item(jam ? LV_SYMBOL_LEFT "  Song mode" : LV_SYMBOL_SHUFFLE "  Jam mode", false, on_menu_item, 10);
    ui_item(LV_SYMBOL_LIST "  Setlists", false, on_menu_item, 0);
    ui_item(LV_SYMBOL_RIGHT "  Songs in this setlist", false, on_menu_item, 1);
    ui_item(LV_SYMBOL_VOLUME_MAX "  Volume and EQ", false, on_menu_item, 5);
    ui_item(LV_SYMBOL_VOLUME_MID "  Input level", false, on_menu_item, 12);
    ui_item(LV_SYMBOL_REFRESH "  Latency", false, on_menu_item, 13);
    if (!jam) ui_item(LV_SYMBOL_EDIT "  Adjust the part you're playing", false, on_menu_item, 7);
    ui_item(LV_SYMBOL_BELL "  Tuner", false, on_menu_item, 6);
    ui_item(LV_SYMBOL_AUDIO "  Sounds", false, on_menu_item, 2);
    ui_item(LV_SYMBOL_WIFI "  WiFi and web page", false, on_menu_item, 8);
    ui_item(LV_SYMBOL_UP "  Expression pedals: test", false, on_menu_item, 9);
    ui_item(LV_SYMBOL_SETTINGS "  Learn footswitches", false, on_menu_item, 3);
    ui_item(LV_SYMBOL_PLUS "  Learn the two extra footswitches", false, on_menu_item, 11);
    ui_item(LV_SYMBOL_USB "  Update from a PC", false, on_menu_item, 4);
}

static void on_edit(lv_event_t *e)
{
    (void)e;
    s_edit = !s_edit;
    s_force = true;
}

static void on_box(lv_event_t *e)
{
    const lv_event_code_t c = lv_event_get_code(e);
    if (s_edit) {
        if (c == LV_EVENT_CLICKED) open_button(DATA(e));
    } else if (c == LV_EVENT_LONG_PRESSED) {
        stage_view_t v;
        stage_view(&v);
        if (v.box[DATA(e)].type == BTN_TOGGLE) stage_button(DATA(e), true);      // undo what the press did
        if (v.box[DATA(e)].type == BTN_TOGGLE || v.box[DATA(e)].type == BTN_PART) adjust(DATA(e));
    } else if (c == LV_EVENT_PRESSED) {
        stage_button(DATA(e), true);
    } else if (c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) {
        stage_button(DATA(e), false);
    }
}

// ---- refresh

void ui_nav(bool next, bool down)
{
    if (down) {
        s_nav_at = esp_timer_get_time();
        s_nav = next ? 1 : -1;
    } else if (s_nav == (next ? 1 : -1)) {
        s_nav = 0;
        stage_step(next ? 1 : -1);
    }
}

static void draw_box(int i, const stage_box_t *b)
{
    uint32_t bg = b->wait ? C_WAIT : b->dim ? C_DIM : !b->on ? C_OFF : b->type == BTN_PART ? C_PLAY : C_FX;
    lv_obj_set_style_bg_color(s_box[i], lv_color_hex(bg), 0);
    lv_obj_set_style_border_width(s_box[i], s_edit ? 3 : 0, 0);
    lv_obj_set_style_text_color(s_label[i], lv_color_hex(b->dim ? C_FAINT : C_TEXT), 0);
    lv_label_set_text(s_label[i], b->label);
    lv_label_set_text(s_sub[i], b->sub);
}

static void refresh(lv_timer_t *timer)
{
    (void)timer;
    static stage_view_t v, old;
    static const char *old_learn;
    static bool old_sw = true;

    int nav = s_nav;
    if (nav && esp_timer_get_time() - s_nav_at > LONG_US) {
        s_nav = 0;
        if (nav < 0) open_songs();
        else orl_tuner(true);
    }

    stage_view(&v);
    pages_refresh(&v);
    jam_refresh(&v);
    jam_edit_refresh(&v);
    const char *learn = foot_learning();
    exp_refresh(s_box, !s_edit && !learn);       // to change a square it has to be seen
    const bool sw = board_switches_ok();
    static net_state_t old_net;
    net_info_t net;
    net_get(&net);
    const bool all = s_force || learn != old_learn || sw != old_sw || net.state != old_net;
    old_net = net.state;
    if (!all && memcmp(&v, &old, sizeof(v)) == 0) return;
    s_force = false;
    old_learn = learn;
    old_sw = sw;

    if (all || strcmp(v.note, old.note) != 0) {
        lv_label_set_text(s_note, !sw ? "Footswitch board not found" : s_edit ? "Editing: tap a button to change it" : v.note);
    }
    if (all || strcmp(v.title, old.title) != 0) {
        char t[64];
        snprintf(t, sizeof(t), "%s%s", learn ? "Press: " : "", learn ? learn : v.title);
        const lv_coord_t w = lv_txt_get_width(t, strlen(t), &lv_font_montserrat_48, 0, LV_TEXT_FLAG_NONE);
        lv_obj_set_style_text_font(s_title, w > TITLE_W ? &lv_font_montserrat_28 : &lv_font_montserrat_48, 0);
        lv_obj_set_style_pad_top(s_title, w > TITLE_W ? 12 : 0, 0);
        lv_label_set_text(s_title, t);
    }
    if (all || strcmp(v.pos, old.pos) != 0) lv_label_set_text_fmt(s_pos, "%s%s", net.state == NET_OFF ? "" : LV_SYMBOL_WIFI "  ", v.pos);
    if (all || v.bpm_x10 != old.bpm_x10) {
        if (v.bpm_x10) lv_label_set_text_fmt(s_bpm, "%d BPM", (v.bpm_x10 + 5) / 10);
        else lv_label_set_text(s_bpm, "");
    }
    if (all || v.beat != old.beat) lv_obj_set_style_bg_color(s_beat, lv_color_hex(v.beat ? C_WAIT : 0), 0);
    if (all || strcmp(v.next, old.next) != 0) lv_label_set_text(s_next, v.next);
    for (int i = 0; i < SONG_BUTTONS; i++) {
        if (all || memcmp(&v.box[i], &old.box[i], sizeof(v.box[i])) != 0) draw_box(i, &v.box[i]);
    }
    if (all) {
        lv_label_set_text(s_menu_label, !learn ? LV_SYMBOL_LIST "  Menu" : foot_learn_done() ? LV_SYMBOL_OK "  Done" : LV_SYMBOL_CLOSE "  Cancel");
        lv_label_set_text(s_edit_label, s_edit ? LV_SYMBOL_OK "  Done" : LV_SYMBOL_EDIT "  Edit");
        lv_obj_set_style_bg_color(s_edit_btn, lv_color_hex(s_edit ? C_WAIT : C_OFF), 0);
    }
    old = v;
}

void ui_build(void)
{
    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    s_note = ui_label(scr, &lv_font_montserrat_20, C_SOFT, LV_ALIGN_TOP_LEFT, 12, 6, 660);
    s_pos = ui_label(scr, &lv_font_montserrat_20, C_SOFT, LV_ALIGN_TOP_RIGHT, -12, 6, 0);
    s_title = ui_label(scr, &lv_font_montserrat_48, C_TEXT, LV_ALIGN_TOP_LEFT, 12, 34, TITLE_W);
    lv_obj_set_height(s_title, 56);
    s_bpm = ui_label(scr, &lv_font_montserrat_28, C_TEXT, LV_ALIGN_TOP_RIGHT, -12, 48, 0);
    s_beat = lv_obj_create(scr);
    lv_obj_set_size(s_beat, 16, 16);
    lv_obj_align(s_beat, LV_ALIGN_TOP_RIGHT, -150, 56);
    lv_obj_set_style_radius(s_beat, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(s_beat, 0, 0);
    lv_obj_clear_flag(s_beat, LV_OBJ_FLAG_SCROLLABLE);

    for (int i = 0; i < SONG_BUTTONS; i++) {
        lv_obj_t *b = s_box[i] = lv_obj_create(scr);
        lv_obj_set_size(b, BOX_W, BOX_H);
        lv_obj_set_pos(b, 12 + (i % 3) * 262, 100 + (i / 3) * 150);
        lv_obj_set_style_border_width(b, 0, 0);
        lv_obj_set_style_border_color(b, lv_color_hex(C_WAIT), 0);
        lv_obj_set_style_radius(b, 10, 0);
        lv_obj_set_style_pad_all(b, 12, 0);
        lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(b, on_box, LV_EVENT_ALL, (void *)(intptr_t)i);
        s_label[i] = ui_label(b, &lv_font_montserrat_28, C_TEXT, LV_ALIGN_TOP_LEFT, 0, 0, 226);
        lv_obj_set_height(s_label[i], 68);       // two lines
        s_sub[i] = ui_label(b, &lv_font_montserrat_20, C_SOFT, LV_ALIGN_BOTTOM_LEFT, 0, 0, 226);
        lv_obj_set_height(s_sub[i], 24);
    }
    exp_build(scr, BOX_W, BOX_H);

    ui_button(scr, LV_SYMBOL_LIST "  Menu", LV_ALIGN_BOTTOM_LEFT, 12, -10, on_menu, 0, &s_menu_label);
    s_next = ui_label(scr, &lv_font_montserrat_28, C_SOFT, LV_ALIGN_BOTTOM_MID, 0, -24, 500);
    lv_obj_set_height(s_next, 34);
    lv_obj_set_style_text_align(s_next, LV_TEXT_ALIGN_CENTER, 0);
    s_edit_btn = ui_button(scr, "", LV_ALIGN_BOTTOM_RIGHT, -12, -10, on_edit, 0, &s_edit_label);

    jam_build_view(on_menu);

    s_force = true;
    lv_timer_create(refresh, 20, NULL);
}
