/*
 * Copyright 2026 Kyle Kanderka
 *
 * SPDX-License-Identifier: MIT
 */

#include "radar_config.h"

#include "radar_geo.h"

#include "nvs.h"
#include "nvs_flash.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define RADAR_NVS_NS "radar"
#define RADAR_NVS_KEY "cfg"
#define RADAR_CFG_MAGIC 0x52414432u /* RAD2 */

typedef struct {
    uint32_t magic;
    radar_config_t cfg;
} radar_config_blob_t;

static radar_config_t s_cfg;
static nvs_handle_t s_nvs;
static bool s_ready;

void radar_config_defaults(radar_config_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->lat = 52.03;
    cfg->lon = -113.95;
    cfg->source = RADAR_SRC_ADSBFI;
    cfg->tier = RADAR_TIER_NONE;
    cfg->fi_period_s = 10;
    cfg->readsb_period_s = 2;
    cfg->units_nm = 1;
    cfg->range_idx = 2;
    cfg->theme = RADAR_THEME_CLASSIC;
    cfg->labels = RADAR_LABEL_ALL;
    cfg->brightness = 50;
    cfg->burn_in = 1;
    cfg->utc_offset_h = -7;
    snprintf(cfg->readsb_url, sizeof(cfg->readsb_url), "http://192.168.1.20/data/aircraft.json");
}

static void clamp_cfg(radar_config_t *cfg)
{
    if (cfg->source > RADAR_SRC_READSB) {
        cfg->source = RADAR_SRC_ADSBFI;
    }
    if (cfg->tier > RADAR_TIER_FEEDER) {
        cfg->tier = RADAR_TIER_NONE;
    }
    if (cfg->fi_period_s < 5) {
        cfg->fi_period_s = 5;
    }
    if (cfg->fi_period_s > 10) {
        cfg->fi_period_s = 10;
    }
    if (cfg->readsb_period_s < 1) {
        cfg->readsb_period_s = 1;
    }
    if (cfg->readsb_period_s > 5) {
        cfg->readsb_period_s = 5;
    }
    if (cfg->range_idx >= RADAR_RANGE_STEPS) {
        cfg->range_idx = 2;
    }
    if (cfg->theme >= RADAR_THEME_COUNT) {
        cfg->theme = RADAR_THEME_CLASSIC;
    }
    if (cfg->labels > RADAR_LABEL_OFF) {
        cfg->labels = RADAR_LABEL_ALL;
    }
    if (cfg->brightness < 10) {
        cfg->brightness = 10;
    }
    if (cfg->brightness > 100) {
        cfg->brightness = 100;
    }
    if (cfg->utc_offset_h < -12) {
        cfg->utc_offset_h = -12;
    }
    if (cfg->utc_offset_h > 14) {
        cfg->utc_offset_h = 14;
    }
    cfg->ssid[sizeof(cfg->ssid) - 1] = '\0';
    cfg->pass[sizeof(cfg->pass) - 1] = '\0';
    cfg->api_key[sizeof(cfg->api_key) - 1] = '\0';
    cfg->readsb_url[sizeof(cfg->readsb_url) - 1] = '\0';
}

void radar_config_apply_tz(const radar_config_t *cfg)
{
    /* Night-dim still follows the saved offset. The radar clock does not. */
    char tz[16];
    snprintf(tz, sizeof(tz), "UTC%d", -(int)cfg->utc_offset_h);
    setenv("TZ", tz, 1);
    tzset();
}

void radar_config_local_tm(time_t now, struct tm *out)
{
    if (!out) {
        return;
    }
    char saved[48];
    const char *old = getenv("TZ");
    saved[0] = '\0';
    if (old) {
        snprintf(saved, sizeof(saved), "%s", old);
    }
    setenv("TZ", RADAR_TZ_LOCAL, 1);
    tzset();
    localtime_r(&now, out);
    if (saved[0]) {
        setenv("TZ", saved, 1);
    } else {
        unsetenv("TZ");
    }
    tzset();
}

int radar_config_poll_s(const radar_config_t *cfg)
{
    if (!cfg) {
        return 10;
    }
    if (cfg->source == RADAR_SRC_ADSBFI) {
        int p = cfg->fi_period_s;
        if (p < 5) {
            p = 5;
        }
        if (p > 10) {
            p = 10;
        }
        return p;
    }
    if (cfg->source == RADAR_SRC_READSB) {
        int p = cfg->readsb_period_s;
        if (p < 1) {
            p = 1;
        }
        if (p > 5) {
            p = 5;
        }
        return p;
    }
    if (cfg->api_key[0] == '\0') {
        return 180;
    }
    if (cfg->tier == RADAR_TIER_FEEDER) {
        return 12;
    }
    if (cfg->tier == RADAR_TIER_ADHOC) {
        return 90;
    }
    return 180;
}

void radar_config_init(void)
{
    radar_config_defaults(&s_cfg);
    esp_err_t err = nvs_open(RADAR_NVS_NS, NVS_READWRITE, &s_nvs);
    if (err != ESP_OK) {
        s_ready = false;
        radar_config_apply_tz(&s_cfg);
        return;
    }
    s_ready = true;
    radar_config_blob_t blob;
    size_t size = sizeof(blob);
    err = nvs_get_blob(s_nvs, RADAR_NVS_KEY, &blob, &size);
    if (err == ESP_OK && size == sizeof(blob) && blob.magic == RADAR_CFG_MAGIC) {
        s_cfg = blob.cfg;
        clamp_cfg(&s_cfg);
    }
    radar_config_apply_tz(&s_cfg);
}

void radar_config_get(radar_config_t *out)
{
    if (out) {
        *out = s_cfg;
    }
}

void radar_config_set(const radar_config_t *in)
{
    if (!in) {
        return;
    }
    s_cfg = *in;
    clamp_cfg(&s_cfg);
    radar_config_apply_tz(&s_cfg);
    if (!s_ready) {
        return;
    }
    radar_config_blob_t blob = {.magic = RADAR_CFG_MAGIC, .cfg = s_cfg};
    esp_err_t err = nvs_set_blob(s_nvs, RADAR_NVS_KEY, &blob, sizeof(blob));
    if (err == ESP_OK) {
        nvs_commit(s_nvs);
    }
}
