/*
 * Copyright 2026 Kyle Kanderka
 *
 * SPDX-License-Identifier: MIT
 *
 * Radar face for the 466x466 round panel.
 * Screen centre is (233, 233). The clip is centred at local (228, 228).
 */

#include "radar_plot.h"

#include "radar_config.h"
#include "radar_geo.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define DRAW_MAX 48
#define TRAIL_DRAW 16
#define LABEL_MAX 8
#define IMG_N 24
#define GLYPH_MAX 24
#define RING_FONT (&lv_font_montserrat_14)

static lv_obj_t *s_clip;
static lv_obj_t *s_static;
static lv_obj_t *s_blips;
static lv_obj_t *s_status;
static lv_obj_t *s_dot;
static lv_obj_t *s_status_lbl;
static lv_obj_t *s_clock;
static lv_obj_t *s_credit;
static lv_obj_t *s_credit_lbl;
static lv_obj_t *s_msg;
static lv_obj_t *s_hint;
static lv_obj_t *s_toast;
static lv_obj_t *s_rings[3];
static lv_obj_t *s_ring_lbl[3];
static lv_obj_t *s_card[4];
static lv_obj_t *s_home;
static lv_obj_t *s_select;
static lv_obj_t *s_edge;
static lv_obj_t *s_tick[12];
static lv_obj_t *s_arc[4];
static lv_obj_t *s_rim[4];
static lv_obj_t *s_glyph[4][GLYPH_MAX];
static lv_obj_t *s_cross[2];
static uint8_t s_theme_id;
static lv_image_dsc_t s_filled_dsc;
static lv_image_dsc_t s_outline_dsc;
static uint8_t s_filled_px[IMG_N * IMG_N];
static uint8_t s_outline_px[IMG_N * IMG_N];
static int s_ox;
static int s_oy;
static bool s_blink_on = true;

typedef struct {
    lv_obj_t *img;
    lv_obj_t *box;
    bool used;
    bool emergency;
    int sx;
    int sy;
    lv_opa_t opa;
    char hex[12];
} slot_t;

static slot_t s_slot[DRAW_MAX];
static int s_slot_n;
static lv_obj_t *s_lab1[LABEL_MAX];
static lv_obj_t *s_lab2[LABEL_MAX];
static lv_obj_t *s_trail[TRAIL_DRAW][5];

static void bare(lv_obj_t *obj)
{
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_CLICKABLE);
}

static void put_a8(uint8_t *buf, int x, int y, uint8_t a)
{
    if (x < 0 || y < 0 || x >= IMG_N || y >= IMG_N) {
        return;
    }
    buf[y * IMG_N + x] = a;
}

static float edge(float ax, float ay, float bx, float by, float px, float py)
{
    return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
}

static void build_chevrons(void)
{
    const float cx = 12.0f;
    const float cy = 12.0f;
    const float tip_d = (2.0f / 3.0f) * 16.0f;
    const float base_d = (1.0f / 3.0f) * 16.0f;
    const float half_w = 5.5f;
    float tx = cx;
    float ty = cy - tip_d;
    float lx = cx - half_w;
    float ly = cy + base_d;
    float rx = cx + half_w;
    float ry = cy + base_d;
    memset(s_filled_px, 0, sizeof(s_filled_px));
    memset(s_outline_px, 0, sizeof(s_outline_px));
    for (int y = 0; y < IMG_N; y++) {
        for (int x = 0; x < IMG_N; x++) {
            float px = (float)x + 0.5f;
            float py = (float)y + 0.5f;
            float e0 = edge(tx, ty, lx, ly, px, py);
            float e1 = edge(lx, ly, rx, ry, px, py);
            float e2 = edge(rx, ry, tx, ty, px, py);
            bool in = (e0 >= 0 && e1 >= 0 && e2 >= 0) || (e0 <= 0 && e1 <= 0 && e2 <= 0);
            if (!in) {
                continue;
            }
            put_a8(s_filled_px, x, y, 255);
            bool border = false;
            const int n4[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
            for (int k = 0; k < 4; k++) {
                int nx = x + n4[k][0];
                int ny = y + n4[k][1];
                float qx = (float)nx + 0.5f;
                float qy = (float)ny + 0.5f;
                float f0 = edge(tx, ty, lx, ly, qx, qy);
                float f1 = edge(lx, ly, rx, ry, qx, qy);
                float f2 = edge(rx, ry, tx, ty, qx, qy);
                bool nin = nx >= 0 && ny >= 0 && nx < IMG_N && ny < IMG_N &&
                           ((f0 >= 0 && f1 >= 0 && f2 >= 0) || (f0 <= 0 && f1 <= 0 && f2 <= 0));
                if (!nin) {
                    border = true;
                    break;
                }
            }
            if (border) {
                put_a8(s_outline_px, x, y, 255);
            }
        }
    }
    memset(&s_filled_dsc, 0, sizeof(s_filled_dsc));
    memset(&s_outline_dsc, 0, sizeof(s_outline_dsc));
    s_filled_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s_filled_dsc.header.cf = LV_COLOR_FORMAT_A8;
    s_filled_dsc.header.w = IMG_N;
    s_filled_dsc.header.h = IMG_N;
    s_filled_dsc.header.stride = IMG_N;
    s_filled_dsc.data = s_filled_px;
    s_filled_dsc.data_size = IMG_N * IMG_N;
    s_outline_dsc = s_filled_dsc;
    s_outline_dsc.data = s_outline_px;
}

static lv_obj_t *make_label(lv_obj_t *parent, const lv_font_t *font, uint32_t rgb)
{
    lv_obj_t *lbl = lv_label_create(parent);
    bare(lbl);
    lv_obj_set_style_text_font(lbl, font, 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(rgb), 0);
    lv_label_set_text(lbl, "");
    return lbl;
}

static void apply_theme(void);
static void layout_cardinals(void);

static void apply_shift(void)
{
    if (s_static) {
        lv_obj_set_pos(s_static, s_ox, s_oy);
    }
    if (s_status) {
        lv_obj_set_pos(s_status, 100 + s_ox, 383 + s_oy);
    }
    if (s_credit) {
        lv_obj_set_pos(s_credit, 138 + s_ox, 359 + s_oy);
    }
    if (s_clock) {
        lv_obj_set_pos(s_clock, 173 + s_ox, 330 + s_oy);
    }
}

void radar_plot_init(lv_obj_t *screen)
{
    build_chevrons();
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);

    s_clip = lv_obj_create(screen);
    bare(s_clip);
    lv_obj_set_pos(s_clip, 5, 5);
    lv_obj_set_size(s_clip, 456, 456);
    lv_obj_set_style_radius(s_clip, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_clip_corner(s_clip, true, 0);
    lv_obj_set_style_bg_opa(s_clip, LV_OPA_TRANSP, 0);

    s_static = lv_obj_create(s_clip);
    bare(s_static);
    lv_obj_set_pos(s_static, 0, 0);
    lv_obj_set_size(s_static, 456, 456);
    lv_obj_set_style_bg_opa(s_static, LV_OPA_TRANSP, 0);

    const int radii[] = {RADAR_PLOT_R / 3, (2 * RADAR_PLOT_R) / 3, RADAR_PLOT_R};
    const int widths[] = {1, 1, 2};
    const uint32_t ring_col[] = {0x1E2A33, 0x1E2A33, 0x2E3D49};
    for (int i = 0; i < 3; i++) {
        s_rings[i] = lv_obj_create(s_static);
        bare(s_rings[i]);
        int d = radii[i] * 2;
        lv_obj_set_size(s_rings[i], d, d);
        lv_obj_set_pos(s_rings[i], 228 - radii[i], 228 - radii[i]);
        lv_obj_set_style_radius(s_rings[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(s_rings[i], LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(s_rings[i], widths[i], 0);
        lv_obj_set_style_border_color(s_rings[i], lv_color_hex(ring_col[i]), 0);
        lv_obj_set_style_border_opa(s_rings[i], LV_OPA_COVER, 0);
        s_ring_lbl[i] = make_label(s_static, &lv_font_montserrat_20, 0x8A8A8A);
    }

    static lv_point_precise_t ticks[12][2];
    for (int i = 0; i < 12; i++) {
        float rad = (float)i * 30.0f * (float)M_PI / 180.0f;
        ticks[i][0].x = 228 + (int)lroundf(sinf(rad) * (float)(RADAR_PLOT_R - 8));
        ticks[i][0].y = 228 - (int)lroundf(cosf(rad) * (float)(RADAR_PLOT_R - 8));
        ticks[i][1].x = 228 + (int)lroundf(sinf(rad) * (float)(RADAR_PLOT_R - 1));
        ticks[i][1].y = 228 - (int)lroundf(cosf(rad) * (float)(RADAR_PLOT_R - 1));
        lv_obj_t *ln = lv_line_create(s_static);
        s_tick[i] = ln;
        bare(ln);
        lv_obj_set_pos(ln, 0, 0);
        lv_obj_set_size(ln, 456, 456);
        lv_line_set_points(ln, ticks[i], 2);
        lv_obj_set_style_line_width(ln, 1, 0);
        lv_obj_set_style_line_color(ln, lv_color_hex(0x1E2A33), 0);
    }

    const uint32_t cols[] = {0xFF5A36, 0x5A6B78, 0x5A6B78, 0x5A6B78};
    for (int i = 0; i < 4; i++) {
        s_card[i] = make_label(s_static, RING_FONT, cols[i]);
    }

    /* Quadrant arcs centered on the diagonals, with gaps at N/E/S/W.
     * LVGL 0° is east and angles grow clockwise, so compass + 270. */
    const int arc_lvgl[][2] = {{191, 259}, {281, 349}, {11, 79}, {101, 169}};
    for (int i = 0; i < 4; i++) {
        lv_obj_t *arc = lv_arc_create(s_static);
        s_arc[i] = arc;
        bare(arc);
        lv_obj_set_size(arc, RADAR_RING_OUT * 2, RADAR_RING_OUT * 2);
        lv_obj_set_pos(arc, 228 - RADAR_RING_OUT, 228 - RADAR_RING_OUT);
        lv_obj_set_style_pad_all(arc, 0, 0);
        lv_arc_set_bg_angles(arc, arc_lvgl[i][0], arc_lvgl[i][1]);
        lv_arc_set_angles(arc, arc_lvgl[i][0], arc_lvgl[i][1]);
        lv_obj_set_style_arc_width(arc, RADAR_RING_OUT - RADAR_RING_IN, LV_PART_MAIN);
        lv_obj_set_style_arc_width(arc, RADAR_RING_OUT - RADAR_RING_IN, LV_PART_INDICATOR);
        lv_obj_set_style_arc_rounded(arc, false, LV_PART_MAIN);
        lv_obj_set_style_arc_rounded(arc, false, LV_PART_INDICATOR);
        lv_obj_set_style_opa(arc, LV_OPA_TRANSP, LV_PART_KNOB);
        lv_obj_set_style_bg_opa(arc, LV_OPA_TRANSP, 0);
        lv_obj_t *rim = lv_arc_create(s_static);
        s_rim[i] = rim;
        bare(rim);
        lv_obj_set_size(rim, RADAR_RING_OUT * 2, RADAR_RING_OUT * 2);
        lv_obj_set_pos(rim, 228 - RADAR_RING_OUT, 228 - RADAR_RING_OUT);
        lv_obj_set_style_pad_all(rim, 0, 0);
        lv_arc_set_bg_angles(rim, arc_lvgl[i][0], arc_lvgl[i][1]);
        lv_arc_set_angles(rim, arc_lvgl[i][0], arc_lvgl[i][1]);
        lv_obj_set_style_arc_width(rim, 2, LV_PART_MAIN);
        lv_obj_set_style_arc_width(rim, 2, LV_PART_INDICATOR);
        lv_obj_set_style_arc_rounded(rim, false, LV_PART_MAIN);
        lv_obj_set_style_arc_rounded(rim, false, LV_PART_INDICATOR);
        lv_obj_set_style_opa(rim, LV_OPA_TRANSP, LV_PART_KNOB);
        lv_obj_set_style_bg_opa(rim, LV_OPA_TRANSP, 0);
        for (int g = 0; g < GLYPH_MAX; g++) {
            s_glyph[i][g] = make_label(s_static, RING_FONT, 0xE6E6E6);
            lv_obj_add_flag(s_glyph[i][g], LV_OBJ_FLAG_HIDDEN);
        }
    }

    s_home = lv_obj_create(s_static);
    bare(s_home);
    lv_obj_set_size(s_home, 6, 6);
    lv_obj_set_pos(s_home, 228 - 3, 228 - 3);
    lv_obj_set_style_radius(s_home, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_home, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_bg_opa(s_home, LV_OPA_COVER, 0);
    static lv_point_precise_t hx[2] = {{228 - 7, 228}, {228 + 7, 228}};
    static lv_point_precise_t hy[2] = {{228, 228 - 7}, {228, 228 + 7}};
    for (int i = 0; i < 2; i++) {
        lv_obj_t *ln = lv_line_create(s_static);
        s_cross[i] = ln;
        bare(ln);
        lv_obj_set_pos(ln, 0, 0);
        lv_obj_set_size(ln, 456, 456);
        lv_line_set_points(ln, i == 0 ? hx : hy, 2);
        lv_obj_set_style_line_width(ln, 1, 0);
        lv_obj_set_style_line_color(ln, lv_color_hex(0xFFFFFF), 0);
    }

    s_blips = lv_obj_create(s_clip);
    bare(s_blips);
    lv_obj_set_pos(s_blips, 0, 0);
    lv_obj_set_size(s_blips, 456, 456);
    lv_obj_set_style_bg_opa(s_blips, LV_OPA_TRANSP, 0);

    for (int i = 0; i < DRAW_MAX; i++) {
        s_slot[i].img = lv_image_create(s_blips);
        bare(s_slot[i].img);
        lv_image_set_src(s_slot[i].img, &s_filled_dsc);
        lv_image_set_pivot(s_slot[i].img, IMG_N / 2, IMG_N / 2);
        lv_obj_add_flag(s_slot[i].img, LV_OBJ_FLAG_HIDDEN);
        s_slot[i].box = lv_obj_create(s_blips);
        bare(s_slot[i].box);
        lv_obj_add_flag(s_slot[i].box, LV_OBJ_FLAG_HIDDEN);
    }
    for (int i = 0; i < TRAIL_DRAW; i++) {
        for (int t = 0; t < 5; t++) {
            s_trail[i][t] = lv_obj_create(s_blips);
            bare(s_trail[i][t]);
            lv_obj_set_size(s_trail[i][t], 3, 3);
            lv_obj_set_style_radius(s_trail[i][t], LV_RADIUS_CIRCLE, 0);
            lv_obj_add_flag(s_trail[i][t], LV_OBJ_FLAG_HIDDEN);
        }
    }
    for (int i = 0; i < LABEL_MAX; i++) {
        s_lab1[i] = make_label(s_blips, &lv_font_montserrat_20, 0xE6E6E6);
        s_lab2[i] = make_label(s_blips, &lv_font_montserrat_20, 0xE6E6E6);
        lv_obj_add_flag(s_lab1[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_lab2[i], LV_OBJ_FLAG_HIDDEN);
    }
    s_select = lv_obj_create(s_blips);
    bare(s_select);
    lv_obj_set_size(s_select, 28, 28);
    lv_obj_set_style_radius(s_select, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(s_select, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_select, 2, 0);
    lv_obj_set_style_border_color(s_select, lv_color_hex(0xFFFFFF), 0);
    lv_obj_add_flag(s_select, LV_OBJ_FLAG_HIDDEN);
    s_edge = lv_image_create(s_blips);
    bare(s_edge);
    lv_image_set_src(s_edge, &s_outline_dsc);
    lv_image_set_pivot(s_edge, IMG_N / 2, IMG_N / 2);
    lv_obj_add_flag(s_edge, LV_OBJ_FLAG_HIDDEN);

    s_msg = make_label(s_clip, &lv_font_montserrat_28, 0x8A8A8A);
    lv_obj_set_width(s_msg, 360);
    lv_label_set_long_mode(s_msg, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(s_msg, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_msg, LV_ALIGN_CENTER, 0, -16);
    lv_obj_add_flag(s_msg, LV_OBJ_FLAG_HIDDEN);
    s_hint = make_label(s_clip, &lv_font_montserrat_20, 0x8A8A8A);
    lv_obj_set_width(s_hint, 340);
    lv_label_set_long_mode(s_hint, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(s_hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_hint, LV_ALIGN_CENTER, 0, 28);
    lv_obj_add_flag(s_hint, LV_OBJ_FLAG_HIDDEN);

    s_credit = lv_obj_create(s_clip);
    bare(s_credit);
    lv_obj_set_size(s_credit, 180, 22);
    lv_obj_set_style_bg_color(s_credit, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_credit, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_credit, 6, 0);
    s_credit_lbl = make_label(s_credit, &lv_font_montserrat_20, 0x8A8A8A);
    lv_label_set_text(s_credit_lbl, "Data: adsb.fi");
    lv_obj_center(s_credit_lbl);
    lv_obj_add_flag(s_credit, LV_OBJ_FLAG_HIDDEN);

    s_clock = lv_obj_create(s_clip);
    bare(s_clock);
    lv_obj_set_size(s_clock, 120, 24);
    lv_obj_set_style_bg_color(s_clock, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_clock, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_clock, 8, 0);
    lv_obj_t *clock_lbl = make_label(s_clock, &lv_font_montserrat_20, 0xE6E6E6);
    lv_obj_set_width(clock_lbl, 112);
    lv_obj_set_style_text_align(clock_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(clock_lbl, "--:--:--");
    lv_obj_center(clock_lbl);
    lv_obj_add_flag(s_clock, LV_OBJ_FLAG_HIDDEN);

    s_status = lv_obj_create(s_clip);
    bare(s_status);
    lv_obj_set_size(s_status, 266, 24);
    lv_obj_set_style_bg_color(s_status, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_status, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_status, 8, 0);
    s_dot = lv_obj_create(s_status);
    bare(s_dot);
    lv_obj_set_size(s_dot, 10, 10);
    lv_obj_set_pos(s_dot, 8, 7);
    lv_obj_set_style_radius(s_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_dot, lv_color_hex(0xFF1744), 0);
    lv_obj_set_style_bg_opa(s_dot, LV_OPA_COVER, 0);
    s_status_lbl = make_label(s_status, &lv_font_montserrat_20, 0xE6E6E6);
    lv_obj_set_pos(s_status_lbl, 24, 1);
    lv_obj_set_width(s_status_lbl, 236);
    lv_label_set_long_mode(s_status_lbl, LV_LABEL_LONG_CLIP);
    lv_label_set_text(s_status_lbl, "0 ac • 25 km");

    s_toast = make_label(screen, &lv_font_montserrat_48, 0xE6E6E6);
    lv_obj_set_style_bg_color(s_toast, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_toast, LV_OPA_70, 0);
    lv_obj_set_style_pad_hor(s_toast, 12, 0);
    lv_obj_set_style_pad_ver(s_toast, 4, 0);
    lv_obj_align(s_toast, LV_ALIGN_CENTER, 0, 0);
    lv_obj_add_flag(s_toast, LV_OBJ_FLAG_HIDDEN);

    if (s_status) {
        lv_obj_add_flag(s_status, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_clock) {
        lv_obj_add_flag(s_clock, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_credit) {
        lv_obj_add_flag(s_credit, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_msg) {
        lv_obj_add_flag(s_msg, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_hint) {
        lv_obj_add_flag(s_hint, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_toast) {
        lv_obj_add_flag(s_toast, LV_OBJ_FLAG_HIDDEN);
    }
    layout_cardinals();
    apply_theme();
    radar_plot_set_range_labels(25);
    apply_shift();
}

void radar_plot_set_visible(bool visible)
{
    if (!s_clip) {
        return;
    }
    if (visible) {
        lv_obj_remove_flag(s_clip, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_clip, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_toast, LV_OBJ_FLAG_HIDDEN);
    }
}

void radar_plot_set_shift(int ox, int oy)
{
    s_ox = ox;
    s_oy = oy;
    apply_shift();
}

typedef struct {
    uint32_t ring;
    uint32_t ring_outer;
    uint32_t tick;
    uint32_t cardinal;
    uint32_t north;
    uint32_t text;
    uint32_t credit;
    uint32_t section;
    uint32_t aircraft;
    uint32_t chevron;
    uint32_t home;
    uint32_t label;
    uint32_t dim;
} theme_col_t;

static const theme_col_t s_themes[RADAR_THEME_COUNT] = {
    {0x1E2A33, 0x2E3D49, 0x1E2A33, 0x5A6B78, 0xFF5A36, 0xE6E6E6, 0xE6E6E6, 0x121A22, 0, 0x8A8A8A, 0xFFFFFF,
     0xE6E6E6, 0x9E9E9E},
    {0x145C28, 0x2EE56A, 0x145C28, 0x3DDC6A, 0xB6FF9A, 0xC8FFC0, 0xE8FFE4, 0x062010, 0x39FF14, 0x1F6B38, 0x9DFFB0,
     0xC8FFC0, 0x1F6B38},
    {0x6B4A12, 0xE0A030, 0x6B4A12, 0xE0A030, 0xFFE0A0, 0xFFD580, 0xFFE8C0, 0x1A1004, 0xFFBF00, 0x8A6A30, 0xFFE0A0,
     0xFFD580, 0x8A6A30},
    {0x123A4A, 0x3EC6E0, 0x123A4A, 0x4FC3F7, 0xB3E5FC, 0xB3E5FC, 0xE0F7FA, 0x041018, 0x00E5FF, 0x3D6A78, 0xB3E5FC,
     0xB3E5FC, 0x3D6A78},
    {0x4A1212, 0xE05050, 0x4A1212, 0xFF8A80, 0xFFCDD2, 0xFF8A80, 0xFFCDD2, 0x140404, 0xFF5252, 0x6B3030, 0xFFCDD2,
     0xFF8A80, 0x6B3030},
};

static const float s_sec_deg[4] = {315.0f, 45.0f, 135.0f, 225.0f};
static const float s_card_deg[4] = {0.0f, 90.0f, 180.0f, 270.0f};

static uint32_t utf8_one(const char *s, int *len)
{
    const unsigned char *u = (const unsigned char *)s;
    if (u[0] == 0) {
        *len = 0;
        return 0;
    }
    if (u[0] < 0x80) {
        *len = 1;
        return u[0];
    }
    if ((u[0] & 0xE0) == 0xC0 && u[1] != 0) {
        *len = 2;
        return ((uint32_t)(u[0] & 0x1F) << 6) | (u[1] & 0x3F);
    }
    if ((u[0] & 0xF0) == 0xE0 && u[1] != 0 && u[2] != 0) {
        *len = 3;
        return ((uint32_t)(u[0] & 0x0F) << 12) | ((uint32_t)(u[1] & 0x3F) << 6) | (u[2] & 0x3F);
    }
    *len = 1;
    return u[0];
}

static float norm_deg(float deg)
{
    while (deg < 0.0f) {
        deg += 360.0f;
    }
    while (deg >= 360.0f) {
        deg -= 360.0f;
    }
    return deg;
}

/* Glyphs sit on the ring, each rotated to the tangent. The lower half is
 * flipped so the line stays upright, and those strings run counter-clockwise
 * so they still read left to right. */
static void layout_curved(lv_obj_t **slots, int slot_n, const char *text, float center_deg, uint32_t rgb)
{
    const float radius = (float)(RADAR_RING_IN + RADAR_RING_OUT) / 2.0f;
    const float gap = 1.0f;
    char bytes[GLYPH_MAX][8];
    int widths[GLYPH_MAX];
    int n = 0;
    const char *p = text ? text : "";
    while (*p && n < slot_n && n < GLYPH_MAX) {
        int len = 0;
        uint32_t cp = utf8_one(p, &len);
        if (len <= 0) {
            break;
        }
        if (len > 7) {
            len = 1;
        }
        memcpy(bytes[n], p, (size_t)len);
        bytes[n][len] = '\0';
        int adv = (int)lv_font_get_glyph_width(RING_FONT, cp, 0);
        widths[n] = adv > 0 ? adv : 4;
        n++;
        p += len;
    }
    for (int i = 0; i < slot_n; i++) {
        if (!slots[i]) {
            continue;
        }
        if (i >= n) {
            lv_obj_add_flag(slots[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_label_set_text(slots[i], bytes[i]);
        lv_obj_set_style_text_color(slots[i], lv_color_hex(rgb), 0);
        lv_obj_update_layout(slots[i]);
        int w = lv_obj_get_width(slots[i]);
        if (w > 0) {
            widths[i] = w;
        }
    }
    if (n == 0) {
        return;
    }
    float total = 0.0f;
    for (int i = 0; i < n; i++) {
        total += (float)widths[i];
    }
    if (n > 1) {
        total += gap * (float)(n - 1);
    }
    bool lower = center_deg > 90.0f && center_deg < 270.0f;
    float dir = lower ? -1.0f : 1.0f;
    float span = total / radius * (180.0f / (float)M_PI);
    float cursor = center_deg - dir * span / 2.0f;
    float gap_deg = gap / radius * (180.0f / (float)M_PI);
    for (int i = 0; i < n; i++) {
        if (!slots[i]) {
            continue;
        }
        float gw = (float)widths[i] / radius * (180.0f / (float)M_PI);
        float mid = norm_deg(cursor + dir * gw / 2.0f);
        float rad = mid * (float)M_PI / 180.0f;
        lv_obj_t *lbl = slots[i];
        int w = lv_obj_get_width(lbl);
        int h = lv_obj_get_height(lbl);
        if (w < 1) {
            w = widths[i];
        }
        if (h < 1) {
            h = RING_FONT->line_height;
        }
        int x = 228 + (int)lroundf(sinf(rad) * radius) - w / 2;
        int y = 228 - (int)lroundf(cosf(rad) * radius) - h / 2;
        lv_obj_set_pos(lbl, x, y);
        float rot = lower ? mid + 180.0f : mid;
        lv_obj_set_style_transform_pivot_x(lbl, w / 2, 0);
        lv_obj_set_style_transform_pivot_y(lbl, h / 2, 0);
        lv_obj_set_style_transform_rotation(lbl, (int32_t)lroundf(norm_deg(rot) * 10.0f), 0);
        lv_obj_remove_flag(lbl, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(lbl);
        cursor += dir * (gw + gap_deg);
    }
}

static void layout_cardinals(void)
{
    const char *names[] = {"N", "E", "S", "W"};
    const theme_col_t *t = &s_themes[s_theme_id < RADAR_THEME_COUNT ? s_theme_id : 0];
    for (int i = 0; i < 4; i++) {
        layout_curved(&s_card[i], 1, names[i], s_card_deg[i], i == 0 ? t->north : t->cardinal);
    }
}

static void apply_theme(void)
{
    const theme_col_t *t = &s_themes[s_theme_id < RADAR_THEME_COUNT ? s_theme_id : 0];
    for (int i = 0; i < 3; i++) {
        uint32_t col = (i == 2) ? t->ring_outer : t->ring;
        if (s_rings[i]) {
            lv_obj_set_style_border_color(s_rings[i], lv_color_hex(col), 0);
        }
    }
    for (int i = 0; i < 12; i++) {
        if (s_tick[i]) {
            lv_obj_set_style_line_color(s_tick[i], lv_color_hex(t->tick), 0);
        }
    }
    for (int i = 0; i < 4; i++) {
        if (s_card[i]) {
            lv_obj_set_style_text_color(s_card[i], lv_color_hex(i == 0 ? t->north : t->cardinal), 0);
            lv_obj_move_foreground(s_card[i]);
        }
        if (s_arc[i]) {
            lv_obj_set_style_arc_color(s_arc[i], lv_color_hex(t->section), LV_PART_MAIN);
            lv_obj_set_style_arc_color(s_arc[i], lv_color_hex(t->section), LV_PART_INDICATOR);
        }
        if (s_rim[i]) {
            lv_obj_set_style_arc_color(s_rim[i], lv_color_hex(t->ring_outer), LV_PART_MAIN);
            lv_obj_set_style_arc_color(s_rim[i], lv_color_hex(t->ring_outer), LV_PART_INDICATOR);
        }
        uint32_t col = (i == 3) ? t->credit : t->text;
        for (int g = 0; g < GLYPH_MAX; g++) {
            if (s_glyph[i][g]) {
                lv_obj_set_style_text_color(s_glyph[i][g], lv_color_hex(col), 0);
            }
        }
    }
    if (s_home) {
        lv_obj_set_style_bg_color(s_home, lv_color_hex(t->home), 0);
    }
    for (int i = 0; i < 2; i++) {
        if (s_cross[i]) {
            lv_obj_set_style_line_color(s_cross[i], lv_color_hex(t->home), 0);
        }
    }
    if (s_edge) {
        lv_obj_set_style_image_recolor(s_edge, lv_color_hex(t->chevron), 0);
    }
    for (int i = 0; i < LABEL_MAX; i++) {
        if (s_lab1[i]) {
            lv_obj_set_style_text_color(s_lab1[i], lv_color_hex(t->label), 0);
        }
    }
}

void radar_plot_set_theme(uint8_t theme)
{
    s_theme_id = theme < RADAR_THEME_COUNT ? theme : RADAR_THEME_CLASSIC;
    apply_theme();
}

void radar_plot_set_range_labels(double range_display)
{
    (void)range_display;
    for (int i = 0; i < 3; i++) {
        if (s_ring_lbl[i]) {
            lv_label_set_text(s_ring_lbl[i], "");
            lv_obj_add_flag(s_ring_lbl[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static void set_section(int index, const char *text)
{
    if (index < 0 || index > 3 || !s_glyph[index][0]) {
        return;
    }
    char line[48];
    line[0] = '\0';
    if (text && text[0]) {
        snprintf(line, sizeof(line), "%.47s", text);
        char *nl = strchr(line, '\n');
        if (nl) {
            *nl = '\0';
        }
    }
    const theme_col_t *t = &s_themes[s_theme_id < RADAR_THEME_COUNT ? s_theme_id : 0];
    uint32_t col = (index == 3) ? t->credit : t->text;
    layout_curved(s_glyph[index], GLYPH_MAX, line, s_sec_deg[index], col);
}

void radar_plot_set_status(uint32_t dot_rgb, const char *text)
{
    (void)dot_rgb;
    set_section(0, text);
}

void radar_plot_set_clock(const char *text)
{
    set_section(1, text && text[0] ? text : "--:--");
}

void radar_plot_set_credit(const char *text)
{
    set_section(3, text && text[0] ? text : "Data: adsb.fi");
}

void radar_plot_set_message(const char *message, uint32_t rgb, const char *hint)
{
    (void)rgb;
    const char *text = (hint && hint[0]) ? hint : ((message && message[0]) ? message : "");
    set_section(2, text);
}

void radar_plot_set_toast(const char *text, lv_opa_t opa)
{
    (void)text;
    (void)opa;
    if (s_toast) {
        lv_obj_add_flag(s_toast, LV_OBJ_FLAG_HIDDEN);
    }
}

static uint32_t blip_color(const radar_track_view_t *t)
{
    const theme_col_t *theme = &s_themes[s_theme_id < RADAR_THEME_COUNT ? s_theme_id : 0];
    if (t->emergency) {
        return s_theme_id == RADAR_THEME_CLASSIC ? 0xFF1744 : theme->text;
    }
    if (theme->aircraft) {
        return (t->on_ground || !t->has_alt) ? theme->dim : theme->aircraft;
    }
    if (t->on_ground || !t->has_alt || t->alt_ft < 1000) {
        return 0x9E9E9E;
    }
    if (t->alt_ft < 10000) {
        return 0x00E5FF;
    }
    if (t->alt_ft < 25000) {
        return 0x76FF03;
    }
    if (t->alt_ft < 35000) {
        return 0xFFC400;
    }
    return 0xFF4FD8;
}

static void format_alt(const radar_track_view_t *t, bool metric, char *out, size_t n)
{
    if (t->on_ground) {
        snprintf(out, n, "GND");
        return;
    }
    if (!t->has_alt) {
        snprintf(out, n, "--");
        return;
    }
    double value = metric ? (double)t->alt_ft * 0.3048 : (double)t->alt_ft;
    int hundreds = (int)lround(value / 100.0);
    const char *mark = "";
    if (t->has_rate && t->baro_rate > 500.0f) {
        mark = LV_SYMBOL_UP;
    } else if (t->has_rate && t->baro_rate < -500.0f) {
        mark = LV_SYMBOL_DOWN;
    }
    snprintf(out, n, "%d%s", hundreds, mark);
}

typedef struct {
    int x, y, w, h;
} box_t;

static bool boxes_hit(box_t a, box_t b)
{
    return a.x < b.x + b.w && a.x + a.w > b.x && a.y < b.y + b.h && a.y + a.h > b.y;
}

static bool box_in_clip(box_t b)
{
    const int xs[] = {b.x, b.x + b.w};
    const int ys[] = {b.y, b.y + b.h};
    for (int i = 0; i < 2; i++) {
        for (int j = 0; j < 2; j++) {
            int dx = xs[i] - RADAR_CX;
            int dy = ys[j] - RADAR_CY;
            if (dx * dx + dy * dy > RADAR_CLIP_R * RADAR_CLIP_R) {
                return false;
            }
        }
    }
    return true;
}

void radar_plot_update(const radar_track_view_t *tracks, int count, double home_lat, double home_lon,
                       double range_km, bool metric, int label_mode, bool trails, plot_mode_t mode,
                       const char *selected_hex)
{
    for (int i = 0; i < TRAIL_DRAW; i++) {
        for (int t = 0; t < 5; t++) {
            lv_obj_add_flag(s_trail[i][t], LV_OBJ_FLAG_HIDDEN);
        }
    }
    for (int i = 0; i < LABEL_MAX; i++) {
        lv_obj_add_flag(s_lab1[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_lab2[i], LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_add_flag(s_select, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_edge, LV_OBJ_FLAG_HIDDEN);
    s_slot_n = 0;
    if (mode == PLOT_HIDDEN || !tracks || count <= 0 || range_km < 0.01) {
        for (int i = 0; i < DRAW_MAX; i++) {
            s_slot[i].used = false;
            lv_obj_add_flag(s_slot[i].img, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_slot[i].box, LV_OBJ_FLAG_HIDDEN);
        }
        return;
    }

    int cand[ADSB_MAX_KEEP];
    int cand_x[ADSB_MAX_KEEP];
    int cand_y[ADSB_MAX_KEEP];
    int cand_n = 0;
    for (int i = 0; i < count && cand_n < ADSB_MAX_KEEP; i++) {
        int sx = 0;
        int sy = 0;
        bool inside = false;
        radar_project(tracks[i].lat, tracks[i].lon, home_lat, home_lon, range_km, &sx, &sy, &inside);
        if (!inside) {
            continue;
        }
        cand[cand_n] = i;
        cand_x[cand_n] = sx;
        cand_y[cand_n] = sy;
        cand_n++;
    }
    for (int a = 0; a < cand_n; a++) {
        for (int b = a + 1; b < cand_n; b++) {
            if (tracks[cand[b]].dist_km < tracks[cand[a]].dist_km) {
                int tmp = cand[a];
                cand[a] = cand[b];
                cand[b] = tmp;
                tmp = cand_x[a];
                cand_x[a] = cand_x[b];
                cand_x[b] = tmp;
                tmp = cand_y[a];
                cand_y[a] = cand_y[b];
                cand_y[b] = tmp;
            }
        }
    }
    if (cand_n == 0) {
        int nearest = 0;
        for (int i = 1; i < count; i++) {
            if (tracks[i].dist_km < tracks[nearest].dist_km) {
                nearest = i;
            }
        }
        double east = 0;
        double north = 0;
        double dist = 0;
        radar_offset_km(tracks[nearest].lat, tracks[nearest].lon, home_lat, home_lon, &east, &north, &dist, NULL);
        if (dist > 0.05) {
            double rim = (double)RADAR_PLOT_R - 10.0;
            int sx = (int)lround((double)RADAR_CX + east / dist * rim);
            int sy = (int)lround((double)RADAR_CY - north / dist * rim);
            lv_image_set_rotation(s_edge, (int32_t)lroundf(tracks[nearest].track_deg * 10.0f));
            lv_obj_set_style_image_recolor(
                s_edge, lv_color_hex(s_themes[s_theme_id < RADAR_THEME_COUNT ? s_theme_id : 0].chevron), 0);
            lv_obj_set_style_image_recolor_opa(s_edge, LV_OPA_COVER, 0);
            lv_obj_set_style_opa(s_edge, LV_OPA_COVER, 0);
            lv_obj_set_pos(s_edge, (sx - 5) - IMG_N / 2, (sy - 5) - IMG_N / 2);
            lv_obj_remove_flag(s_edge, LV_OBJ_FLAG_HIDDEN);
        }
    }
    int order[DRAW_MAX];
    int drawn = 0;
    int best_sel = -1;
    double best_dist = 1e12;
    int limit = cand_n < DRAW_MAX ? cand_n : DRAW_MAX;
    for (int c = 0; c < limit; c++) {
        int i = cand[c];
        int sx = cand_x[c];
        int sy = cand_y[c];
        int slot = drawn++;
        order[slot] = i;
        slot_t *s = &s_slot[slot];
        s->used = true;
        s->sx = sx;
        s->sy = sy;
        s->emergency = tracks[i].emergency;
        memcpy(s->hex, tracks[i].hex, sizeof(s->hex));
        uint32_t color = (mode == PLOT_HOLLOW && !tracks[i].emergency)
                             ? s_themes[s_theme_id < RADAR_THEME_COUNT ? s_theme_id : 0].dim
                             : blip_color(&tracks[i]);
        s->opa = (mode == PLOT_FADED) ? LV_OPA_50 : LV_OPA_COVER;
        if (s->emergency && !s_blink_on) {
            s->opa = LV_OPA_TRANSP;
        }
        bool hollow = mode == PLOT_HOLLOW || tracks[i].on_ground;
        int lx = sx - 5;
        int ly = sy - 5;
        if (!tracks[i].on_ground && tracks[i].has_track) {
            lv_obj_add_flag(s->box, LV_OBJ_FLAG_HIDDEN);
            lv_image_set_src(s->img, hollow ? &s_outline_dsc : &s_filled_dsc);
            lv_image_set_rotation(s->img, (int32_t)lroundf(tracks[i].track_deg * 10.0f));
            lv_obj_set_style_image_recolor(s->img, lv_color_hex(color), 0);
            lv_obj_set_style_image_recolor_opa(s->img, LV_OPA_COVER, 0);
            lv_obj_set_style_opa(s->img, s->opa, 0);
            lv_obj_set_pos(s->img, lx - IMG_N / 2, ly - IMG_N / 2);
            lv_obj_remove_flag(s->img, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s->img, LV_OBJ_FLAG_HIDDEN);
            int size = tracks[i].on_ground ? 7 : 9;
            lv_obj_set_size(s->box, size, size);
            lv_obj_set_pos(s->box, lx - size / 2, ly - size / 2);
            lv_obj_set_style_radius(s->box, tracks[i].on_ground ? 0 : LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_border_width(s->box, (tracks[i].on_ground || hollow) ? 1 : 0, 0);
            lv_obj_set_style_border_color(s->box, lv_color_hex(color), 0);
            lv_obj_set_style_bg_color(s->box, lv_color_hex(color), 0);
            lv_obj_set_style_bg_opa(s->box, (tracks[i].on_ground || hollow) ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
            lv_obj_set_style_opa(s->box, s->opa, 0);
            lv_obj_remove_flag(s->box, LV_OBJ_FLAG_HIDDEN);
        }
        if (selected_hex && selected_hex[0] && strcmp(selected_hex, tracks[i].hex) == 0) {
            best_sel = slot;
        }
        if (tracks[i].dist_km < best_dist) {
            best_dist = tracks[i].dist_km;
        }
        (void)best_dist;
    }
    s_slot_n = drawn;
    for (int i = drawn; i < DRAW_MAX; i++) {
        s_slot[i].used = false;
        lv_obj_add_flag(s_slot[i].img, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_slot[i].box, LV_OBJ_FLAG_HIDDEN);
    }
    if (best_sel >= 0) {
        lv_obj_set_pos(s_select, (s_slot[best_sel].sx - 5) - 14, (s_slot[best_sel].sy - 5) - 14);
        lv_obj_remove_flag(s_select, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(s_select);
    }

    if (trails && mode != PLOT_HOLLOW) {
        int dots = drawn < TRAIL_DRAW ? drawn : TRAIL_DRAW;
        for (int s = 0; s < dots; s++) {
            const radar_track_view_t *t = &tracks[order[s]];
            uint32_t color = blip_color(t);
            int n = t->trail_n;
            if (n > 5) {
                n = 5;
            }
            for (int k = 0; k < n; k++) {
                int tx = 0;
                int ty = 0;
                bool inside = false;
                radar_project(t->trail_lat[k], t->trail_lon[k], home_lat, home_lon, range_km, &tx, &ty, &inside);
                if (!inside) {
                    continue;
                }
                lv_obj_set_pos(s_trail[s][k], (tx - 5) - 1, (ty - 5) - 1);
                lv_obj_set_style_bg_color(s_trail[s][k], lv_color_hex(color), 0);
                lv_obj_set_style_bg_opa(s_trail[s][k], (lv_opa_t)(255 * 35 / 100), 0);
                lv_obj_remove_flag(s_trail[s][k], LV_OBJ_FLAG_HIDDEN);
            }
        }
    }

    /* Label priority: selected, emergency, then nearest. */
    int rank[DRAW_MAX];
    for (int i = 0; i < drawn; i++) {
        rank[i] = i;
    }
    for (int a = 0; a < drawn; a++) {
        for (int b = a + 1; b < drawn; b++) {
            const radar_track_view_t *ta = &tracks[order[rank[a]]];
            const radar_track_view_t *tb = &tracks[order[rank[b]]];
            bool a_sel = best_sel == rank[a];
            bool b_sel = best_sel == rank[b];
            int pa = a_sel ? 0 : (ta->emergency ? 1 : 2);
            int pb = b_sel ? 0 : (tb->emergency ? 1 : 2);
            bool swap = false;
            if (pb < pa) {
                swap = true;
            } else if (pb == pa && pa == 2 && tb->dist_km < ta->dist_km) {
                swap = true;
            }
            if (swap) {
                int tmp = rank[a];
                rank[a] = rank[b];
                rank[b] = tmp;
            }
        }
    }

    box_t blocked[LABEL_MAX + 3];
    int blocked_n = 0;

    int labels = 0;
    for (int r = 0; r < drawn && labels < LABEL_MAX; r++) {
        int slot = rank[r];
        const radar_track_view_t *t = &tracks[order[slot]];
        bool selected = slot == best_sel;
        bool forced = selected || t->emergency;
        if (!forced) {
            if (label_mode == 2) {
                continue;
            }
            if (label_mode == 1) {
                continue;
            }
            if (labels >= 6) {
                break;
            }
        }
        char line2[16];
        format_alt(t, metric, line2, sizeof(line2));
        lv_label_set_text(s_lab1[labels], t->callsign);
        lv_label_set_text(s_lab2[labels], line2);
        lv_obj_set_style_text_color(s_lab2[labels], lv_color_hex(blip_color(t)), 0);
        lv_obj_set_style_opa(s_lab1[labels], (mode == PLOT_FADED) ? LV_OPA_50 : LV_OPA_COVER, 0);
        lv_obj_set_style_opa(s_lab2[labels], (mode == PLOT_FADED) ? LV_OPA_50 : LV_OPA_COVER, 0);
        lv_obj_update_layout(s_lab1[labels]);
        lv_obj_update_layout(s_lab2[labels]);
        int w1 = lv_obj_get_width(s_lab1[labels]);
        int w2 = lv_obj_get_width(s_lab2[labels]);
        int h1 = lv_obj_get_height(s_lab1[labels]);
        int h2 = lv_obj_get_height(s_lab2[labels]);
        int w = w1 > w2 ? w1 : w2;
        int h = h1 + h2;
        int sx = s_slot[slot].sx;
        int sy = s_slot[slot].sy;
        const int oxs[4] = {12, -(12 + w), -w / 2, -w / 2};
        const int oys[4] = {-h / 2, -h / 2, -(12 + h), 12};
        int pick = -1;
        box_t chosen = {0};
        for (int p = 0; p < 4; p++) {
            box_t b = {.x = sx + oxs[p], .y = sy + oys[p], .w = w, .h = h};
            if (!box_in_clip(b)) {
                continue;
            }
            bool hit = false;
            for (int q = 0; q < blocked_n; q++) {
                if (boxes_hit(b, blocked[q])) {
                    hit = true;
                    break;
                }
            }
            if (!hit) {
                pick = p;
                chosen = b;
                break;
            }
        }
        if (pick < 0) {
            if (!forced) {
                continue;
            }
            chosen = (box_t){.x = sx + 12, .y = sy - h / 2, .w = w, .h = h};
        }
        lv_obj_set_pos(s_lab1[labels], (chosen.x - 5), (chosen.y - 5));
        lv_obj_set_pos(s_lab2[labels], (chosen.x - 5), (chosen.y - 5) + h1);
        lv_obj_remove_flag(s_lab1[labels], LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_lab2[labels], LV_OBJ_FLAG_HIDDEN);
        if (blocked_n < (int)(sizeof(blocked) / sizeof(blocked[0]))) {
            blocked[blocked_n++] = chosen;
        }
        labels++;
        if (!forced && labels >= 6) {
            break;
        }
    }
    for (int i = 0; i < 4; i++) {
        if (s_card[i]) {
            lv_obj_move_foreground(s_card[i]);
        }
        for (int g = 0; g < GLYPH_MAX; g++) {
            if (s_glyph[i][g] && !lv_obj_has_flag(s_glyph[i][g], LV_OBJ_FLAG_HIDDEN)) {
                lv_obj_move_foreground(s_glyph[i][g]);
            }
        }
    }
}

void radar_plot_blink(bool visible)
{
    s_blink_on = visible;
    for (int i = 0; i < s_slot_n; i++) {
        if (!s_slot[i].used || !s_slot[i].emergency) {
            continue;
        }
        lv_opa_t opa = visible ? LV_OPA_COVER : LV_OPA_TRANSP;
        lv_obj_set_style_opa(s_slot[i].img, opa, 0);
        lv_obj_set_style_opa(s_slot[i].box, opa, 0);
    }
}

int radar_plot_hit(int screen_x, int screen_y)
{
    int best = -1;
    int best_d = 24 * 24 + 1;
    for (int i = 0; i < s_slot_n; i++) {
        if (!s_slot[i].used) {
            continue;
        }
        int dx = screen_x - s_slot[i].sx;
        int dy = screen_y - s_slot[i].sy;
        int d = dx * dx + dy * dy;
        if (d <= 24 * 24 && d < best_d) {
            best = i;
            best_d = d;
        }
    }
    return best;
}

bool radar_plot_blip_xy(int index, int *screen_x, int *screen_y)
{
    if (index < 0 || index >= s_slot_n || !s_slot[index].used) {
        return false;
    }
    if (screen_x) {
        *screen_x = s_slot[index].sx;
    }
    if (screen_y) {
        *screen_y = s_slot[index].sy;
    }
    return true;
}

int radar_plot_count(void)
{
    return s_slot_n;
}

const char *radar_plot_hex(int index)
{
    if (index < 0 || index >= s_slot_n || !s_slot[index].used) {
        return "";
    }
    return s_slot[index].hex;
}
