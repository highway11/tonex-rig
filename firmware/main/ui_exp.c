// The stage view's square for the expression pedals: what each one moves in the sound that plays, from heel to toe, and a
// bar for where it is. It lies over a square that does nothing in this song and sound (stage_exp_view), and lets touches through.
#include <stdio.h>
#include <string.h>

#include "ui_parts.h"

#define LINES  4                         // that fit: of EXP_ROWS controls, for both pedals together
#define LINE_H 23
#define BAR_H  8
#define EDGE   10
#define TEXT_X 30                        // beside the pedal's letter

static lv_obj_t *s_all, *s_letter[EXP_PEDALS], *s_bar[EXP_PEDALS], *s_name[LINES], *s_range[LINES];
static int s_w, s_h;

static void show(lv_obj_t *o, bool on)
{
    if (on) lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

static int width(const char *t) { return lv_txt_get_width(t, strlen(t), &lv_font_montserrat_20, 0, LV_TEXT_FLAG_NONE); }

static void put(int line, int y, int w, const char *name, const char *range, uint32_t color, bool there)         // the name, then the range at the right
{
    const int r = range[0] ? width(range) + 2 : 0;
    lv_obj_set_pos(s_name[line], TEXT_X, y);
    lv_obj_set_width(s_name[line], r ? w - r - 6 : w);
    lv_obj_set_style_text_color(s_name[line], lv_color_hex(color), 0);
    lv_label_set_text(s_name[line], name);
    show(s_name[line], name[0]);
    lv_obj_set_pos(s_range[line], name[0] ? TEXT_X + w - r : TEXT_X, y);
    lv_obj_set_width(s_range[line], r);
    lv_obj_set_style_text_color(s_range[line], lv_color_hex(there ? C_SOFT : C_FAINT), 0);
    lv_label_set_text(s_range[line], range);
    show(s_range[line], r);
}

// "Twin Echo Fdbk", or "Echo Fdbk", or "Fdbk": what fits
static void fit(const char *block, const char *name, int w, char *out, size_t max)
{
    for (const char *b = block; b && *b; b = strchr(b, ' '), b = b ? b + 1 : NULL) {
        if (*b >= '0' && *b <= '9' && b != block) break;         // a number alone says nothing
        snprintf(out, max, "%s %s", b, name);
        if (width(out) <= w) return;
    }
    snprintf(out, max, "%s", name);
}

static void draw(const stage_exp_t *v)
{
    char t[48];
    const int w = s_w - TEXT_X - EDGE, all = v->rows[0] + v->rows[1], pedals = (v->rows[0] > 0) + (v->rows[1] > 0);
    const bool roomy = all * 2 <= LINES;                         // the range has a line of its own
    int n[EXP_PEDALS], line = 0;                                 // lines for each
    n[0] = LV_MIN(v->rows[0], LINES - LV_MIN(v->rows[1], LINES / 2));
    n[1] = LV_MIN(v->rows[1], LINES - n[0]);
    if (roomy) n[0] *= 2, n[1] *= 2;
    int y = (s_h - (n[0] + n[1]) * LINE_H - pedals * (BAR_H + 2) - (pedals - 1) * 6) / 2;
    for (int p = 0; p < EXP_PEDALS; p++) {
        const bool there = v->at[p] >= 0;
        const uint32_t color = there ? C_TEXT : C_FAINT;
        show(s_letter[p], n[p]);
        show(s_bar[p], n[p] && there);
        if (!n[p]) continue;
        lv_obj_set_pos(s_letter[p], EDGE, y);
        lv_obj_set_style_text_color(s_letter[p], lv_color_hex(there ? C_WAIT : C_FAINT), 0);
        for (int i = 0; i < n[p]; i++, y += LINE_H) {
            const int k = roomy ? i / 2 : i;
            if (!roomy && i == n[p] - 1 && v->rows[p] > n[p]) {
                snprintf(t, sizeof(t), "+%d more", v->rows[p] - i);
                put(line++, y, w, t, "", there ? C_SOFT : C_FAINT, there);
            } else if (roomy && i % 2) {
                put(line++, y, w, "", v->row[p][k].range, color, there);
            } else {
                const char *range = roomy ? "" : v->row[p][k].range;
                fit(v->row[p][k].block, v->row[p][k].name, range[0] ? w - width(range) - 8 : w, t, sizeof(t));
                put(line++, y, w, t, range, color, there);
            }
        }
        lv_obj_set_pos(s_bar[p], TEXT_X, y + 2);
        y += BAR_H + 2 + 6;
    }
    for (; line < LINES; line++) show(s_name[line], false), show(s_range[line], false);
}

void exp_refresh(lv_obj_t *const box[SONG_BUTTONS], bool on)
{
    static stage_exp_t v, old;
    static bool drawn;
    stage_exp_view(&v);
    if (!on) v.box = -1;
    if (drawn && memcmp(&v, &old, sizeof(v)) == 0) return;
    if (!drawn || v.box != old.box) {
        show(s_all, v.box >= 0);
        if (v.box >= 0) lv_obj_set_pos(s_all, lv_obj_get_style_x(box[v.box], 0), lv_obj_get_style_y(box[v.box], 0));
    }
    bool same = drawn && !memcmp(v.rows, old.rows, sizeof(v.rows)) && !memcmp(v.row, old.row, sizeof(v.row));
    for (int p = 0; p < EXP_PEDALS; p++) {
        same &= (v.at[p] < 0) == (old.at[p] < 0);
        lv_bar_set_value(s_bar[p], v.at[p] < 0 ? 0 : v.at[p], LV_ANIM_OFF);
    }
    if (!same) draw(&v);
    old = v;
    drawn = true;
}

static lv_obj_t *text(uint32_t color)
{
    lv_obj_t *l = ui_label(s_all, &lv_font_montserrat_20, color, LV_ALIGN_TOP_LEFT, 0, 0, 40);
    lv_obj_set_height(l, LINE_H);
    return l;
}

void exp_build(lv_obj_t *parent, int w, int h)
{
    s_w = w, s_h = h;
    s_all = lv_obj_create(parent);
    lv_obj_set_size(s_all, w, h);
    lv_obj_set_style_bg_color(s_all, lv_color_hex(C_DIM), 0);
    lv_obj_set_style_border_width(s_all, 0, 0);
    lv_obj_set_style_radius(s_all, 10, 0);
    lv_obj_set_style_pad_all(s_all, 0, 0);
    lv_obj_clear_flag(s_all, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_all, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < LINES; i++) s_name[i] = text(C_TEXT), s_range[i] = text(C_SOFT);
    for (int p = 0; p < EXP_PEDALS; p++) {
        s_letter[p] = text(C_WAIT);
        lv_obj_set_width(s_letter[p], TEXT_X - EDGE);
        lv_label_set_text(s_letter[p], p ? "B" : "A");
        s_bar[p] = lv_bar_create(s_all);
        lv_obj_set_size(s_bar[p], w - TEXT_X - EDGE, BAR_H);
        lv_bar_set_range(s_bar[p], 0, 127);
        lv_obj_clear_flag(s_bar[p], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(s_bar[p], lv_color_hex(C_OFF), 0);
        lv_obj_set_style_bg_opa(s_bar[p], LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(s_bar[p], lv_color_hex(C_FX), LV_PART_INDICATOR);
    }
}
