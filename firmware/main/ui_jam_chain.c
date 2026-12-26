// Jam mode's other view: what the signal goes through, in order, with the number of the footswitch on each effect.
// The look is that of the stage screen of buzzyc's TonexOneController-OpenRig. One object that draws it all: the
// chain changes its shape with every amp preset.
#include <stdio.h>
#include <string.h>

#include "ui_parts.h"

extern const lv_img_dsc_t FX_ICON[17], FX_ICON_SMALL[17];        // fx_icons.c

#define TOP     58                       // of the object on the screen; all below is measured in it
#define C_BIG   0xFF9F1C                 // the amp preset's number
#define C_WIRE  0x6A737D
#define C_NO    0x8E1B1B
#define BARS    5
#define BAR_Y   84
#define ROW1    132                      // before the amps, and the amps
#define PATH_H  72
#define TILE_H  108
#define ROW2    302                      // after them
#define SIDES   4

typedef enum { TILE, SIDE } kind_t;
typedef struct {
    kind_t  kind;
    lv_area_t a;                         // on the object
    int16_t sw, block;                   // -1 = none
    uint8_t cat, icon;
    bool    on, no, small, faint;
    char    name[28];
} spot_t;
static struct {
    lv_obj_t *box;
    void    (*press)(lv_event_code_t code, int sw);
    stage_jam_chain_t c;
    stage_jam_t v;
    char     note[96];
    spot_t   spot[CHAIN_MAX + SIDES];
    int      spots, down;                // down: the one the finger is on
    int16_t  split, merge, end1, start2; // where the wires go, 0 = nowhere
    uint32_t asked;
} s;

static void area(lv_area_t *a, int x, int y, int w, int h) { *a = (lv_area_t){ (lv_coord_t)x, (lv_coord_t)y, (lv_coord_t)(x + w - 1), (lv_coord_t)(y + h - 1) }; }

// ---- where everything goes

static void tile(spot_t *t, int i, int x, int y, int w, int h)
{
    const int sw = s.c.item[i].sw;
    memset(t, 0, sizeof(*t));
    area(&t->a, x, y, w, h);
    t->kind = TILE;
    t->sw = (int16_t)sw;
    t->block = s.c.item[i].block;
    t->cat = s.c.item[i].cat;
    t->icon = !t->cat && t->block >= 12 ? 16 : t->cat;
    t->small = h < TILE_H;
    t->faint = sw >= 0 && t->block == CHAIN_OUT;
    t->on = sw >= 0 ? s.v.tile[sw].on : s.c.item[i].on;          // the tile knows it first
    t->no = sw >= 0 && s.v.tile[sw].no;
    snprintf(t->name, sizeof(t->name), "%s%s", s.c.item[i].name, sw >= 0 && s.v.tile[sw].changed ? " *" : "");
}

static int place(spot_t *out)
{
    const stage_jam_chain_t *c = &s.c;
    int n = 0, in[4] = { 0 }, at[4] = { 0 };
    for (int i = 0; i < c->count; i++) in[c->item[i].lane & 3]++;
    const int paths = c->two ? LV_MAX(LV_MAX(in[1], in[2]), 1) : in[1] + in[2], cols = LV_MAX(in[0] + paths, 1), fork = c->two ? 22 : 0;
    const int step = LV_MIN(118, (LCD_W - 16 - 2 * fork) / cols), step2 = LV_MIN(118, (LCD_W - 18) / LV_MAX(in[3], 1));
    const int amps = 8 + in[0] * step + fork, mid = ROW1 + (2 * PATH_H + 8 - TILE_H) / 2;
    s.split = c->two ? (int16_t)(amps - fork / 2 - 4) : 0;
    s.merge = c->two ? (int16_t)(amps + paths * step + fork / 2 - 4) : 0;
    s.end1 = (int16_t)(amps + paths * step + fork - 8);
    s.start2 = in[3] != 0;
    for (int i = 0; i < c->count; i++) {
        const int lane = c->item[i].lane & 3, k = at[lane]++;
        if (lane == 0) tile(&out[n++], i, 8 + k * step, mid, step - 8, TILE_H);
        else if (lane == 3) tile(&out[n++], i, 14 + k * step2, ROW2, step2 - 6, TILE_H);
        else if (c->two) tile(&out[n++], i, amps + k * step, lane == 1 ? ROW1 : ROW1 + PATH_H + 8, step - 8, PATH_H);
        else tile(&out[n++], i, amps + k * step, mid, step - 8, TILE_H);
    }
    int sides = 0, order[JAM_SWITCHES];
    for (int i = 0; i < JAM_SWITCHES; i++) order[JAM_NUMBER[i] - 1] = i;
    for (int i = 0; i < JAM_SWITCHES; i++) sides += s.v.tile[i].job > SW_FAV;
    sides = LV_MIN(sides, SIDES);
    for (int i = 0, k = 0; i < JAM_SWITCHES && k < sides; i++) {
        const int sw = order[i];
        if (s.v.tile[sw].job <= SW_FAV) continue;
        spot_t *t = &out[n++];
        memset(t, 0, sizeof(*t));
        area(&t->a, LCD_W - 8 - (sides - k) * 80 + 8, 4, 72, 72);
        t->kind = SIDE;
        t->sw = (int16_t)sw;
        t->block = -1;
        t->no = s.v.tile[sw].no;
        const uint8_t job = s.v.tile[sw].job;
        strcpy(t->name, job == SW_AMP_DOWN ? LV_SYMBOL_LEFT : job == SW_AMP_UP ? LV_SYMBOL_RIGHT : job == SW_TAP ? "Tap" : LV_SYMBOL_BELL);
        k++;
    }
    return n;
}

static int text_end(void)                // how far the preset's name may go
{
    int x = LCD_W - 8;
    for (int i = 0; i < s.spots; i++) if (s.spot[i].kind == SIDE) x = LV_MIN(x, s.spot[i].a.x1 - 8);
    return x;
}

// ---- drawing

static lv_draw_ctx_t *s_ctx;
static lv_point_t s_at;                  // the object on the screen

static void box(int x, int y, int w, int h, uint32_t color, int radius)
{
    lv_draw_rect_dsc_t d;
    lv_area_t a;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = lv_color_hex(color);
    d.radius = (lv_coord_t)radius;
    area(&a, s_at.x + x, s_at.y + y, w, h);
    lv_draw_rect(s_ctx, &d, &a);
}

static void text(const char *t, int x, int y, int w, int h, const lv_font_t *font, uint32_t color, lv_text_align_t align)      // cut off at its edges
{
    lv_draw_label_dsc_t d;
    lv_area_t a, clip;
    const lv_area_t *was = s_ctx->clip_area;
    area(&a, s_at.x + x, s_at.y + y, w, h);
    if (!_lv_area_intersect(&clip, was, &a)) return;
    lv_draw_label_dsc_init(&d);
    d.font = font;
    d.color = lv_color_hex(color);
    d.align = align;
    d.line_space = -4;
    if (h < 2 * font->line_height - 8) d.flag = LV_TEXT_FLAG_EXPAND;     // one line, not wrapped
    s_ctx->clip_area = &clip;
    lv_draw_label(s_ctx, &d, &a, t, NULL);
    s_ctx->clip_area = was;
}

static int width(const char *t, const lv_font_t *font) { return lv_txt_get_width(t, strlen(t), font, 0, LV_TEXT_FLAG_NONE); }

static void icon(const lv_img_dsc_t *i, int x, int y, uint32_t color)
{
    lv_draw_img_dsc_t d;
    lv_area_t a;
    lv_draw_img_dsc_init(&d);
    d.recolor = lv_color_hex(color);
    d.recolor_opa = LV_OPA_COVER;
    area(&a, s_at.x + x, s_at.y + y, i->header.w, i->header.h);
    lv_draw_img(s_ctx, &d, &a, i);
}

static void number(int sw, int right, int y, uint32_t back, uint32_t ink)
{
    char t[8];
    snprintf(t, sizeof(t), "%d", JAM_NUMBER[sw]);
    box(right - 30, y, 30, 26, back, 13);
    text(t, right - 30, y + 2, 30, 24, &lv_font_montserrat_20, ink, LV_TEXT_ALIGN_CENTER);
}

static void draw_tile(const spot_t *t)
{
    const int x = t->a.x1, y = t->a.y1, w = lv_area_get_width(&t->a), h = lv_area_get_height(&t->a);
    const uint32_t hue = ui_fx_color(t->cat), ink = t->no ? C_TEXT : t->on ? 0 : t->faint ? C_SOFT : C_TEXT;
    box(x, y, w, h, t->no ? C_NO : t->on ? hue : t->faint ? C_DIM : C_OFF, 8);
    if (!t->on && !t->no) box(x, y + 10, 4, h - 20, hue, 0);
    icon(t->small ? &FX_ICON_SMALL[t->icon] : &FX_ICON[t->icon], x + (t->small ? 8 : 6), y + (t->small ? 3 : 4), t->no ? C_TEXT : t->on ? 0 : hue);
    if (t->sw >= 0) number(t->sw, x + w - 4, y + 5, t->on && !t->no ? 0 : C_TEXT, t->on && !t->no ? hue : 0);
    const char *name = t->no ? "CPU full" : t->name;
    lv_point_t size;                     // up to two lines, the last at the bottom
    const int line = lv_font_montserrat_20.line_height - 4;
    lv_txt_get_size(&size, name, &lv_font_montserrat_20, 0, -4, w - 5, LV_TEXT_FLAG_NONE);
    const int tall = size.y > line + 4 ? 2 * line + 4 : line + 4;
    text(name, x + 5, y + h - tall - (t->small ? 1 : 4), w - 5, tall, &lv_font_montserrat_20, ink, LV_TEXT_ALIGN_LEFT);
}

static void draw_side(const spot_t *t)
{
    const int x = t->a.x1, y = t->a.y1;
    box(x, y, 72, 72, t->no ? C_NO : C_OFF, 8);
    number(t->sw, x + 51, y + 6, C_TEXT, 0);
    text(t->name, x, y + 37, 72, 32, &lv_font_montserrat_28, C_TEXT, LV_TEXT_ALIGN_CENTER);
}

typedef struct { const char *name; int value, page; bool pedal; } bar_t;         // page: a block, or the pedal
static bar_t bar(int i)
{
    switch (i) {
    case 0: case 1: return (bar_t){ s.c.gain[i].name, s.c.gain[i].value, 3 + i, false };
    case 2: return (bar_t){ s.c.blend.name, s.c.blend.value, TWEAK_MIX, false };
    default: return (bar_t){ s.v.exp[i - 3].name, s.v.exp[i - 3].at, i - 3, true };
    }
}

static void draw_bar(int i)
{
    const bar_t b = bar(i);
    const int w = (LCD_W - 16 - 4 * 8) / BARS, x = 8 + i * (w + 8);
    char t[60];
    if (!b.pedal && !b.name[0]) return;
    if (b.pedal) snprintf(t, sizeof(t), "%c  %s", 'A' + b.page, b.name[0] ? b.name : "-");
    else snprintf(t, sizeof(t), "%s", b.name);
    text(t, x, BAR_Y, w, 24, &lv_font_montserrat_20, C_SOFT, LV_TEXT_ALIGN_LEFT);
    if (b.pedal && !b.name[0]) return;
    box(x, BAR_Y + 26, w, 10, C_OFF, 5);
    if (b.value > 0) box(x, BAR_Y + 26, LV_MAX(w * b.value / 127, 10), 10, b.pedal ? ui_fx_color(FX_DELAY) : ui_fx_color(0), 5);
}

static void wire(int x0, int y0, int x1, int y1) { box(LV_MIN(x0, x1), LV_MIN(y0, y1), LV_ABS(x1 - x0) + 4, LV_ABS(y1 - y0) + 4, C_WIRE, 0); }

static void draw_wires(void)
{
    const int mid = ROW1 + PATH_H + 2, up = ROW1 + PATH_H / 2 - 2, down = up + PATH_H + 8, low = ROW2 + TILE_H / 2 - 2, turn = (ROW1 + 2 * PATH_H + 8 + ROW2) / 2 - 2;
    if (!s.c.count) return;
    if (s.split) {
        wire(0, mid, s.split, mid);
        wire(s.split, up, s.split, down);
        wire(s.split, up, s.merge, up);
        wire(s.split, down, s.merge, down);
        wire(s.merge, up, s.merge, down);
        wire(s.merge, mid, s.start2 ? s.end1 + 8 : LCD_W, mid);
    } else {
        wire(0, mid, s.start2 ? s.end1 + 8 : LCD_W, mid);
    }
    if (!s.start2) return;
    wire(s.end1 + 8, mid, s.end1 + 8, turn);             // and on in the row below
    wire(4, turn, s.end1 + 8, turn);
    wire(4, turn, 4, low);
    wire(4, low, LCD_W, low);
}

static void draw_top(void)
{
    char t[16];
    const lv_font_t *big = &lv_font_montserrat_48;
    int x = 10;
    const int end = text_end();
    if (s.v.amps) {
        snprintf(t, sizeof(t), "%d", s.v.amp_at);
        text(t, x, 0, 80, 54, big, C_BIG, LV_TEXT_ALIGN_LEFT);
        x += width(t, big) + 14;
    }
    const bool fits = width(s.v.amp, big) <= end - x;
    text(s.v.amp, x, fits ? 0 : 12, end - x, fits ? 54 : 34, fits ? big : &lv_font_montserrat_28, s.v.wait ? C_WAIT : C_TEXT, LV_TEXT_ALIGN_LEFT);
    icon(&FX_ICON_SMALL[0], 10, 50, ui_fx_color(0));
    char amps[80];
    snprintf(amps, sizeof(amps), "%s%s", s.v.wait ? "Loading..." : s.c.amps, s.v.amp_changed ? "   changed *" : "");
    text(amps, 44, 54, end - 44, 24, &lv_font_montserrat_20, C_SOFT, LV_TEXT_ALIGN_LEFT);
}

static void on_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    s_ctx = lv_event_get_draw_ctx(e);
    s_at = (lv_point_t){ o->coords.x1, o->coords.y1 };
    draw_top();
    if (s.note[0]) text(s.note, 10, BAR_Y - 2, LCD_W - 20, 46, &lv_font_montserrat_20, C_WAIT, LV_TEXT_ALIGN_LEFT);
    else for (int i = 0; i < BARS; i++) draw_bar(i);
    draw_wires();
    for (int i = 0; i < s.spots; i++) {
        if (s.spot[i].kind == TILE) draw_tile(&s.spot[i]);
        else draw_side(&s.spot[i]);
    }
}

// ---- changes: only what is different is drawn again

static void redraw(int x, int y, int w, int h)
{
    lv_area_t a;
    area(&a, s.box->coords.x1 + x, s.box->coords.y1 + y, w, h);
    lv_obj_invalidate_area(s.box, &a);
}

void jam_chain_refresh(const stage_jam_t *v, const char *note, bool all)
{
    static stage_jam_chain_t c;          // screen task only, whose stack is small
    static spot_t spot[CHAIN_MAX + SIDES];
    const bool tiles = memcmp(v->tile, s.v.tile, sizeof(v->tile)) != 0;
    const bool top = all || v->amp_at != s.v.amp_at || v->amps != s.v.amps || v->wait != s.v.wait || v->amp_changed != s.v.amp_changed || strcmp(v->amp, s.v.amp) != 0;
    bool bars = all || memcmp(v->exp, s.v.exp, sizeof(v->exp)) != 0 || strcmp(note, s.note) != 0, shape = all;
    if (!tiles && !top && !bars && lv_tick_elaps(s.asked) < 200) return;
    s.v = *v;
    snprintf(s.note, sizeof(s.note), "%s", note);
    if (tiles || top || lv_tick_elaps(s.asked) >= 200) {
        s.asked = lv_tick_get();
        stage_jam_chain(&c);
        bars |= memcmp(c.gain, s.c.gain, sizeof(c.gain)) != 0 || memcmp(&c.blend, &s.c.blend, sizeof(c.blend)) != 0;
        shape |= strcmp(c.amps, s.c.amps) != 0;
        s.c = c;
        const int16_t was[4] = { s.split, s.merge, s.end1, s.start2 };
        const int n = place(spot);
        shape |= n != s.spots || was[0] != s.split || was[1] != s.merge || was[2] != s.end1 || was[3] != s.start2;
        for (int i = 0; i < n && !shape; i++) shape |= memcmp(&spot[i].a, &s.spot[i].a, sizeof(lv_area_t)) != 0;
        for (int i = 0; i < n && !shape; i++) {
            if (memcmp(&spot[i], &s.spot[i], sizeof(spot[i])) != 0) redraw(spot[i].a.x1, spot[i].a.y1, lv_area_get_width(&spot[i].a), lv_area_get_height(&spot[i].a));
        }
        memcpy(s.spot, spot, sizeof(spot));
        s.spots = n;
    }
    if (shape) lv_obj_invalidate(s.box);
    else if (top) redraw(0, 0, text_end(), BAR_Y);
    if (bars && !shape) redraw(0, BAR_Y - 2, LCD_W, 46);
}

// ---- touching it

static int hit(void)                     // what is there: a spot, 100 + a bar, 200 = the preset, -1 = nothing
{
    lv_point_t p;
    lv_indev_get_point(lv_indev_get_act(), &p);
    p.x = (lv_coord_t)(p.x - s.box->coords.x1);
    p.y = (lv_coord_t)(p.y - s.box->coords.y1);
    for (int i = 0; i < s.spots; i++) if (_lv_area_is_point_on(&s.spot[i].a, &p, 0)) return i;
    if (p.y >= BAR_Y && p.y < BAR_Y + 46 && !s.note[0]) return 100 + LV_CLAMP(0, (p.x - 4) * BARS / (LCD_W - 8), BARS - 1);
    return p.y < BAR_Y && p.x < text_end() ? 200 : -1;
}

static void on_touch(lv_event_t *e)
{
    static spot_t t;                     // as it was when touched: the press may move it
    const lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
        s.down = hit();
        if (s.down >= 0 && s.down < 100) t = s.spot[s.down];
    }
    if (s.down < 0) return;
    if (s.down < 100 && t.sw >= 0) {
        if (code == LV_EVENT_PRESSED || code == LV_EVENT_LONG_PRESSED) s.press(code, t.sw);
        return;
    }
    if (code != LV_EVENT_SHORT_CLICKED && code != LV_EVENT_LONG_PRESSED) return;
    if (s.down == 200) {
        page_amps();
    } else if (s.down >= 100) {
        const bar_t b = bar(s.down - 100);
        if (b.pedal) page_pedal(b.page);
        else if (b.name[0]) page_amp(b.page);
    } else {
        page_amp(t.block);
    }
}

lv_obj_t *jam_chain_build(lv_obj_t *parent, void (*press)(lv_event_code_t code, int sw))
{
    lv_obj_t *o = s.box = lv_obj_create(parent);
    s.press = press;
    s.down = -1;
    lv_obj_set_pos(o, 0, TOP);
    lv_obj_set_size(o, LCD_W, LCD_H - TOP);
    lv_obj_set_style_bg_color(o, lv_color_hex(0), 0);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_radius(o, 0, 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(o, on_draw, LV_EVENT_DRAW_MAIN_END, NULL);
    lv_obj_add_event_cb(o, on_touch, LV_EVENT_ALL, NULL);
    return o;
}

bool jam_chain_find(int sw, int block, lv_point_t *p)    // for the simulator: the middle of a tile
{
    for (int i = 0; i < s.spots; i++) {
        if (sw >= 0 ? s.spot[i].sw != sw : s.spot[i].sw >= 0 || s.spot[i].block != block) continue;
        *p = (lv_point_t){ (lv_coord_t)((s.spot[i].a.x1 + s.spot[i].a.x2) / 2), (lv_coord_t)(TOP + (s.spot[i].a.y1 + s.spot[i].a.y2) / 2) };
        return true;
    }
    return false;
}
