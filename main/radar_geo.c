/*
 * Copyright 2026 Kyle Kanderka
 *
 * SPDX-License-Identifier: MIT
 */

#include "radar_geo.h"

#include <math.h>
#include <stdio.h>

/* Same distances: 10 / 25 / 50 / 100 nm, and the kilometre equivalents. */
static const int s_km[RADAR_RANGE_STEPS] = {19, 46, 93, 185};
static const int s_nm[RADAR_RANGE_STEPS] = {10, 25, 50, 100};

static int clamp_index(int index)
{
    if (index < 0) {
        return 0;
    }
    if (index >= RADAR_RANGE_STEPS) {
        return RADAR_RANGE_STEPS - 1;
    }
    return index;
}

int radar_range_km_step(int index)
{
    return s_km[clamp_index(index)];
}

int radar_range_nm_step(int index)
{
    return s_nm[clamp_index(index)];
}

double radar_range_km(int index, bool nautical)
{
    index = clamp_index(index);
    if (nautical) {
        return (double)s_nm[index] * 1.852;
    }
    return (double)s_km[index];
}

int radar_query_radius_nm(double range_km)
{
    if (range_km < 0) {
        range_km = 0;
    }
    /* ceil(km / 1.852), with a hair shaved off so 200 km lands on 108 not 109. */
    int radius = (int)ceil((range_km / 1.852) - 1e-6);
    if (radius < 1) {
        radius = 1;
    }
    if (radius > 250) {
        radius = 250;
    }
    return radius;
}

void radar_ring_label(double range_display, int ring_1_to_3, char *out, size_t out_len)
{
    if (!out || out_len == 0) {
        return;
    }
    if (ring_1_to_3 < 1) {
        ring_1_to_3 = 1;
    }
    if (ring_1_to_3 > 3) {
        ring_1_to_3 = 3;
    }
    double value = range_display * (double)ring_1_to_3 / 3.0;
    /* 5 and 10 (km or nm) use one decimal on the inner rings; the outer label is the range. */
    bool decimal = (range_display == 5.0 || range_display == 10.0);
    if (decimal && ring_1_to_3 < 3) {
        snprintf(out, out_len, "%.1f", value);
    } else if (ring_1_to_3 == 3) {
        snprintf(out, out_len, "%.0f", range_display);
    } else {
        snprintf(out, out_len, "%d", (int)lround(value));
    }
}

void radar_offset_km(double lat, double lon, double lat0, double lon0,
                     double *east_km, double *north_km, double *dist_km, double *bearing_deg)
{
    double north = (lat - lat0) * 110.57;
    double east = (lon - lon0) * cos(lat0 * M_PI / 180.0) * 111.32;
    if (north_km) {
        *north_km = north;
    }
    if (east_km) {
        *east_km = east;
    }
    double dist = hypot(east, north);
    if (dist_km) {
        *dist_km = dist;
    }
    if (bearing_deg) {
        double bearing = atan2(east, north) * 180.0 / M_PI;
        if (bearing < 0) {
            bearing += 360.0;
        }
        *bearing_deg = bearing;
    }
}

void radar_project(double lat, double lon, double lat0, double lon0, double range_km,
                   int *x, int *y, bool *inside)
{
    double east = 0;
    double north = 0;
    double dist = 0;
    radar_offset_km(lat, lon, lat0, lon0, &east, &north, &dist, NULL);
    if (range_km < 0.001) {
        range_km = 0.001;
    }
    double px = (double)RADAR_CX + east / range_km * (double)RADAR_PLOT_R;
    double py = (double)RADAR_CY - north / range_km * (double)RADAR_PLOT_R;
    if (x) {
        *x = (int)lround(px);
    }
    if (y) {
        *y = (int)lround(py);
    }
    if (inside) {
        double dx = px - (double)RADAR_CX;
        double dy = py - (double)RADAR_CY;
        *inside = (dx * dx + dy * dy) <= ((double)RADAR_PLOT_R * (double)RADAR_PLOT_R + 0.25);
    }
}

void radar_dead_reckon(double lat, double lon, float gs_kt, float track_deg, double dt_s,
                       double *out_lat, double *out_lon)
{
    if (dt_s < 0) {
        dt_s = 0;
    }
    double dist_km = (double)gs_kt * 1.852 * (dt_s / 3600.0);
    double track = (double)track_deg * M_PI / 180.0;
    double north = dist_km * cos(track);
    double east = dist_km * sin(track);
    double lat_out = lat + north / 110.57;
    double cos_lat = cos(lat * M_PI / 180.0);
    if (fabs(cos_lat) < 0.01) {
        cos_lat = copysign(0.01, cos_lat == 0 ? 1.0 : cos_lat);
    }
    double lon_out = lon + east / (111.32 * cos_lat);
    if (out_lat) {
        *out_lat = lat_out;
    }
    if (out_lon) {
        *out_lon = lon_out;
    }
}
