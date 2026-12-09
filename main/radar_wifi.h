/*
 * Copyright 2026 Kyle Kanderka
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "esp_err.h"

#include <stdbool.h>

#define RADAR_AP_SSID "Radar-Setup"
#define RADAR_AP_PASS "radar-setup"
#define RADAR_AP_IP "192.168.4.1"

typedef enum {
    RADAR_WIFI_IDLE = 0,
    RADAR_WIFI_PORTAL,
    RADAR_WIFI_JOINING,
    RADAR_WIFI_UP,
    RADAR_WIFI_FAILED,
} radar_wifi_state_t;

typedef struct {
    radar_wifi_state_t state;
    char ssid[33];
    char ip[16];
    char reason[48];
    char ap_info[48];
    int fail_count;
    bool ap_scanned;
    bool ap_surveyed;
    int ap_visible;
    bool ap_found;
    int8_t ap_rssi;
    uint8_t ap_channel;
    uint8_t ap_authmode;
} radar_wifi_status_t;

esp_err_t radar_wifi_start(void);
esp_err_t radar_wifi_open_portal(void);
esp_err_t radar_wifi_connect_saved(void);
void radar_wifi_status(radar_wifi_status_t *out);
bool radar_wifi_sta_ready(void);
/** True after STA has an address and a DNS server (DHCP or the public fallback). */
bool radar_wifi_net_ready(void);
/** Log the STA default route and the DNS servers lwIP will use. */
void radar_wifi_log_net(void);

/** Copy unique scanned SSIDs, strongest first. Returns how many were copied. */
int radar_wifi_copy_ssids(char ssids[][33], int8_t *rssi, int max);

/** If ssid differs only by case from a scanned name, replace it with that exact name. */
void radar_wifi_use_scanned_ssid(char *ssid, size_t ssid_len);
