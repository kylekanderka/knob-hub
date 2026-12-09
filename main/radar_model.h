/*
 * Copyright 2026 Kyle Kanderka
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "adsb_parse.h"

#include <stdbool.h>
#include <stdint.h>

#define RADAR_TRAIL_N 5

typedef struct {
    char hex[12];
    char callsign[12];
    char type[8];
    char reg[12];
    char squawk[8];
    double lat;
    double lon;
    double trail_lat[RADAR_TRAIL_N];
    double trail_lon[RADAR_TRAIL_N];
    uint8_t trail_n;
    double dist_km;
    float gs_kt;
    float track_deg;
    float baro_rate;
    int alt_ft;
    bool on_ground;
    bool has_alt;
    bool has_gs;
    bool has_track;
    bool has_rate;
    bool emergency;
} radar_track_view_t;

typedef struct {
    int64_t ok_us;
    int64_t attempt_us;
    int64_t backoff_until_us;
    int http_status;
    int fail_streak;
    int period_s;
    int radius_nm;
    bool last_ok;
    bool have_fix;
    bool rate_limited;
    char error[48];
} radar_link_t;

void radar_model_init(void);
void radar_model_set_range_index(int index);
int radar_model_range_index(void);
void radar_model_publish(const adsb_ac_t *list, int count, int64_t now_us, int period_s, int radius_nm);
void radar_model_fail(int64_t now_us, int http_status, bool rate_limited, int64_t backoff_until_us,
                      int period_s, const char *error);
int radar_model_snapshot(radar_track_view_t *out, int max_out, radar_link_t *link);
