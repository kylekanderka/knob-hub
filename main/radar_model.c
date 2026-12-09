/*
 * Copyright 2026 Kyle Kanderka
 *
 * SPDX-License-Identifier: MIT
 */

#include "radar_model.h"

#include "radar_geo.h"

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include <stdio.h>
#include <string.h>

typedef struct {
    adsb_ac_t fix;
    double trail_lat[RADAR_TRAIL_N];
    double trail_lon[RADAR_TRAIL_N];
    uint8_t trail_n;
    int64_t fix_us;
} track_t;

static track_t s_tracks[ADSB_MAX_KEEP];
static int s_count;
static radar_link_t s_link = {.period_s = 10};
static SemaphoreHandle_t s_lock;
static int s_range_idx = -1;

static void lock(void)
{
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
}

static void unlock(void)
{
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
}

void radar_model_set_range_index(int index)
{
    lock();
    s_range_idx = index;
    unlock();
}

int radar_model_range_index(void)
{
    lock();
    int idx = s_range_idx;
    unlock();
    return idx;
}

void radar_model_init(void)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
    }
}

static void push_trail(track_t *tr, double lat, double lon)
{
    if (tr->trail_n < RADAR_TRAIL_N) {
        tr->trail_lat[tr->trail_n] = lat;
        tr->trail_lon[tr->trail_n] = lon;
        tr->trail_n++;
        return;
    }
    memmove(tr->trail_lat, tr->trail_lat + 1, (RADAR_TRAIL_N - 1) * sizeof(tr->trail_lat[0]));
    memmove(tr->trail_lon, tr->trail_lon + 1, (RADAR_TRAIL_N - 1) * sizeof(tr->trail_lon[0]));
    tr->trail_lat[RADAR_TRAIL_N - 1] = lat;
    tr->trail_lon[RADAR_TRAIL_N - 1] = lon;
}

void radar_model_publish(const adsb_ac_t *list, int count, int64_t now_us, int period_s, int radius_nm)
{
    if (count < 0) {
        count = 0;
    }
    if (count > ADSB_MAX_KEEP) {
        count = ADSB_MAX_KEEP;
    }
    lock();
    track_t next[ADSB_MAX_KEEP];
    memset(next, 0, sizeof(next));
    for (int i = 0; i < count; i++) {
        next[i].fix = list[i];
        next[i].fix_us = now_us;
        if (list[i].has_seen && list[i].seen_pos > 0 && list[i].seen_pos < 120) {
            next[i].fix_us = now_us - (int64_t)(list[i].seen_pos * 1000000.0f);
        }
        for (int j = 0; j < s_count; j++) {
            if (strcmp(s_tracks[j].fix.hex, list[i].hex) == 0) {
                next[i].trail_n = s_tracks[j].trail_n;
                memcpy(next[i].trail_lat, s_tracks[j].trail_lat, sizeof(next[i].trail_lat));
                memcpy(next[i].trail_lon, s_tracks[j].trail_lon, sizeof(next[i].trail_lon));
                push_trail(&next[i], s_tracks[j].fix.lat, s_tracks[j].fix.lon);
                break;
            }
        }
    }
    memcpy(s_tracks, next, sizeof(s_tracks));
    s_count = count;
    s_link.ok_us = now_us;
    s_link.attempt_us = now_us;
    s_link.http_status = 200;
    s_link.fail_streak = 0;
    s_link.period_s = period_s > 0 ? period_s : 10;
    s_link.radius_nm = radius_nm;
    s_link.last_ok = true;
    s_link.have_fix = true;
    s_link.rate_limited = false;
    s_link.backoff_until_us = 0;
    s_link.error[0] = '\0';
    unlock();
}

void radar_model_fail(int64_t now_us, int http_status, bool rate_limited, int64_t backoff_until_us,
                      int period_s, const char *error)
{
    lock();
    s_link.attempt_us = now_us;
    s_link.http_status = http_status;
    s_link.last_ok = false;
    s_link.rate_limited = rate_limited;
    s_link.backoff_until_us = backoff_until_us;
    if (period_s > 0) {
        s_link.period_s = period_s;
    }
    if (s_link.fail_streak < 1000) {
        s_link.fail_streak++;
    }
    if (error) {
        snprintf(s_link.error, sizeof(s_link.error), "%.46s", error);
    } else {
        s_link.error[0] = '\0';
    }
    unlock();
}

int radar_model_snapshot(radar_track_view_t *out, int max_out, radar_link_t *link)
{
    lock();
    if (link) {
        *link = s_link;
    }
    int n = s_count;
    if (!out || max_out <= 0) {
        n = 0;
    } else if (n > max_out) {
        n = max_out;
    }
    int64_t now = esp_timer_get_time();
    double cap = (double)s_link.period_s + 5.0;
    if (cap < 6) {
        cap = 6;
    }
    for (int i = 0; i < n; i++) {
        const track_t *tr = &s_tracks[i];
        radar_track_view_t *v = &out[i];
        memset(v, 0, sizeof(*v));
        memcpy(v->hex, tr->fix.hex, sizeof(v->hex));
        memcpy(v->callsign, tr->fix.callsign, sizeof(v->callsign));
        memcpy(v->type, tr->fix.type, sizeof(v->type));
        memcpy(v->reg, tr->fix.reg, sizeof(v->reg));
        memcpy(v->squawk, tr->fix.squawk, sizeof(v->squawk));
        v->gs_kt = tr->fix.gs_kt;
        v->track_deg = tr->fix.track_deg;
        v->baro_rate = tr->fix.baro_rate;
        v->alt_ft = tr->fix.alt_ft;
        v->on_ground = tr->fix.on_ground;
        v->has_alt = tr->fix.has_alt;
        v->has_gs = tr->fix.has_gs;
        v->has_track = tr->fix.has_track;
        v->has_rate = tr->fix.has_rate;
        v->emergency = tr->fix.emergency;
        v->trail_n = tr->trail_n;
        memcpy(v->trail_lat, tr->trail_lat, sizeof(v->trail_lat));
        memcpy(v->trail_lon, tr->trail_lon, sizeof(v->trail_lon));
        double dt = (double)(now - tr->fix_us) / 1000000.0;
        if (dt < 0) {
            dt = 0;
        }
        if (dt > cap) {
            dt = cap;
        }
        if (tr->fix.has_gs && tr->fix.has_track && tr->fix.gs_kt > 0.5f && !tr->fix.on_ground) {
            radar_dead_reckon(tr->fix.lat, tr->fix.lon, tr->fix.gs_kt, tr->fix.track_deg, dt,
                              &v->lat, &v->lon);
        } else {
            v->lat = tr->fix.lat;
            v->lon = tr->fix.lon;
        }
        v->dist_km = tr->fix.dist_km;
    }
    unlock();
    return n;
}
