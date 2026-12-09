/*
 * Copyright 2026 Kyle Kanderka
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "radar_model.h"

#include "lvgl.h"

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    PLOT_NORMAL = 0,
    PLOT_FADED,
    PLOT_HOLLOW,
    PLOT_HIDDEN,
} plot_mode_t;

void radar_plot_init(lv_obj_t *screen);
void radar_plot_set_visible(bool visible);
void radar_plot_set_shift(int ox, int oy);
void radar_plot_set_theme(uint8_t theme);
void radar_plot_set_range_labels(double range_display);
void radar_plot_set_status(uint32_t dot_rgb, const char *text);
void radar_plot_set_clock(const char *text);
void radar_plot_set_credit(const char *text);
void radar_plot_set_message(const char *message, uint32_t rgb, const char *hint);
void radar_plot_set_toast(const char *text, lv_opa_t opa);
void radar_plot_update(const radar_track_view_t *tracks, int count, double home_lat, double home_lon,
                       double range_km, bool metric, int label_mode, bool trails, plot_mode_t mode,
                       const char *selected_hex);
void radar_plot_blink(bool visible);
int radar_plot_hit(int screen_x, int screen_y);
bool radar_plot_blip_xy(int index, int *screen_x, int *screen_y);
int radar_plot_count(void);
const char *radar_plot_hex(int index);
