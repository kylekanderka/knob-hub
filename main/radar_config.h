/*
 * Copyright 2026 Kyle Kanderka
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

/* America/Edmonton after 2026-11-01 is permanent Alberta Time, UTC-6.
 * MST7MDT,M3.2.0,M11.1.0 falls back to UTC-7 on the first Sunday in November,
 * which is one hour behind the wall clock (23:30 UTC is 17:30, not 16:30).
 * The POSIX number is hours west of UTC. The clock does not add utc_offset_h. */
#define RADAR_TZ_LOCAL "ABT6"

#define RADAR_VERSION "1.3.0"

#define RADAR_SRC_ADSBFI 0
#define RADAR_SRC_ADSBLOL 1
#define RADAR_SRC_READSB 2

#define RADAR_TIER_NONE 0
#define RADAR_TIER_ADHOC 1
#define RADAR_TIER_FEEDER 2

#define RADAR_LABEL_ALL 0
#define RADAR_LABEL_SELECTED 1
#define RADAR_LABEL_OFF 2

#define RADAR_THEME_CLASSIC 0
#define RADAR_THEME_GREEN 1
#define RADAR_THEME_AMBER 2
#define RADAR_THEME_CYAN 3
#define RADAR_THEME_RED 4
#define RADAR_THEME_COUNT 5

typedef struct {
    char ssid[33];
    char pass[65];
    double lat;
    double lon;
    uint8_t source;
    uint8_t tier;
    char api_key[80];
    char readsb_url[128];
    uint8_t fi_period_s;
    uint8_t readsb_period_s;
    uint8_t units_nm;
    uint8_t units_m;
    uint8_t range_idx;
    uint8_t labels;
    uint8_t trails;
    uint8_t brightness;
    uint8_t night_dim;
    uint8_t burn_in;
    int8_t utc_offset_h;
    uint8_t provisioned;
    uint8_t theme;
} radar_config_t;

void radar_config_init(void);
void radar_config_get(radar_config_t *out);
void radar_config_set(const radar_config_t *in);
int radar_config_poll_s(const radar_config_t *cfg);
void radar_config_apply_tz(const radar_config_t *cfg);
void radar_config_local_tm(time_t now, struct tm *out);
void radar_config_defaults(radar_config_t *cfg);
