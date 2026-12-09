/*
 * Copyright 2026 Kyle Kanderka
 *
 * SPDX-License-Identifier: MIT
 *
 * Screen modes: radar, detail, settings, and the Wi-Fi setup card.
 * Touch is read from the indev. A 1 s press opens settings. Two taps
 * inside 300 ms are a double-tap. The knob is only the two direction switches.
 */

#include "radar_ui.h"

#include "knob_board.h"
#include "knob_hub.h"
#include "knob_input.h"
#include "radar_config.h"
#include "radar_geo.h"
#include "radar_model.h"
#include "radar_plot.h"
#include "radar_wifi.h"

#include "esp_timer.h"
#include "lvgl.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

typedef enum {
    UI_RADAR = 0,
    UI_DETAIL,
    UI_SETTINGS,
    UI_SETUP,
} ui_mode_t;

enum {
    ROW_UNITS = 0,
    ROW_RANGE,
    ROW_THEME,
    ROW_LABELS,
    ROW_TRAILS,
    ROW_BRIGHT,
    ROW_NIGHT,
    ROW_BURN,
    ROW_HOME,
    ROW_WIFI,
    ROW_SETUP,
    ROW_UPDATE,
    ROW_AUTO,
    ROW_ABOUT,
    ROW_BACK,
    ROW_COUNT
};

static ui_mode_t s_mode = UI_RADAR;
static bool s_radio_ok = true;
static int s_range = 2;
static char s_selected[12];
static char s_toast_text[16];
static radar_track_view_t s_tracks[ADSB_MAX_KEEP];
static int s_highlight;
static bool s_editing;
static bool s_about;
static bool s_setup_error;
static int s_shift_step;
static int64_t s_shift_us;
static int64_t s_idle_us;
static int64_t s_toast_us;
static int64_t s_draw_us;
static int64_t s_set_us;
static int64_t s_blink_us;
static int64_t s_dim_us;
static int s_applied_bright = -1;
static bool s_blink = true;
static bool s_ignore_tap;
static int64_t s_ignore_until;

static lv_obj_t *s_detail;
static lv_obj_t *s_d_call;
static lv_obj_t *s_d_type;
static lv_obj_t *s_d_alt;
static lv_obj_t *s_d_gs;
static lv_obj_t *s_d_trk;
static lv_obj_t *s_d_dist;
static lv_obj_t *s_d_sqk;
static lv_obj_t *s_d_age;
static lv_obj_t *s_d_arrow;
static lv_point_precise_t s_arrow_pts[2];

static lv_obj_t *s_settings;
static lv_obj_t *s_set_title;
static lv_obj_t *s_hi;
static lv_obj_t *s_row[5];
static lv_obj_t *s_about_box;
static lv_obj_t *s_about_lbl[4];

static lv_obj_t *s_setup;
static lv_obj_t *s_setup_lbl[8];

static bool s_down;
static bool s_long;
static bool s_moved;
static int64_t s_down_us;
static lv_point_t s_origin;
static bool s_tap_wait;
static int64_t s_tap_us;
static lv_point_t s_tap_pt;
static int s_tap_hit;

static const int s_shift_x[4] = {2, 0, -2, 0};
static const int s_shift_y[4] = {0, 2, 0, -2};

static lv_obj_t *ui_label(lv_obj_t *parent, const lv_font_t *font, uint32_t rgb)
{
    lv_obj_t *lbl = lv_label_create(parent);
    lv_obj_remove_style_all(lbl);
    lv_obj_set_style_text_font(lbl, font, 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(rgb), 0);
    lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
    return lbl;
}

static void touch_idle(void)
{
    s_idle_us = esp_timer_get_time();
}

static bool night_now(const radar_config_t *cfg)
{
    if (!cfg->night_dim) {
        return false;
    }
    time_t now = time(NULL);
    if (now < 1700000000) {
        return false;
    }
    struct tm local;
    localtime_r(&now, &local);
    return local.tm_hour >= 22 || local.tm_hour < 7;
}

static void apply_brightness(const radar_config_t *cfg)
{
    int level = night_now(cfg) ? 20 : cfg->brightness;
    if (level == s_applied_bright) {
        return;
    }
    if (knob_board_display_brightness_set(level) == ESP_OK) {
        s_applied_bright = level;
    }
}

static void show_mode(ui_mode_t mode)
{
    s_mode = mode;
    touch_idle();
    s_editing = false;
    s_about = false;
    radar_plot_set_visible(mode == UI_RADAR);
    if (mode == UI_DETAIL) {
        lv_obj_remove_flag(s_detail, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_detail, LV_OBJ_FLAG_HIDDEN);
    }
    if (mode == UI_SETTINGS) {
        lv_obj_remove_flag(s_settings, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_settings, LV_OBJ_FLAG_HIDDEN);
    }
    if (mode == UI_SETUP) {
        lv_obj_remove_flag(s_setup, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_setup, LV_OBJ_FLAG_HIDDEN);
    }
}

static void refresh_radar(void);

static void toast_range(void)
{
    snprintf(s_toast_text, sizeof(s_toast_text), "%d nm", radar_range_nm_step(s_range));
    s_toast_us = 0;
    radar_plot_set_toast(NULL, LV_OPA_TRANSP);
    radar_plot_set_range_labels((double)radar_range_nm_step(s_range));
    radar_model_set_range_index(s_range);
    refresh_radar();
}

static int step_index(int index, int delta, int count)
{
    int next = index + delta;
    if (next < 0) {
        return 0;
    }
    if (next >= count) {
        return count - 1;
    }
    return next;
}

static void cycle_units(int delta)
{
    radar_config_t cfg;
    radar_config_get(&cfg);
    int code = (cfg.units_nm ? 2 : 0) + (cfg.units_m ? 1 : 0);
    code = (code + delta) & 3;
    if (delta < 0) {
        code = (code + 4) & 3;
    }
    cfg.units_nm = (code & 2) ? 1 : 0;
    cfg.units_m = (code & 1) ? 1 : 0;
    radar_config_set(&cfg);
    toast_range();
}

static const char *label_name(uint8_t mode)
{
    if (mode == RADAR_LABEL_SELECTED) {
        return "Selected";
    }
    if (mode == RADAR_LABEL_OFF) {
        return "Off";
    }
    return "All";
}

static void row_text(const radar_config_t *cfg, int row, char *out, size_t n)
{
    radar_wifi_status_t wifi;
    radar_wifi_status(&wifi);
    radar_link_t link;
    radar_model_snapshot(NULL, 0, &link);
    switch (row) {
    case ROW_UNITS:
        snprintf(out, n, "Units  %s / %s", cfg->units_nm ? "nm" : "km", cfg->units_m ? "m" : "ft");
        break;
    case ROW_RANGE:
        snprintf(out, n, "Default range  %d nm", radar_range_nm_step(cfg->range_idx));
        break;
    case ROW_THEME:
        snprintf(out, n, "Theme  %s",
                 cfg->theme == RADAR_THEME_GREEN   ? "Green"
                 : cfg->theme == RADAR_THEME_AMBER ? "Amber"
                 : cfg->theme == RADAR_THEME_CYAN  ? "Cyan"
                 : cfg->theme == RADAR_THEME_RED   ? "Red"
                                                   : "Classic");
        break;
    case ROW_LABELS:
        snprintf(out, n, "Labels  %s", label_name(cfg->labels));
        break;
    case ROW_TRAILS:
        snprintf(out, n, "Trails  %s", cfg->trails ? "On" : "Off");
        break;
    case ROW_BRIGHT:
        snprintf(out, n, "Brightness  %u%%", (unsigned)cfg->brightness);
        break;
    case ROW_NIGHT:
        snprintf(out, n, "Night dim  %s", cfg->night_dim ? "22:00-07:00" : "Off");
        break;
    case ROW_BURN:
        snprintf(out, n, "Burn-in shift  %s", cfg->burn_in ? "On" : "Off");
        break;
    case ROW_HOME:
        snprintf(out, n, "Home  %.3f %.3f", cfg->lat, cfg->lon);
        break;
    case ROW_WIFI: {
        const char *who = "joining";
        if (wifi.state == RADAR_WIFI_UP) {
            who = wifi.ip[0] ? wifi.ip : wifi.ssid;
        } else if (wifi.state == RADAR_WIFI_PORTAL) {
            who = "setup";
        }
        if (link.have_fix) {
            int64_t raw = (esp_timer_get_time() - link.ok_us) / 1000000LL;
            int age_s = raw > 999999 ? 999999 : (int)raw;
            snprintf(out, n, "Wi-Fi  %.16s  %ds", who, age_s);
        } else {
            snprintf(out, n, "Wi-Fi  %.16s", who);
        }
        break;
    }
    case ROW_SETUP:
        snprintf(out, n, "Wi-Fi setup");
        break;
    case ROW_UPDATE:
        snprintf(out, n, "Updates  %.16s", knob_hub_status());
        break;
    case ROW_AUTO:
        snprintf(out, n, "Auto-check  %s", knob_hub_auto_check() ? "On" : "Off");
        break;
    case ROW_ABOUT:
        snprintf(out, n, "About");
        break;
    default:
        snprintf(out, n, "Back");
        break;
    }
}

static void refresh_settings(void)
{
    radar_config_t cfg;
    radar_config_get(&cfg);
    if (s_about) {
        lv_obj_add_flag(s_hi, LV_OBJ_FLAG_HIDDEN);
        for (int i = 0; i < 5; i++) {
            lv_obj_add_flag(s_row[i], LV_OBJ_FLAG_HIDDEN);
        }
        lv_obj_remove_flag(s_about_box, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(s_about_lbl[0], "Desk Radar " RADAR_VERSION);
        if (cfg.source == RADAR_SRC_ADSBFI) {
            lv_label_set_text(s_about_lbl[1], "Data: adsb.fi");
            lv_label_set_text(s_about_lbl[2], "https://adsb.fi/\nPersonal, non-commercial");
            lv_obj_remove_flag(s_about_lbl[1], LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(s_about_lbl[2], LV_OBJ_FLAG_HIDDEN);
        } else if (cfg.source == RADAR_SRC_ADSBLOL) {
            lv_label_set_text(s_about_lbl[1], "Data: adsb.lol");
            lv_label_set_text(s_about_lbl[2], "ODbL 1.0\nhttps://adsb.lol/");
            lv_obj_remove_flag(s_about_lbl[1], LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(s_about_lbl[2], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_label_set_text(s_about_lbl[1], "Data: readsb");
            lv_label_set_text(s_about_lbl[2], "Your local feed");
            lv_obj_remove_flag(s_about_lbl[1], LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(s_about_lbl[2], LV_OBJ_FLAG_HIDDEN);
        }
        lv_label_set_text(s_about_lbl[3], "Tap to go back");
        return;
    }
    lv_obj_add_flag(s_about_box, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(s_hi, LV_OBJ_FLAG_HIDDEN);
    int window = s_highlight - 2;
    if (window < 0) {
        window = 0;
    }
    if (window > ROW_COUNT - 5) {
        window = ROW_COUNT - 5;
    }
    int local = s_highlight - window;
    lv_obj_set_pos(s_hi, (466 - 340) / 2, 128 + local * 46 - 6);
    for (int i = 0; i < 5; i++) {
        int row = window + i;
        char text[72];
        row_text(&cfg, row, text, sizeof(text));
        lv_label_set_text(s_row[i], text);
        lv_obj_set_pos(s_row[i], 40, 128 + i * 46);
        uint32_t rgb = 0x8A8A8A;
        if (i == local) {
            rgb = s_editing ? 0xFF5A36 : 0xE6E6E6;
        }
        lv_obj_set_style_text_color(s_row[i], lv_color_hex(rgb), 0);
        lv_obj_remove_flag(s_row[i], LV_OBJ_FLAG_HIDDEN);
    }
}

static void refresh_setup(void)
{
    radar_wifi_status_t wifi;
    radar_wifi_status(&wifi);
    lv_label_set_text(s_setup_lbl[0], s_setup_error ? "Could not join Wi-Fi" : "Wi-Fi setup");
    lv_obj_set_style_text_color(s_setup_lbl[0], lv_color_hex(s_setup_error ? 0xFF5A36 : 0xE6E6E6), 0);
    lv_label_set_text(s_setup_lbl[1], "Join this network");
    lv_label_set_text(s_setup_lbl[2], RADAR_AP_SSID);
    lv_label_set_text(s_setup_lbl[3], "Pass  " RADAR_AP_PASS);
    lv_label_set_text(s_setup_lbl[4], "Then open");
    lv_label_set_text(s_setup_lbl[5], RADAR_AP_IP);
    if (wifi.reason[0] && wifi.ap_info[0]) {
        lv_label_set_text_fmt(s_setup_lbl[6], "%s\n%s", wifi.reason, wifi.ap_info);
    } else if (wifi.reason[0]) {
        lv_label_set_text(s_setup_lbl[6], wifi.reason);
    } else if (wifi.ap_info[0]) {
        lv_label_set_text(s_setup_lbl[6], wifi.ap_info);
    } else if (wifi.state == RADAR_WIFI_JOINING) {
        lv_label_set_text(s_setup_lbl[6], "Joining the saved network");
    } else {
        lv_label_set_text(s_setup_lbl[6], "Enter SSID, location, source");
    }
    radar_config_t cfg;
    radar_config_get(&cfg);
    if (cfg.provisioned && cfg.ssid[0]) {
        lv_label_set_text(s_setup_lbl[7], "Tap to go back");
        lv_obj_remove_flag(s_setup_lbl[7], LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_setup_lbl[7], LV_OBJ_FLAG_HIDDEN);
    }
}

static void fill_detail(const radar_track_view_t *tracks, int count, const radar_link_t *link, const radar_config_t *cfg)
{
    const radar_track_view_t *hit = NULL;
    for (int i = 0; i < count; i++) {
        if (strcmp(tracks[i].hex, s_selected) == 0) {
            hit = &tracks[i];
            break;
        }
    }
    if (!hit) {
        show_mode(UI_RADAR);
        s_selected[0] = '\0';
        return;
    }
    lv_label_set_text(s_d_call, hit->callsign);
    if (hit->type[0] && hit->reg[0]) {
        lv_label_set_text_fmt(s_d_type, "%s • %s", hit->type, hit->reg);
        lv_obj_remove_flag(s_d_type, LV_OBJ_FLAG_HIDDEN);
    } else if (hit->type[0] || hit->reg[0]) {
        lv_label_set_text(s_d_type, hit->type[0] ? hit->type : hit->reg);
        lv_obj_remove_flag(s_d_type, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_d_type, LV_OBJ_FLAG_HIDDEN);
    }
    uint32_t color = 0x9E9E9E;
    if (hit->emergency) {
        color = 0xFF1744;
    } else if (!hit->on_ground && hit->has_alt && hit->alt_ft >= 35000) {
        color = 0xFF4FD8;
    } else if (!hit->on_ground && hit->has_alt && hit->alt_ft >= 25000) {
        color = 0xFFC400;
    } else if (!hit->on_ground && hit->has_alt && hit->alt_ft >= 10000) {
        color = 0x76FF03;
    } else if (!hit->on_ground && hit->has_alt && hit->alt_ft >= 1000) {
        color = 0x00E5FF;
    }
    const char *mark = "";
    if (hit->has_rate && hit->baro_rate > 500) {
        mark = LV_SYMBOL_UP;
    } else if (hit->has_rate && hit->baro_rate < -500) {
        mark = LV_SYMBOL_DOWN;
    }
    if (hit->on_ground) {
        lv_label_set_text(s_d_alt, "GND");
    } else if (hit->has_alt && hit->has_rate) {
        const char *unit = cfg->units_m ? "m" : "ft";
        int alt = cfg->units_m ? (int)((double)hit->alt_ft * 0.3048 + 0.5) : hit->alt_ft;
        lv_label_set_text_fmt(s_d_alt, "%d %s %s\n%d fpm", alt, unit, mark, (int)lroundf(hit->baro_rate));
    } else if (hit->has_alt && cfg->units_m) {
        lv_label_set_text_fmt(s_d_alt, "%d m %s", (int)((double)hit->alt_ft * 0.3048 + 0.5), mark);
    } else if (hit->has_alt) {
        lv_label_set_text_fmt(s_d_alt, "%d ft %s", hit->alt_ft, mark);
    } else {
        lv_label_set_text(s_d_alt, "--");
    }
    lv_obj_set_style_text_color(s_d_alt, lv_color_hex(color), 0);
    if (hit->has_gs) {
        lv_label_set_text_fmt(s_d_gs, "GS %d kt", (int)lroundf(hit->gs_kt));
    } else {
        lv_label_set_text(s_d_gs, "GS --");
    }
    if (hit->has_track) {
        lv_label_set_text_fmt(s_d_trk, "TRK %03.0f°", hit->track_deg);
    } else {
        lv_label_set_text(s_d_trk, "TRK --");
    }
    double east = 0, north = 0, dist = 0, bearing = 0;
    radar_offset_km(hit->lat, hit->lon, cfg->lat, cfg->lon, &east, &north, &dist, &bearing);
    if (cfg->units_nm) {
        double nm = dist / 1.852;
        if (nm >= 10) {
            lv_label_set_text_fmt(s_d_dist, "DIST %d nm @ %03.0f°", (int)lround(nm), bearing);
        } else {
            lv_label_set_text_fmt(s_d_dist, "DIST %.1f nm @ %03.0f°", nm, bearing);
        }
    } else if (dist >= 10) {
        lv_label_set_text_fmt(s_d_dist, "DIST %d km @ %03.0f°", (int)lround(dist), bearing);
    } else {
        lv_label_set_text_fmt(s_d_dist, "DIST %.1f km @ %03.0f°", dist, bearing);
    }
    if (hit->squawk[0]) {
        lv_label_set_text_fmt(s_d_sqk, "SQK %s", hit->squawk);
    } else {
        lv_label_set_text(s_d_sqk, "SQK --");
    }
    lv_obj_set_style_text_color(s_d_sqk, lv_color_hex(hit->emergency ? 0xFF1744 : 0xE6E6E6), 0);
    int64_t age = link->have_fix ? (esp_timer_get_time() - link->ok_us) / 1000000LL : 0;
    lv_label_set_text_fmt(s_d_age, "Age %lld s", (long long)age);
    float rad = (float)bearing * (float)M_PI / 180.0f;
    s_arrow_pts[0].x = 233 + (int)lroundf(sinf(rad) * 196.0f);
    s_arrow_pts[0].y = 233 - (int)lroundf(cosf(rad) * 196.0f);
    s_arrow_pts[1].x = 233 + (int)lroundf(sinf(rad) * 214.0f);
    s_arrow_pts[1].y = 233 - (int)lroundf(cosf(rad) * 214.0f);
    lv_line_set_points(s_d_arrow, s_arrow_pts, 2);
    (void)east;
    (void)north;
}

static plot_mode_t screen_state(const radar_link_t *link, const radar_wifi_status_t *wifi, int64_t *age_s)
{
    int64_t now = esp_timer_get_time();
    int64_t age = 0;
    if (link->have_fix) {
        age = (now - link->ok_us) / 1000000LL;
    } else if (link->attempt_us) {
        age = (now - link->attempt_us) / 1000000LL;
    }
    if (age_s) {
        *age_s = age;
    }
    int p = link->period_s > 0 ? link->period_s : 10;
    if (wifi->state != RADAR_WIFI_UP) {
        return PLOT_HIDDEN;
    }
    if (link->have_fix && age > 300) {
        return PLOT_HIDDEN;
    }
    if (link->have_fix && age > (int64_t)6 * p) {
        return PLOT_HOLLOW;
    }
    if (link->rate_limited || (link->have_fix && age > (int64_t)3 * p) ||
        (!link->have_fix && link->attempt_us && age > (int64_t)3 * p)) {
        return PLOT_FADED;
    }
    return PLOT_NORMAL;
}

static void refresh_clock(void)
{
    time_t now = time(NULL);
    struct tm local;
    radar_config_local_tm(now, &local);
    char text[8];
    if (local.tm_year + 1900 >= 2024) {
        snprintf(text, sizeof(text), "%02d:%02d", local.tm_hour, local.tm_min);
    } else {
        snprintf(text, sizeof(text), "--:--");
    }
    radar_plot_set_clock(text);
}

static void refresh_radar(void)
{
    refresh_clock();
    radar_config_t cfg;
    radar_config_get(&cfg);
    radar_wifi_status_t wifi;
    radar_wifi_status(&wifi);
    radar_link_t link;
    int count = radar_model_snapshot(s_tracks, ADSB_MAX_KEEP, &link);
    int64_t age = 0;
    plot_mode_t mode = screen_state(&link, &wifi, &age);
    bool drop_sel = (mode == PLOT_FADED || mode == PLOT_HOLLOW || mode == PLOT_HIDDEN);
    if (wifi.state != RADAR_WIFI_UP) {
        drop_sel = true;
    }
    if (drop_sel && (mode != PLOT_NORMAL)) {
        /* Selection drops when the picture goes stale, lost, or the link is down. */
        if (mode != PLOT_NORMAL) {
            s_selected[0] = '\0';
            if (s_mode == UI_DETAIL) {
                show_mode(UI_RADAR);
            }
        }
    }
    double range_km = radar_range_km(s_range, true);
    int shown = radar_range_nm_step(s_range);
    int in_range = 0;
    int nearest = -1;
    for (int i = 0; i < count; i++) {
        if (s_tracks[i].dist_km <= range_km + 0.05) {
            in_range++;
            continue;
        }
        if (nearest < 0 || s_tracks[i].dist_km < s_tracks[nearest].dist_km) {
            nearest = i;
        }
    }
    radar_plot_update(s_tracks, count, cfg.lat, cfg.lon, range_km, cfg.units_m, cfg.labels, cfg.trails,
                      mode, s_selected);
    char status[48];
    uint32_t dot = 0x00E676;
    uint32_t message_rgb = 0x8A8A8A;
    if (wifi.state != RADAR_WIFI_UP) {
        dot = 0xFF1744;
        if (wifi.reason[0]) {
            message_rgb = 0xFF1744;
        }
    } else if (link.have_fix && age > 300) {
        dot = 0xFF1744;
        message_rgb = 0xFF1744;
    } else if (mode == PLOT_HOLLOW) {
        dot = 0xFF1744;
        message_rgb = 0xFF1744;
    } else if (mode == PLOT_FADED || (link.have_fix && !link.last_ok && link.fail_streak >= 2)) {
        dot = 0xFFC400;
    } else if (!link.have_fix) {
        dot = 0xFF1744;
    } else {
        dot = 0x00E676;
    }
    if (link.have_fix) {
        snprintf(status, sizeof(status), "%d nm • %d/%d", shown, in_range, count);
    } else {
        snprintf(status, sizeof(status), "%d nm • 0/0", shown);
    }
    radar_plot_set_theme(cfg.theme);
    radar_plot_set_status(dot, status);
    radar_plot_set_credit(cfg.source == RADAR_SRC_ADSBLOL   ? "Data: adsb.lol"
                          : cfg.source == RADAR_SRC_READSB ? "Data: readsb"
                                                           : "Data: adsb.fi");
    char se[40];
    bool lost = link.have_fix && (age > 300 || mode == PLOT_HIDDEN || mode == PLOT_HOLLOW);
    if (in_range == 0 && count > 0 && nearest >= 0 && wifi.state == RADAR_WIFI_UP && link.have_fix && !lost) {
        double bearing = 0;
        radar_offset_km(s_tracks[nearest].lat, s_tracks[nearest].lon, cfg.lat, cfg.lon, NULL, NULL, NULL, &bearing);
        int nm = (int)lround(s_tracks[nearest].dist_km / 1.852);
        snprintf(se, sizeof(se), "Nearest %d nm %03d°", nm, (int)lround(bearing) % 360);
    } else if (wifi.state != RADAR_WIFI_UP) {
        if (!s_radio_ok) {
            snprintf(se, sizeof(se), "Radio");
        } else {
            snprintf(se, sizeof(se), "%.20s", wifi.reason[0] ? wifi.reason : "Wi-Fi");
        }
    } else if (link.have_fix) {
        snprintf(se, sizeof(se), "%ds", age > 99999 ? 99999 : (int)age);
    } else {
        snprintf(se, sizeof(se), "Wi-Fi");
    }
    radar_plot_set_message(se, message_rgb, NULL);
    if (s_mode == UI_DETAIL) {
        fill_detail(s_tracks, count, &link, &cfg);
    }
}

static void open_settings(void)
{
    s_highlight = 0;
    s_editing = false;
    s_about = false;
    show_mode(UI_SETTINGS);
    refresh_settings();
}

static void edit_value(int delta)
{
    radar_config_t cfg;
    radar_config_get(&cfg);
    switch (s_highlight) {
    case ROW_UNITS:
        cycle_units(delta);
        break;
    case ROW_RANGE:
        cfg.range_idx = (uint8_t)step_index(cfg.range_idx, delta, RADAR_RANGE_STEPS);
        radar_config_set(&cfg);
        break;
    case ROW_THEME:
        cfg.theme = (uint8_t)step_index(cfg.theme, delta, RADAR_THEME_COUNT);
        radar_config_set(&cfg);
        radar_plot_set_theme(cfg.theme);
        refresh_radar();
        break;
    case ROW_LABELS:
        cfg.labels = (uint8_t)step_index(cfg.labels, delta, 3);
        radar_config_set(&cfg);
        break;
    case ROW_TRAILS:
        cfg.trails = delta > 0 ? 1 : 0;
        radar_config_set(&cfg);
        break;
    case ROW_BRIGHT: {
        int b = cfg.brightness + delta * 5;
        if (b < 10) {
            b = 10;
        }
        if (b > 100) {
            b = 100;
        }
        cfg.brightness = (uint8_t)b;
        radar_config_set(&cfg);
        s_applied_bright = -1;
        apply_brightness(&cfg);
        break;
    }
    case ROW_NIGHT:
        cfg.night_dim = delta > 0 ? 1 : 0;
        radar_config_set(&cfg);
        s_applied_bright = -1;
        break;
    case ROW_BURN:
        cfg.burn_in = delta > 0 ? 1 : 0;
        radar_config_set(&cfg);
        break;
    case ROW_AUTO:
        knob_hub_set_auto_check(delta > 0);
        break;
    default:
        break;
    }
    refresh_settings();
}

static bool row_editable(int row)
{
    return row == ROW_UNITS || row == ROW_RANGE || row == ROW_THEME || row == ROW_LABELS || row == ROW_TRAILS ||
           row == ROW_BRIGHT || row == ROW_NIGHT || row == ROW_BURN || row == ROW_AUTO;
}

static void activate_row(void)
{
    if (s_about) {
        s_about = false;
        refresh_settings();
        return;
    }
    if (row_editable(s_highlight)) {
        s_editing = !s_editing;
        refresh_settings();
        return;
    }
    if (s_highlight == ROW_UPDATE) {
        knob_hub_check_now();
        refresh_settings();
        return;
    }
    if (s_highlight == ROW_SETUP) {
        s_setup_error = false;
        show_mode(UI_SETUP);
        refresh_setup();
        radar_wifi_open_portal();
        return;
    }
    if (s_highlight == ROW_ABOUT) {
        s_about = true;
        refresh_settings();
        return;
    }
    if (s_highlight == ROW_BACK) {
        show_mode(UI_RADAR);
    }
}

static void select_next(int delta)
{
    int n = radar_plot_count();
    if (n <= 0) {
        return;
    }
    int cur = -1;
    for (int i = 0; i < n; i++) {
        if (strcmp(radar_plot_hex(i), s_selected) == 0) {
            cur = i;
            break;
        }
    }
    int next = 0;
    if (cur < 0) {
        next = delta < 0 ? n - 1 : 0;
    } else {
        next = cur + (delta >= 0 ? 1 : -1);
        if (next < 0) {
            next = n - 1;
        }
        if (next >= n) {
            next = 0;
        }
    }
    /* Slots are not distance-sorted. Walk the snapshot order by distance instead. */
    radar_config_t cfg;
    radar_config_get(&cfg);
    int count = radar_model_snapshot(s_tracks, ADSB_MAX_KEEP, NULL);
    int idx[ADSB_MAX_KEEP];
    int inside = 0;
    double range_km = radar_range_km(s_range, true);
    for (int i = 0; i < count; i++) {
        bool in = false;
        radar_project(s_tracks[i].lat, s_tracks[i].lon, cfg.lat, cfg.lon, range_km, NULL, NULL, &in);
        if (in) {
            idx[inside++] = i;
        }
    }
    if (inside <= 0) {
        return;
    }
    for (int a = 0; a < inside; a++) {
        for (int b = a + 1; b < inside; b++) {
            if (s_tracks[idx[b]].dist_km < s_tracks[idx[a]].dist_km) {
                int tmp = idx[a];
                idx[a] = idx[b];
                idx[b] = tmp;
            }
        }
    }
    int at = 0;
    for (int i = 0; i < inside; i++) {
        if (strcmp(s_tracks[idx[i]].hex, s_selected) == 0) {
            at = i;
            break;
        }
    }
    int dest = at;
    if (s_selected[0] == '\0') {
        dest = delta < 0 ? inside - 1 : 0;
    } else {
        dest = at + (delta >= 0 ? 1 : -1);
        if (dest < 0) {
            dest = inside - 1;
        }
        if (dest >= inside) {
            dest = 0;
        }
    }
    memcpy(s_selected, s_tracks[idx[dest]].hex, sizeof(s_selected));
    (void)next;
    (void)n;
}

static void on_single_tap(lv_point_t pt, int hit)
{
    (void)pt;
    if (s_mode == UI_SETUP) {
        radar_config_t cfg;
        radar_config_get(&cfg);
        if (cfg.provisioned && cfg.ssid[0]) {
            s_setup_error = false;
            radar_wifi_connect_saved();
            show_mode(UI_RADAR);
        }
        return;
    }
    if (s_mode == UI_DETAIL) {
        show_mode(UI_RADAR);
        s_ignore_tap = true;
        s_ignore_until = esp_timer_get_time() + 350000;
        return;
    }
    if (s_mode == UI_SETTINGS) {
        activate_row();
        return;
    }
    if (hit >= 0) {
        const char *hex = radar_plot_hex(hit);
        if (s_selected[0] && strcmp(s_selected, hex) == 0) {
            show_mode(UI_DETAIL);
        } else {
            snprintf(s_selected, sizeof(s_selected), "%s", hex);
        }
    } else {
        s_selected[0] = '\0';
    }
}

static void handle_touch(int64_t now)
{
    lv_indev_t *indev = knob_board_display_get_input();
    if (!indev) {
        return;
    }
    lv_point_t pt;
    lv_indev_get_point(indev, &pt);
    bool pressed = lv_indev_get_state(indev) == LV_INDEV_STATE_PRESSED;
    if (pressed && !s_down) {
        s_down = true;
        s_long = false;
        s_moved = false;
        s_down_us = now;
        s_origin = pt;
    }
    if (pressed && s_down) {
        if (abs(pt.x - s_origin.x) + abs(pt.y - s_origin.y) > 24) {
            s_moved = true;
        }
        if (!s_long && !s_moved && now - s_down_us >= 1000000) {
            s_long = true;
            s_tap_wait = false;
            radar_wifi_status_t wifi;
            radar_wifi_status(&wifi);
            /* Settings always has a Wi-Fi setup row. After repeated join
             * failures, skip the menu and open the portal directly. */
            if (wifi.fail_count >= 6 && wifi.state != RADAR_WIFI_UP && s_mode != UI_SETUP) {
                s_setup_error = true;
                show_mode(UI_SETUP);
                refresh_setup();
                radar_wifi_open_portal();
            } else {
                open_settings();
            }
        }
    }
    if (!pressed && s_down) {
        s_down = false;
        bool tap = !s_long && !s_moved && now - s_down_us < 1000000;
        if (tap && !(s_ignore_tap && now < s_ignore_until)) {
            touch_idle();
            if (s_mode != UI_RADAR) {
                on_single_tap(pt, -1);
            } else if (s_tap_wait && now - s_tap_us < 300000) {
                s_tap_wait = false;
                select_next(1);
            } else {
                s_tap_wait = true;
                s_tap_us = now;
                s_tap_pt = pt;
                s_tap_hit = radar_plot_hit(pt.x, pt.y);
            }
        }
    }
    if (s_tap_wait && now - s_tap_us >= 300000) {
        s_tap_wait = false;
        on_single_tap(s_tap_pt, s_tap_hit);
    }
}

static void handle_knob(int cw, int ccw)
{
    if (cw == 0 && ccw == 0) {
        return;
    }
    touch_idle();
    int delta = cw - ccw;
    if (s_mode == UI_SETTINGS && !s_about) {
        if (s_editing) {
            edit_value(delta > 0 ? 1 : -1);
        } else {
            s_highlight = step_index(s_highlight, delta > 0 ? 1 : -1, ROW_COUNT);
            refresh_settings();
        }
        return;
    }
    if (s_mode == UI_DETAIL) {
        select_next(delta > 0 ? 1 : -1);
        return;
    }
    if (s_mode != UI_RADAR) {
        return;
    }
    int next = step_index(s_range, delta > 0 ? 1 : -1, RADAR_RANGE_STEPS);
    if (next != s_range) {
        s_range = next;
        toast_range();
    }
}

static void ui_timer(lv_timer_t *timer)
{
    (void)timer;
    int64_t now = esp_timer_get_time();
    int cw = 0;
    int ccw = 0;
    knob_input_take(&cw, &ccw);
    handle_knob(cw, ccw);
    handle_touch(now);

    radar_wifi_status_t wifi;
    radar_wifi_status(&wifi);
    knob_hub_tick(wifi.state == RADAR_WIFI_UP);
    if (s_mode == UI_SETTINGS && !s_editing && now - s_set_us >= 500000) {
        refresh_settings();
        s_set_us = now;
    }
    if (wifi.state == RADAR_WIFI_FAILED) {
        s_setup_error = true;
    }
    if (wifi.state == RADAR_WIFI_PORTAL && s_mode == UI_RADAR && s_setup_error) {
        show_mode(UI_SETUP);
    }
    if (wifi.state == RADAR_WIFI_PORTAL && s_mode != UI_SETTINGS && s_mode != UI_DETAIL) {
        radar_config_t cfg;
        radar_config_get(&cfg);
        if (!cfg.provisioned || s_mode == UI_SETUP) {
            if (s_mode != UI_SETUP) {
                show_mode(UI_SETUP);
            }
        }
    }
    if (wifi.state == RADAR_WIFI_UP && s_mode == UI_SETUP) {
        s_setup_error = false;
        show_mode(UI_RADAR);
    }
    if (s_mode == UI_SETUP) {
        refresh_setup();
    }

    if (s_toast_us) {
        int64_t dt = now - s_toast_us;
        if (dt < 1000000) {
            radar_plot_set_toast(s_toast_text, LV_OPA_COVER);
        } else if (dt < 1300000) {
            lv_opa_t opa = (lv_opa_t)((1300000 - dt) * 255 / 300000);
            radar_plot_set_toast(s_toast_text, opa);
        } else {
            radar_plot_set_toast(NULL, LV_OPA_TRANSP);
            s_toast_us = 0;
        }
    }

    if (now - s_draw_us >= 1000000) {
        refresh_radar();
        s_draw_us = now;
    }
    if (now - s_blink_us >= 500000) {
        s_blink = !s_blink;
        radar_plot_blink(s_blink);
        s_blink_us = now;
    }
    radar_config_t cfg;
    radar_config_get(&cfg);
    if (cfg.burn_in && now - s_shift_us >= 60000000) {
        s_shift_step = (s_shift_step + 1) & 3;
        radar_plot_set_shift(s_shift_x[s_shift_step], s_shift_y[s_shift_step]);
        s_shift_us = now;
    }
    if (!cfg.burn_in && (s_shift_x[s_shift_step] || s_shift_y[s_shift_step])) {
        s_shift_step = 0;
        radar_plot_set_shift(0, 0);
    }
    if (now - s_dim_us >= 10000000) {
        apply_brightness(&cfg);
        s_dim_us = now;
    }
    if (s_mode == UI_DETAIL && now - s_idle_us >= 30000000) {
        show_mode(UI_RADAR);
    }
    if (s_mode == UI_SETTINGS && now - s_idle_us >= 20000000) {
        show_mode(UI_RADAR);
    }
}

static void build_detail(lv_obj_t *screen)
{
    s_detail = lv_obj_create(screen);
    lv_obj_remove_style_all(s_detail);
    lv_obj_set_size(s_detail, 466, 466);
    lv_obj_set_style_bg_color(s_detail, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_detail, LV_OPA_COVER, 0);
    lv_obj_remove_flag(s_detail, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *col = lv_obj_create(s_detail);
    lv_obj_remove_style_all(col);
    lv_obj_set_size(col, 400, LV_SIZE_CONTENT);
    lv_obj_align(col, LV_ALIGN_CENTER, 0, -20);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(col, 4, 0);
    s_d_call = ui_label(col, &lv_font_montserrat_48, 0xE6E6E6);
    s_d_type = ui_label(col, &lv_font_montserrat_28, 0x8A8A8A);
    s_d_alt = ui_label(col, &lv_font_montserrat_40, 0xE6E6E6);
    lv_obj_set_width(s_d_alt, 400);
    lv_label_set_long_mode(s_d_alt, LV_LABEL_LONG_WRAP);
    s_d_gs = ui_label(col, &lv_font_montserrat_28, 0xE6E6E6);
    s_d_trk = ui_label(col, &lv_font_montserrat_28, 0xE6E6E6);
    s_d_dist = ui_label(col, &lv_font_montserrat_28, 0xE6E6E6);
    s_d_sqk = ui_label(col, &lv_font_montserrat_28, 0xE6E6E6);
    s_d_age = ui_label(s_detail, &lv_font_montserrat_20, 0x8A8A8A);
    lv_obj_align(s_d_age, LV_ALIGN_BOTTOM_MID, 0, -36);
    s_d_arrow = lv_line_create(s_detail);
    lv_obj_remove_style_all(s_d_arrow);
    s_arrow_pts[0].x = 233;
    s_arrow_pts[0].y = 233 - 196;
    s_arrow_pts[1].x = 233;
    s_arrow_pts[1].y = 233 - 214;
    lv_line_set_points(s_d_arrow, s_arrow_pts, 2);
    lv_obj_set_style_line_width(s_d_arrow, 3, 0);
    lv_obj_set_style_line_color(s_d_arrow, lv_color_hex(0xFFFFFF), 0);
    lv_obj_add_flag(s_detail, LV_OBJ_FLAG_HIDDEN);
}

static void build_settings(lv_obj_t *screen)
{
    s_settings = lv_obj_create(screen);
    lv_obj_remove_style_all(s_settings);
    lv_obj_set_size(s_settings, 466, 466);
    lv_obj_set_style_bg_color(s_settings, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_settings, LV_OPA_COVER, 0);
    lv_obj_remove_flag(s_settings, LV_OBJ_FLAG_SCROLLABLE);
    s_set_title = ui_label(s_settings, &lv_font_montserrat_28, 0xE6E6E6);
    lv_label_set_text(s_set_title, "Settings");
    lv_obj_align(s_set_title, LV_ALIGN_TOP_MID, 0, 72);
    s_hi = lv_obj_create(s_settings);
    lv_obj_remove_style_all(s_hi);
    lv_obj_set_size(s_hi, 340, 42);
    lv_obj_set_style_bg_color(s_hi, lv_color_hex(0x1E2A33), 0);
    lv_obj_set_style_bg_opa(s_hi, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_hi, 8, 0);
    for (int i = 0; i < 5; i++) {
        s_row[i] = ui_label(s_settings, &lv_font_montserrat_28, 0x8A8A8A);
        lv_obj_set_width(s_row[i], 380);
        lv_label_set_long_mode(s_row[i], LV_LABEL_LONG_DOT);
    }
    s_about_box = lv_obj_create(s_settings);
    lv_obj_remove_style_all(s_about_box);
    lv_obj_set_size(s_about_box, 400, 220);
    lv_obj_align(s_about_box, LV_ALIGN_CENTER, 0, 10);
    lv_obj_set_flex_flow(s_about_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_about_box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(s_about_box, 8, 0);
    for (int i = 0; i < 4; i++) {
        s_about_lbl[i] = ui_label(s_about_box, &lv_font_montserrat_28, i == 3 ? 0x8A8A8A : 0xE6E6E6);
        lv_obj_set_width(s_about_lbl[i], 380);
        lv_label_set_long_mode(s_about_lbl[i], LV_LABEL_LONG_WRAP);
    }
    lv_obj_add_flag(s_about_box, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_settings, LV_OBJ_FLAG_HIDDEN);
}

static void build_setup(lv_obj_t *screen)
{
    s_setup = lv_obj_create(screen);
    lv_obj_remove_style_all(s_setup);
    lv_obj_set_size(s_setup, 466, 466);
    lv_obj_set_style_bg_color(s_setup, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_setup, LV_OPA_COVER, 0);
    lv_obj_remove_flag(s_setup, LV_OBJ_FLAG_SCROLLABLE);
    const lv_font_t *fonts[] = {
        &lv_font_montserrat_28, &lv_font_montserrat_20, &lv_font_montserrat_28, &lv_font_montserrat_28,
        &lv_font_montserrat_20, &lv_font_montserrat_28, &lv_font_montserrat_20, &lv_font_montserrat_20,
    };
    const uint32_t colors[] = {0xE6E6E6, 0x8A8A8A, 0xE6E6E6, 0xE6E6E6, 0x8A8A8A, 0xE6E6E6, 0x8A8A8A, 0x8A8A8A};
    for (int i = 0; i < 8; i++) {
        s_setup_lbl[i] = ui_label(s_setup, fonts[i], colors[i]);
        lv_obj_set_width(s_setup_lbl[i], 360);
        lv_label_set_long_mode(s_setup_lbl[i], LV_LABEL_LONG_WRAP);
        lv_obj_align(s_setup_lbl[i], LV_ALIGN_CENTER, 0, -150 + i * 40);
    }
    lv_obj_add_flag(s_setup, LV_OBJ_FLAG_HIDDEN);
}

void radar_ui_start(bool radio_ok)
{
    s_radio_ok = radio_ok;
    radar_config_t cfg;
    radar_config_get(&cfg);
    s_range = cfg.range_idx;
    if (s_range < 0 || s_range > 5) {
        s_range = 2;
    }
    radar_model_set_range_index(s_range);
    lv_obj_t *screen = lv_screen_active();
    radar_plot_init(screen);
    build_detail(screen);
    build_settings(screen);
    build_setup(screen);
    toast_range();
    s_toast_us = 0;
    radar_plot_set_toast(NULL, LV_OPA_TRANSP);
    int64_t now = esp_timer_get_time();
    s_idle_us = now;
    s_draw_us = 0;
    s_blink_us = now;
    s_shift_us = now;
    s_dim_us = 0;
    apply_brightness(&cfg);
    if (!cfg.provisioned || cfg.ssid[0] == '\0') {
        show_mode(UI_SETUP);
        refresh_setup();
    } else {
        show_mode(UI_RADAR);
    }
    refresh_radar();
    lv_timer_create(ui_timer, 50, NULL);
}
