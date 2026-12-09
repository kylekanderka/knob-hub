/*
 * Copyright 2026 Kyle Kanderka
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>

#define RADAR_CX 233
#define RADAR_CY 233
#define RADAR_PLOT_R 190
#define RADAR_RING_IN 200
#define RADAR_RING_OUT 226
#define RADAR_CLIP_R 228
#define RADAR_RANGE_STEPS 4
#define RADAR_FETCH_NM 100

/* Display zoom only. Index 2 is 50 nm, the default. The feed is always RADAR_FETCH_NM. */
int radar_range_km_step(int index);
int radar_range_nm_step(int index);
double radar_range_km(int index, bool nautical);
int radar_query_radius_nm(double range_km);

void radar_ring_label(double range_display, int ring_1_to_3, char *out, size_t out_len);

/* Flat-earth projection from the spec. inside is false when the point is past R. */
void radar_project(double lat, double lon, double lat0, double lon0, double range_km,
                   int *x, int *y, bool *inside);

/* North/east kilometres and true bearing (0-360) from home to the point. */
void radar_offset_km(double lat, double lon, double lat0, double lon0,
                     double *east_km, double *north_km, double *dist_km, double *bearing_deg);

/* Advance a fix by ground speed (knots) and true track. dt_s is already capped. */
void radar_dead_reckon(double lat, double lon, float gs_kt, float track_deg, double dt_s,
                       double *out_lat, double *out_lon);
