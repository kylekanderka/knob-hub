/*
 * Copyright 2026 Kyle Kanderka
 *
 * SPDX-License-Identifier: MIT
 *
 * Shared aircraft fields from adsb.fi and adsb.lol (`ac` array, readsb names).
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ADSB_MAX_KEEP 96

typedef struct {
    char hex[12];
    char callsign[12];
    char type[8];
    char reg[12];
    char squawk[8];
    double lat;
    double lon;
    double dist_km;
    float gs_kt;
    float track_deg;
    float baro_rate;
    float seen_pos;
    int alt_ft;
    bool on_ground;
    bool has_alt;
    bool has_gs;
    bool has_track;
    bool has_rate;
    bool has_seen;
    bool emergency;
} adsb_ac_t;

/* Parse a /v2 or /v3 point response. Keeps the nearest ADSB_MAX_KEEP aircraft.
 * found_array is set when an `ac` or `aircraft` array was present (even if empty).
 * Returns the number of aircraft written to out (capped by max_out). */
int adsb_parse(const char *json, size_t len, double home_lat, double home_lon,
               adsb_ac_t *out, int max_out, bool *found_array);
