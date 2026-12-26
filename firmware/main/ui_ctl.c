// An effect's controls as tall bars side by side, to drag up and down with a finger. The look is that of the block editor
// of buzzyc's TonexOneController-OpenRig. It has the four main settings; here a page takes as many as there are.
#include <stdio.h>
#include <string.h>

#include "ui_parts.h"

#define TOP      78
#define TABS_H   44
#define BOTTOM   402                     // buttons below it
#define ONE_PAGE 8                       // up to so many controls need no second page

typedef struct { lv_obj_t *box, *fill, *name, *value; const lv_font_t *font; int y, from; } col_t;
static struct {
    lv_obj_t *panel, *cols, *tab[4];
    orl_state_t st;
    int block, page, pages, n;
    uint32_t who, color;
    const char *tempo;
    const lv_font_t *name_font;          // one for all the names of a page
    void (*set)(int field, uint8_t value);
    ctl_t ctl[CTL_MAX];
    uint8_t at[CTL_MAX];                 // which of them are on this page
    col_t col[CTL_MAX];
} s;

static int height(void) { return BOTTOM - TOP - (s.pages > 1 ? TABS_H + 6 : 0); }

static const char *follows(const ctl_t *c)       // the tempo sets it, says this; NULL = the player does
{
    static char t[20];
    if (c->field != TWEAK_P0) return NULL;
    if (s.tempo) return s.tempo;
    const uint8_t div = ctl_get(&s.st, s.block, TWEAK_DIV);
    if (!div) return NULL;
    ctl_text(&s.st, s.block, TWEAK_DIV, div, t, sizeof(t));
    return t;
}

static void show(int k)
{
    const ctl_t *c = &s.ctl[s.at[k]];
    col_t *o = &s.col[k];
    if (!o->fill) return;
    const int h = height(), v = ctl_get(&s.st, s.block, c->field);
    const char *tempo = follows(c);
    int y0 = h - h * v / 127, y1 = h;
    char t[24];
    if (c->mid) {                        // from the middle up or down, with a line where that is
        const int m = h - h * 64 / 127;
        y1 = LV_MAX(y0, m) + 2;
        y0 = LV_MIN(y0, m) - 2;
    }
    if (tempo) y0 = y1 = h;
    lv_obj_set_pos(o->fill, 0, y0);
    lv_obj_set_height(o->fill, y1 - y0);
    if (tempo) snprintf(t, sizeof(t), "%s", tempo);
    else ctl_text(&s.st, s.block, c->field, (uint8_t)v, t, sizeof(t));
    if (strcmp(lv_label_get_text(o->value), t) != 0) lv_label_set_text(o->value, t);
    const int line = o->font->line_height, text_y = h - 12 - line;
    const bool over = y0 <= text_y + 4 && y1 >= h;               // dark on the colour, else light, and above a low bar
    lv_obj_align(o->value, LV_ALIGN_BOTTOM_LEFT, 0, over || c->mid || y0 >= h ? -12 : LV_MIN(-12, y0 - h - 2));
    lv_obj_set_style_text_color(o->value, lv_color_hex(tempo ? C_SOFT : over ? 0 : C_TEXT), 0);
    lv_obj_set_style_text_color(o->name, lv_color_hex(y0 <= 22 && y1 > 22 ? 0 : C_TEXT), 0);
}

static void give(int k, int v)
{
    const ctl_t *c = &s.ctl[s.at[k]];
    if (v == ctl_get(&s.st, s.block, c->field) || !ctl_set(&s.st, s.block, c->field, (uint8_t)v)) return;
    s.set(c->field, (uint8_t)v);
    show(k);
}

static void on_drag(lv_event_t *e)       // relative, so that a touch alone never makes it jump. The full height is the full range
{
    const int k = DATA(e);
    const ctl_t *c = &s.ctl[s.at[k]];
    const lv_event_code_t code = lv_event_get_code(e);
    lv_point_t p;
    if ((code != LV_EVENT_PRESSED && code != LV_EVENT_PRESSING) || follows(c)) return;
    lv_indev_get_point(lv_indev_get_act(), &p);
    if (code == LV_EVENT_PRESSED) {
        s.col[k].y = p.y;
        s.col[k].from = ctl_get(&s.st, s.block, c->field);
        return;
    }
    const int most = c->n ? c->n - 1 : 127, by = (s.col[k].y - p.y) * 127 / height();
    const int v = s.col[k].from + (c->n ? by * c->n / 127 : by);
    give(k, LV_CLAMP(c->lo, v, most));
}

static void build(void *panel);

static void on_pick(lv_event_t *e)       // data: the column << 8 | the choice
{
    const int k = DATA(e) >> 8, v = DATA(e) & 255;
    const ctl_t *c = &s.ctl[s.at[k]];
    if (v == ctl_get(&s.st, s.block, c->field) || !ctl_set(&s.st, s.block, c->field, (uint8_t)v)) return;
    s.set(c->field, (uint8_t)v);
    lv_async_call(build, s.panel);       // others may depend on it. Not at once: this is one of its events
}

static void on_tab(lv_event_t *e)
{
    s.page = DATA(e);
    lv_async_call(build, s.panel);
}

static const lv_font_t *fit(const char *text, int w)
{
    return lv_txt_get_width(text, strlen(text), &lv_font_montserrat_28, 0, LV_TEXT_FLAG_NONE) <= w ? &lv_font_montserrat_28 : &lv_font_montserrat_20;
}

static const lv_font_t *value_font(const ctl_t *c, int w)       // that the widest value fits in
{
    static const lv_font_t *const FONT[] = { &lv_font_montserrat_48, &lv_font_montserrat_28, &lv_font_montserrat_20 };
    char t[24];
    int f = w >= 150 && !c->n ? 0 : 1;
    for (int v = c->lo; v <= (c->n ? c->n - 1 : 127) && f < 2; v += c->n ? 1 : 5) {
        ctl_text(&s.st, s.block, c->field, (uint8_t)v, t, sizeof(t));
        while (f < 2 && lv_txt_get_width(t, strlen(t), FONT[f], 0, LV_TEXT_FLAG_NONE) > w - 6) f++;
    }
    return FONT[f];
}

static lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h, uint32_t color, int radius)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_set_style_pad_all(o, 0, 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

static void column(int k, int x, int w)
{
    const ctl_t *c = &s.ctl[s.at[k]];
    const int h = height();
    col_t *o = &s.col[k];
    memset(o, 0, sizeof(*o));
    o->box = box(s.cols, x, 0, w, h, C_OFF, 4);
    if (!c->n || c->n > 7) {
        o->fill = box(o->box, 0, h, w, 0, s.color, 0);
        lv_obj_clear_flag(o->fill, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(o->box, on_drag, LV_EVENT_ALL, (void *)(intptr_t)k);
    }
    o->name = ui_label(o->box, s.name_font, C_TEXT, LV_ALIGN_TOP_LEFT, 0, 8, w);
    lv_label_set_long_mode(o->name, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_align(o->name, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(o->name, c->name);
    if (o->fill) {
        o->font = value_font(c, w);
        o->value = ui_label(o->box, o->font, C_TEXT, LV_ALIGN_BOTTOM_LEFT, 0, -12, w);
        lv_label_set_long_mode(o->value, LV_LABEL_LONG_CLIP);
        lv_obj_set_style_text_align(o->value, LV_TEXT_ALIGN_CENTER, 0);
        show(k);
        return;
    }
    const int top = 44, each = (h - top) / c->n, now = ctl_get(&s.st, s.block, c->field);
    for (int i = 0; i < c->n; i++) {     // a choice: all there is, one below the other
        char t[24];
        ctl_text(&s.st, s.block, c->field, (uint8_t)i, t, sizeof(t));
        lv_obj_t *b = box(o->box, 4, top + i * each, w - 8, each - 4, i == now ? s.color : C_DIM, 6);
        lv_obj_add_event_cb(b, on_pick, LV_EVENT_CLICKED, (void *)(intptr_t)(k << 8 | i));
        lv_obj_t *l = ui_label(b, w >= 150 && each >= 60 ? fit(t, w - 16) : &lv_font_montserrat_20, i == now ? 0 : C_TEXT, LV_ALIGN_CENTER, 0, 0, w - 12);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_long_mode(l, each >= 60 ? LV_LABEL_LONG_WRAP : LV_LABEL_LONG_CLIP);
        lv_label_set_text(l, t);
    }
}

static void list(bool fav)
{
    s.n = ctl_list(&s.st, s.block, stage_more(), s.ctl);
    int to = 0;
    for (int i = 0; i < s.n; i++) if (!fav || !s.ctl[i].shared) s.ctl[to++] = s.ctl[i];
    s.n = to;
    s.pages = 1;
    for (int i = 0; i < s.n; i++) s.pages = LV_MAX(s.pages, s.ctl[i].page + 1);
    if (s.pages == 2 && s.n <= ONE_PAGE) {
        for (int i = 0; i < s.n; i++) s.ctl[i].page = 0;
        s.pages = 1;
    }
    bool any[4] = { false };             // a graphic EQ has no Frequency and no Width
    for (int i = 0; i < s.n; i++) any[s.ctl[i].page & 3] = true;
    if (s.page >= 4 || !any[s.page]) s.page = 0;
}

static bool s_fav;
static void build(void *panel)
{
    if (ui_open() != panel || s.panel != panel) return;          // closed meanwhile
    list(s_fav);
    int n = 0;
    if (s.cols) lv_obj_del(s.cols);
    s.cols = box(panel, 0, BOTTOM - height(), LCD_W, height(), 0, 0);
    for (int i = 0; i < 4; i++) {
        if (s.tab[i]) lv_obj_del(s.tab[i]);
        s.tab[i] = NULL;
    }
    int tabs = 0, x = 8;
    for (int p = 0; p < 4 && s.pages > 1; p++) for (int i = 0; i < s.n; i++) if (s.ctl[i].page == p) { tabs++; break; }
    for (int p = 0; p < 4 && s.pages > 1; p++) {
        bool any = false;
        for (int i = 0; i < s.n; i++) any |= s.ctl[i].page == p;
        if (!any) continue;
        const int w = (LCD_W - 16 + 6) / tabs - 6;
        s.tab[p] = box(panel, x, TOP, w, TABS_H, p == s.page ? s.color : C_DIM, 6);
        lv_obj_add_event_cb(s.tab[p], on_tab, LV_EVENT_CLICKED, (void *)(intptr_t)p);
        lv_label_set_text(ui_label(s.tab[p], &lv_font_montserrat_20, p == s.page ? 0 : C_TEXT, LV_ALIGN_CENTER, 0, 0, 0), ctl_page_name(&s.st, s.block, p));
        x += w + 6;
    }
    for (int i = 0; i < s.n; i++) if (s.ctl[i].page == s.page) s.at[n++] = (uint8_t)i;
    s.name_font = &lv_font_montserrat_28;
    for (int k = 0; k < n; k++) if (fit(s.ctl[s.at[k]].name, (LCD_W - 10) / n - 12) != s.name_font) s.name_font = &lv_font_montserrat_20;
    for (int k = 0; k < n; k++) {
        const int x0 = 8 + k * (LCD_W - 10) / n;
        column(k, x0, 8 + (k + 1) * (LCD_W - 10) / n - 6 - x0);
    }
    if (!n) lv_label_set_text(ui_label(s.cols, &lv_font_montserrat_28, C_SOFT, LV_ALIGN_CENTER, 0, 0, 0), "Nothing to set here");
}

const orl_state_t *ui_controls_state(void) { return &s.st; }

void ui_controls(lv_obj_t *panel, const orl_state_t *st, int block, uint32_t who, bool fav, const char *tempo, uint32_t color, void (*set)(int, uint8_t))
{
    who = who << 8 | (uint32_t)block << 1 | fav;
    if (who != s.who) s.page = 0;
    s.who = who;
    s.panel = panel;
    s.cols = NULL;                       // went with the panel before
    memset(s.tab, 0, sizeof(s.tab));
    s.st = *st;
    s.block = block;
    s.tempo = tempo;
    s.color = color;
    s.set = set;
    s_fav = fav;
    build(panel);
}
