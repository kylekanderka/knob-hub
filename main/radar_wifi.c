/*
 * Copyright 2026 Kyle Kanderka
 *
 * SPDX-License-Identifier: MIT
 *
 * STA for the home network, and a separate SoftAP when the captive portal is up.
 * AP and STA are not run together: the ESP32 coprocessor path is happier that way.
 */

#include "radar_wifi.h"

#include "captive_portal.h"
#include "radar_config.h"

#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"

#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static const char *TAG = "wifi";

static esp_netif_t *s_sta;
static esp_netif_t *s_ap;
static SemaphoreHandle_t s_lock;
static radar_wifi_status_t s_status;
static bool s_started;
static bool s_timers_ready;
static bool s_switching;
static esp_timer_handle_t s_retry;
static esp_timer_handle_t s_portal_later;
static int s_join_fails;

#define RADAR_AP_CANDIDATES 12

typedef struct {
    uint8_t bssid[6];
    int8_t rssi;
    uint8_t channel;
    wifi_auth_mode_t auth;
} ap_candidate_t;

static ap_candidate_t s_cands[RADAR_AP_CANDIDATES];
static int s_cand_n;
static int s_cand_idx = -1;
static bool s_need_rescan;

#define AIR_MAX 32
#define AIR_LOG 20
#define SCAN_GAP_US (60LL * 1000 * 1000)
#define SCAN_WAIT_MS 15000
#define SCAN_DONE_BIT BIT0

typedef struct {
    char ssid[33];
    uint8_t bssid[6];
    int8_t rssi;
    uint8_t channel;
    wifi_auth_mode_t auth;
} air_ap_t;

static air_ap_t s_air[AIR_MAX];
static int s_air_n;
static int64_t s_air_us;
static bool s_scanning;
static bool s_sta_running;
static bool s_net_ready;
static EventGroupHandle_t s_scan_evt;
static volatile uint32_t s_scan_status;

static void schedule_retry(void);
static esp_err_t connect_current(void);
static void apply_tx_power(const char *when);

static void status_lock(void)
{
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
}

static void status_unlock(void)
{
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
}

static void set_state(radar_wifi_state_t state)
{
    status_lock();
    s_status.state = state;
    status_unlock();
}

static void set_reason(const char *reason)
{
    status_lock();
    if (reason && reason[0]) {
        snprintf(s_status.reason, sizeof(s_status.reason), "%.46s", reason);
    } else {
        s_status.reason[0] = '\0';
    }
    status_unlock();
}

static const char *reason_name(uint8_t reason)
{
    switch (reason) {
    case WIFI_REASON_UNSPECIFIED:
        return "UNSPECIFIED";
    case WIFI_REASON_AUTH_EXPIRE:
        return "AUTH_EXPIRE";
    case WIFI_REASON_AUTH_LEAVE:
        return "AUTH_LEAVE";
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
        return "4WAY_TIMEOUT";
    case WIFI_REASON_BEACON_TIMEOUT:
        return "BEACON_TIMEOUT";
    case WIFI_REASON_NO_AP_FOUND:
        return "NO_AP_FOUND";
    case WIFI_REASON_AUTH_FAIL:
        return "AUTH_FAIL";
    case WIFI_REASON_ASSOC_FAIL:
        return "ASSOC_FAIL";
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
        return "HANDSHAKE_TIMEOUT";
    case WIFI_REASON_CONNECTION_FAIL:
        return "CONNECTION_FAIL";
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
        return "NO_COMPAT_SEC";
    case WIFI_REASON_802_1X_AUTH_FAILED:
        return "1X_AUTH_FAILED";
    default:
        return "OTHER";
    }
}

static void format_disconnect(uint8_t reason, char *out, size_t out_len)
{
    snprintf(out, out_len, "%u %s", (unsigned)reason, reason_name(reason));
}

static const char *auth_name(wifi_auth_mode_t mode)
{
    switch (mode) {
    case WIFI_AUTH_OPEN:
        return "OPEN";
    case WIFI_AUTH_WEP:
        return "WEP";
    case WIFI_AUTH_WPA_PSK:
        return "WPA";
    case WIFI_AUTH_WPA2_PSK:
        return "WPA2";
    case WIFI_AUTH_WPA_WPA2_PSK:
        return "WPA/WPA2";
    case WIFI_AUTH_WPA3_PSK:
        return "WPA3";
    case WIFI_AUTH_WPA2_WPA3_PSK:
        return "WPA2/WPA3";
    case WIFI_AUTH_OWE:
        return "OWE";
    case WIFI_AUTH_ENTERPRISE:
    case WIFI_AUTH_WPA3_ENTERPRISE:
    case WIFI_AUTH_WPA2_WPA3_ENTERPRISE:
    case WIFI_AUTH_WPA_ENTERPRISE:
        return "ENT";
    default:
        return "OTHER";
    }
}

static bool survey_due(void)
{
    if (s_air_us == 0) {
        return true;
    }
    return esp_timer_get_time() - s_air_us >= SCAN_GAP_US;
}

static void retry_cb(void *arg)
{
    (void)arg;
    if (s_scanning) {
        schedule_retry();
        return;
    }
    wifi_mode_t mode = WIFI_MODE_NULL;
    bool sta = s_sta_running && esp_wifi_get_mode(&mode) == ESP_OK && mode == WIFI_MODE_STA;
    if (!sta || (s_need_rescan && survey_due())) {
        s_need_rescan = false;
        esp_err_t err = radar_wifi_connect_saved();
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "STA restart failed: %s", esp_err_to_name(err));
        }
        return;
    }
    if (s_need_rescan) {
        s_need_rescan = false;
        if (s_cand_n > 0) {
            s_cand_idx = 0;
        }
        ESP_LOGI(TAG, "retry uses the boot survey (%lld s old)",
                 (long long)((esp_timer_get_time() - s_air_us) / 1000000));
    }
    esp_err_t err = connect_current();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "reconnect failed: %s", esp_err_to_name(err));
        set_reason(esp_err_to_name(err));
        schedule_retry();
    }
}

static void portal_later_cb(void *arg)
{
    (void)arg;
    esp_err_t err = radar_wifi_open_portal();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "portal restart failed: %s", esp_err_to_name(err));
    }
}

static void schedule_retry(void)
{
    if (!s_timers_ready) {
        return;
    }
    esp_timer_stop(s_retry);
    esp_timer_start_once(s_retry, 5 * 1000 * 1000);
}

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    if (id == WIFI_EVENT_SCAN_DONE) {
        const wifi_event_sta_scan_done_t *done = data;
        s_scan_status = done ? done->status : 1;
        if (s_scan_evt) {
            xEventGroupSetBits(s_scan_evt, SCAN_DONE_BIT);
        }
        return;
    }
    if (s_switching) {
        return;
    }
    if (id == WIFI_EVENT_STA_START) {
        ESP_LOGI(TAG, "STA started");
    } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
        if (s_status.state == RADAR_WIFI_PORTAL) {
            return;
        }
        const wifi_event_sta_disconnected_t *disc = data;
        uint8_t reason = disc ? disc->reason : 0;
        char text[48];
        format_disconnect(reason, text, sizeof(text));
        s_join_fails++;
        s_net_ready = false;
        status_lock();
        s_status.fail_count = s_join_fails;
        status_unlock();
        set_reason(text);
        ESP_LOGW(TAG, "STA disconnected (%d) reason %s rssi=%d", s_join_fails, text,
                 disc ? (int)disc->rssi : 0);
        if (s_cand_n > 0 && s_cand_idx >= 0) {
            ESP_LOGI(TAG, "BSSID %d/%d failed", s_cand_idx + 1, s_cand_n);
            s_cand_idx++;
            if (s_cand_idx >= s_cand_n) {
                s_cand_idx = -1;
                ESP_LOGI(TAG, "every scanned BSSID failed; next join uses the SSID only");
            }
        } else {
            s_need_rescan = true;
            ESP_LOGI(TAG, "SSID join failed; next retry rescans");
        }
        if (s_status.state == RADAR_WIFI_UP || s_status.state == RADAR_WIFI_FAILED) {
            set_state(RADAR_WIFI_JOINING);
        }
        schedule_retry();
    }
}

static void on_sntp(struct timeval *tv)
{
    (void)tv;
    time_t now = time(NULL);
    struct tm utc;
    struct tm local;
    gmtime_r(&now, &utc);
    radar_config_local_tm(now, &local);
    ESP_LOGI(TAG,
             "SNTP UTC %04d-%02d-%02d %02d:%02d:%02d local %04d-%02d-%02d %02d:%02d:%02d %s",
             utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday, utc.tm_hour, utc.tm_min, utc.tm_sec,
             local.tm_year + 1900, local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec,
             RADAR_TZ_LOCAL);
}

static void log_dns(esp_netif_dns_type_t type, const char *name)
{
    esp_netif_dns_info_t dns = {0};
    if (!s_sta || esp_netif_get_dns_info(s_sta, type, &dns) != ESP_OK || dns.ip.type != ESP_IPADDR_TYPE_V4) {
        ESP_LOGI(TAG, "DNS %s: none", name);
        return;
    }
    ESP_LOGI(TAG, "DNS %s: " IPSTR, name, IP2STR(&dns.ip.u_addr.ip4));
}

static void ensure_dns(void)
{
    esp_netif_dns_info_t main_dns = {0};
    bool have = s_sta && esp_netif_get_dns_info(s_sta, ESP_NETIF_DNS_MAIN, &main_dns) == ESP_OK &&
                main_dns.ip.type == ESP_IPADDR_TYPE_V4 && main_dns.ip.u_addr.ip4.addr != 0;
    if (!have) {
        ESP_LOGW(TAG, "DHCP gave no DNS; using 1.1.1.1 and 8.8.8.8");
        esp_netif_dns_info_t dns = {0};
        dns.ip.type = ESP_IPADDR_TYPE_V4;
        esp_netif_str_to_ip4("1.1.1.1", &dns.ip.u_addr.ip4);
        esp_netif_set_dns_info(s_sta, ESP_NETIF_DNS_MAIN, &dns);
        esp_netif_str_to_ip4("8.8.8.8", &dns.ip.u_addr.ip4);
        esp_netif_set_dns_info(s_sta, ESP_NETIF_DNS_BACKUP, &dns);
    }
    log_dns(ESP_NETIF_DNS_MAIN, "main");
    log_dns(ESP_NETIF_DNS_BACKUP, "backup");
}

void radar_wifi_log_net(void)
{
    esp_netif_t *def = esp_netif_get_default_netif();
    ESP_LOGI(TAG, "default route %s", def == s_sta ? "sta" : (def ? "other" : "none"));
    log_dns(ESP_NETIF_DNS_MAIN, "main");
    log_dns(ESP_NETIF_DNS_BACKUP, "backup");
}

bool radar_wifi_net_ready(void)
{
    return s_net_ready;
}

static void on_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    if (id != IP_EVENT_STA_GOT_IP) {
        return;
    }
    const ip_event_got_ip_t *event = data;
    char ip[32];
    snprintf(ip, sizeof(ip), IPSTR, IP2STR(&event->ip_info.ip));
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    snprintf(s_status.ip, sizeof(s_status.ip), "%.15s", ip);
    s_status.state = RADAR_WIFI_UP;
    s_status.fail_count = 0;
    s_status.reason[0] = '\0';
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
    s_join_fails = 0;
    if (s_sta) {
        esp_err_t route = esp_netif_set_default_netif(s_sta);
        ESP_LOGI(TAG, "STA up %s gw " IPSTR " mask " IPSTR " default route %s", ip, IP2STR(&event->ip_info.gw),
                 IP2STR(&event->ip_info.netmask), esp_err_to_name(route));
    }
    ensure_dns();
    s_net_ready = true;
    apply_tx_power("after ip");
    if (esp_sntp_enabled() == 0) {
        esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
        esp_sntp_setservername(0, "pool.ntp.org");
        esp_sntp_set_time_sync_notification_cb(on_sntp);
        esp_sntp_init();
        ESP_LOGI(TAG, "SNTP started (pool.ntp.org). Certificate expiry check is off, so HTTPS does not wait for it");
    }
}

esp_err_t radar_wifi_start(void)
{
    if (s_started) {
        return ESP_OK;
    }
    s_lock = xSemaphoreCreateMutex();
    const esp_timer_create_args_t timer_args = {
        .callback = retry_cb,
        .name = "wifi_retry",
    };
    ESP_RETURN_ON_ERROR(esp_timer_create(&timer_args, &s_retry), TAG, "retry timer");
    const esp_timer_create_args_t portal_args = {
        .callback = portal_later_cb,
        .name = "wifi_portal",
    };
    ESP_RETURN_ON_ERROR(esp_timer_create(&portal_args, &s_portal_later), TAG, "portal timer");
    s_timers_ready = true;

    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "netif");
    ESP_RETURN_ON_ERROR(esp_event_loop_create_default(), TAG, "event loop");
    s_sta = esp_netif_create_default_wifi_sta();
    s_ap = esp_netif_create_default_wifi_ap();
    if (!s_sta || !s_ap) {
        return ESP_ERR_NO_MEM;
    }
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&cfg), TAG, "wifi init");
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), TAG, "wifi storage");
    /* Modem sleep is required if the coprocessor still has Bluetooth open.
     * WIFI_PS_NONE makes STA start log the coexistence error and never scan. */
    ESP_RETURN_ON_ERROR(esp_wifi_set_ps(WIFI_PS_MIN_MODEM), TAG, "modem sleep");
    s_scan_evt = xEventGroupCreate();
    if (!s_scan_evt) {
        return ESP_ERR_NO_MEM;
    }
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL), TAG, "wifi handler");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_ip, NULL), TAG, "ip handler");
    s_started = true;
    return ESP_OK;
}

static esp_err_t apply_sta_config(uint8_t channel, const uint8_t *bssid)
{
    radar_config_t cfg;
    radar_config_get(&cfg);
    wifi_config_t sta = {0};
    strncpy((char *)sta.sta.ssid, cfg.ssid, sizeof(sta.sta.ssid) - 1);
    strncpy((char *)sta.sta.password, cfg.pass, sizeof(sta.sta.password) - 1);
    /* WPA_PSK is the weakest acceptable mode when a password is set, so WPA,
     * WPA2, and WPA3 (including transition) are all allowed. A mixed-mode
     * threshold would be raised to the stronger of the two by the stack. */
    sta.sta.threshold.authmode = cfg.pass[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
    sta.sta.threshold.rssi = 0;
    sta.sta.pmf_cfg.capable = true;
    sta.sta.pmf_cfg.required = false;
    sta.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    memset(sta.sta.sae_h2e_identifier, 0, sizeof(sta.sta.sae_h2e_identifier));
    sta.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    sta.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    sta.sta.failure_retry_cnt = 3;
    sta.sta.channel = channel;
    if (bssid) {
        sta.sta.bssid_set = true;
        memcpy(sta.sta.bssid, bssid, 6);
    }
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    snprintf(s_status.ssid, sizeof(s_status.ssid), "%.32s", cfg.ssid);
    s_status.ip[0] = '\0';
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &sta);
    if (err != ESP_OK) {
        return err;
    }
    wifi_config_t stored = {0};
    if (esp_wifi_get_config(WIFI_IF_STA, &stored) == ESP_OK) {
        ESP_LOGI(TAG,
                 "sta cfg stored threshold=%d scan=%d sort=%d pmf=%d/%d sae_pwe=%d retry=%u h2e=%u ch=%u bssid_set=%d",
                 (int)stored.sta.threshold.authmode, (int)stored.sta.scan_method,
                 (int)stored.sta.sort_method, stored.sta.pmf_cfg.capable, stored.sta.pmf_cfg.required,
                 (int)stored.sta.sae_pwe_h2e, stored.sta.failure_retry_cnt, stored.sta.sae_h2e_identifier[0],
                 stored.sta.channel, stored.sta.bssid_set);
        if (stored.sta.threshold.authmode != sta.sta.threshold.authmode ||
            stored.sta.scan_method != WIFI_ALL_CHANNEL_SCAN ||
            stored.sta.sort_method != WIFI_CONNECT_AP_BY_SIGNAL ||
            !stored.sta.pmf_cfg.capable || stored.sta.pmf_cfg.required ||
            stored.sta.sae_pwe_h2e != WPA3_SAE_PWE_BOTH || stored.sta.failure_retry_cnt != 3 ||
            stored.sta.bssid_set != sta.sta.bssid_set) {
            ESP_LOGW(TAG, "hosted stack did not keep the full STA config");
        }
    }
    return ESP_OK;
}

static void publish_candidate(int index)
{
    status_lock();
    if (index < 0 || index >= s_cand_n) {
        s_status.ap_found = s_cand_n > 0;
        snprintf(s_status.ap_info, sizeof(s_status.ap_info), "SSID connect");
        status_unlock();
        return;
    }
    const ap_candidate_t *cand = &s_cands[index];
    char info[80];
    snprintf(info, sizeof(info), "%u/%u RSSI %d ch %u %.12s", (unsigned)(index + 1), (unsigned)s_cand_n,
             (int)cand->rssi, (unsigned)cand->channel, auth_name(cand->auth));
    s_status.ap_found = true;
    s_status.ap_rssi = cand->rssi;
    s_status.ap_channel = cand->channel;
    s_status.ap_authmode = (uint8_t)cand->auth;
    snprintf(s_status.ap_info, sizeof(s_status.ap_info), "%.46s", info);
    status_unlock();
}

static void apply_country(void)
{
    if (s_scanning) {
        ESP_LOGW(TAG, "skip country set; a scan is running");
        return;
    }
    /* AUTO and channels 1-13. A manual 1-11 CA record came back with
     * max_tx_power 36 (9 dBm) and the following set_max_tx_power read 0. */
    wifi_country_t country = {0};
    memcpy(country.cc, "CA", 2);
    country.schan = 1;
    country.nchan = 13;
    country.max_tx_power = 84;
    country.policy = WIFI_COUNTRY_POLICY_AUTO;
    esp_err_t err = esp_wifi_set_country(&country);
    if (err != ESP_OK) {
        country.max_tx_power = 0;
        err = esp_wifi_set_country(&country);
    }
    ESP_LOGI(TAG, "set country CA nchan=13 policy=auto -> %s", esp_err_to_name(err));
}

static void apply_tx_power(const char *when)
{
    if (s_scanning) {
        ESP_LOGW(TAG, "%s skip tx power; a scan is running", when);
        return;
    }
    esp_err_t set_power = esp_wifi_set_max_tx_power(84);
    int8_t power = 0;
    esp_err_t got_power = esp_wifi_get_max_tx_power(&power);
    ESP_LOGI(TAG, "%s set_max_tx_power(84)=%s", when, esp_err_to_name(set_power));
    if (got_power != ESP_OK) {
        ESP_LOGW(TAG, "%s get_max_tx_power=%s; hosted TX-power readback is not supported", when,
                 esp_err_to_name(got_power));
    } else if (power <= 0) {
        ESP_LOGW(TAG, "%s get_max_tx_power=ESP_OK value=%d; hosted TX-power readback is not supported", when,
                 (int)power);
    } else {
        ESP_LOGI(TAG, "%s get_max_tx_power value=%d (%.2f dBm)", when, (int)power, power * 0.25f);
    }
    wifi_country_t country = {0};
    esp_err_t got_country = esp_wifi_get_country(&country);
    if (got_country != ESP_OK) {
        ESP_LOGW(TAG, "%s get country failed: %s", when, esp_err_to_name(got_country));
        return;
    }
    ESP_LOGI(TAG, "%s country %.3s schan=%u nchan=%u policy=%d max_tx_power=%d (%.2f dBm)", when, country.cc,
             country.schan, country.nchan, (int)country.policy, (int)country.max_tx_power,
             country.max_tx_power * 0.25f);
    if (country.max_tx_power > 0 && country.max_tx_power < 80) {
        ESP_LOGW(TAG, "%s country max_tx_power=%d is below the 20 dBm request", when, (int)country.max_tx_power);
    }
}

static void apply_protocol(wifi_interface_t ifx)
{
    if (s_scanning) {
        return;
    }
    uint8_t proto = WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N;
    esp_err_t err = esp_wifi_set_protocol(ifx, proto);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "set 11b/g/n failed: %s", esp_err_to_name(err));
        return;
    }
    uint8_t got = 0;
    if (esp_wifi_get_protocol(ifx, &got) == ESP_OK) {
        ESP_LOGI(TAG, "protocol bitmap 0x%02x (b=%d g=%d n=%d)", got, (got & WIFI_PROTOCOL_11B) != 0,
                 (got & WIFI_PROTOCOL_11G) != 0, (got & WIFI_PROTOCOL_11N) != 0);
    }
}

static void copy_ssid(char *dst, size_t dst_len, const uint8_t *src)
{
    size_t n = 0;
    while (n + 1 < dst_len && n < 32 && src[n] != 0) {
        unsigned char c = src[n];
        dst[n] = (c >= 32 && c < 127) ? (char)c : '?';
        n++;
    }
    dst[n] = '\0';
}

static int air_best_ci(const char *ssid)
{
    int best = -1;
    for (int i = 0; i < s_air_n; i++) {
        if (s_air[i].ssid[0] == '\0' || strcasecmp(s_air[i].ssid, ssid) != 0) {
            continue;
        }
        if (best < 0 || s_air[i].rssi > s_air[best].rssi) {
            best = i;
        }
    }
    return best;
}

void radar_wifi_use_scanned_ssid(char *ssid, size_t ssid_len)
{
    if (!ssid || ssid_len < 2 || ssid[0] == '\0') {
        return;
    }
    status_lock();
    for (int i = 0; i < s_air_n; i++) {
        if (strcmp(s_air[i].ssid, ssid) == 0) {
            status_unlock();
            return;
        }
    }
    int best = air_best_ci(ssid);
    if (best >= 0) {
        ESP_LOGW(TAG, "SSID \"%s\" has no exact scan match; using \"%s\"", ssid, s_air[best].ssid);
        snprintf(ssid, ssid_len, "%.32s", s_air[best].ssid);
    }
    status_unlock();
}

int radar_wifi_copy_ssids(char ssids[][33], int8_t *rssi, int max)
{
    if (!ssids || max <= 0) {
        return 0;
    }
    int n = 0;
    status_lock();
    for (int i = 0; i < s_air_n && n < max; i++) {
        if (s_air[i].ssid[0] == '\0') {
            continue;
        }
        bool seen = false;
        for (int j = 0; j < n; j++) {
            if (strcmp(ssids[j], s_air[i].ssid) == 0) {
                seen = true;
                break;
            }
        }
        if (seen) {
            continue;
        }
        snprintf(ssids[n], 33, "%.32s", s_air[i].ssid);
        if (rssi) {
            rssi[n] = s_air[i].rssi;
        }
        n++;
    }
    status_unlock();
    return n;
}

static esp_err_t run_survey(void)
{
    if (s_scanning) {
        ESP_LOGW(TAG, "air survey skipped; a scan is already running");
        return ESP_ERR_INVALID_STATE;
    }
    if (!survey_due()) {
        ESP_LOGI(TAG, "reusing survey %lld s old, %d APs",
                 (long long)((esp_timer_get_time() - s_air_us) / 1000000), s_air_n);
        return s_air_n > 0 ? ESP_OK : ESP_ERR_WIFI_TIMEOUT;
    }
    s_scanning = true;
    esp_err_t stopped = esp_wifi_scan_stop();
    if (stopped != ESP_OK && stopped != ESP_ERR_WIFI_NOT_STARTED && stopped != ESP_ERR_WIFI_STATE) {
        ESP_LOGW(TAG, "scan stop: %s", esp_err_to_name(stopped));
    }
    vTaskDelay(pdMS_TO_TICKS(100));
    if (s_scan_evt) {
        xEventGroupClearBits(s_scan_evt, SCAN_DONE_BIT);
    }
    wifi_scan_config_t scan = {
        .show_hidden = true,
        .scan_type = WIFI_SCAN_TYPE_ACTIVE,
    };
    esp_err_t err = esp_wifi_scan_start(&scan, false);
    if (err != ESP_OK) {
        s_scanning = false;
        s_air_us = esp_timer_get_time();
        ESP_LOGW(TAG, "air survey failed: %s", esp_err_to_name(err));
        return err;
    }
    EventBits_t bits = 0;
    if (s_scan_evt) {
        bits = xEventGroupWaitBits(s_scan_evt, SCAN_DONE_BIT, pdTRUE, pdTRUE, pdMS_TO_TICKS(SCAN_WAIT_MS));
    }
    if ((bits & SCAN_DONE_BIT) == 0 || s_scan_status != 0) {
        esp_wifi_scan_stop();
        s_scanning = false;
        s_air_us = esp_timer_get_time();
        ESP_LOGW(TAG, "air survey failed: %s",
                 (bits & SCAN_DONE_BIT) == 0 ? "ESP_ERR_WIFI_TIMEOUT" : "ESP_FAIL");
        return (bits & SCAN_DONE_BIT) == 0 ? ESP_ERR_WIFI_TIMEOUT : ESP_FAIL;
    }
    uint16_t total = 0;
    esp_wifi_scan_get_ap_num(&total);
    uint16_t stored = total > 64 ? 64 : total;
    wifi_ap_record_t *records = NULL;
    if (stored > 0) {
        records = calloc(stored, sizeof(*records));
        if (records) {
            uint16_t requested = stored;
            err = esp_wifi_scan_get_ap_records(&requested, records);
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "air survey records failed: %s", esp_err_to_name(err));
                free(records);
                records = NULL;
                stored = 0;
            } else {
                stored = requested;
            }
        } else {
            stored = 0;
        }
    }
    if (records) {
        for (uint16_t i = 0; i < stored; i++) {
            for (uint16_t j = i + 1; j < stored; j++) {
                if (records[j].rssi > records[i].rssi) {
                    wifi_ap_record_t swap = records[i];
                    records[i] = records[j];
                    records[j] = swap;
                }
            }
        }
    }
    air_ap_t *fresh = calloc(AIR_MAX, sizeof(*fresh));
    int kept = 0;
    if (fresh && records) {
        for (uint16_t i = 0; i < stored && kept < AIR_MAX; i++) {
            copy_ssid(fresh[kept].ssid, sizeof(fresh[kept].ssid), records[i].ssid);
            memcpy(fresh[kept].bssid, records[i].bssid, 6);
            fresh[kept].rssi = records[i].rssi;
            fresh[kept].channel = records[i].primary;
            fresh[kept].auth = records[i].authmode;
            kept++;
        }
    }
    status_lock();
    if (fresh) {
        memcpy(s_air, fresh, AIR_MAX * sizeof(*fresh));
    }
    s_air_n = kept;
    s_air_us = esp_timer_get_time();
    s_status.ap_surveyed = true;
    s_status.ap_visible = (int)total;
    status_unlock();
    s_scanning = false;
    uint16_t shown = stored > AIR_LOG ? AIR_LOG : stored;
    ESP_LOGI(TAG, "air survey total=%u logged=%u", total, shown);
    for (uint16_t i = 0; i < shown && records; i++) {
        char ssid[33];
        copy_ssid(ssid, sizeof(ssid), records[i].ssid);
        const uint8_t *mac = records[i].bssid;
        ESP_LOGI(TAG, "air %02u \"%s\" %02x:%02x:%02x:%02x:%02x:%02x rssi=%d ch=%u auth=%s (%d)", i + 1,
                 ssid[0] ? ssid : "<hidden>", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], records[i].rssi,
                 records[i].primary, auth_name(records[i].authmode), (int)records[i].authmode);
    }
    free(fresh);
    free(records);
    apply_tx_power("after scan");
    return ESP_OK;
}

static void candidates_from_survey(void)
{
    radar_config_t cfg;
    radar_config_get(&cfg);
    char saved[33];
    snprintf(saved, sizeof(saved), "%.32s", cfg.ssid);
    radar_wifi_use_scanned_ssid(saved, sizeof(saved));
    if (strcmp(saved, cfg.ssid) != 0) {
        snprintf(cfg.ssid, sizeof(cfg.ssid), "%.32s", saved);
        radar_config_set(&cfg);
    }
    s_cand_n = 0;
    s_cand_idx = -1;
    status_lock();
    s_status.ap_scanned = s_air_us != 0;
    s_status.ap_found = false;
    s_status.ap_rssi = 0;
    s_status.ap_channel = 0;
    s_status.ap_authmode = WIFI_AUTH_UNKNOWN;
    s_status.ap_info[0] = '\0';
    for (int i = 0; i < s_air_n && s_cand_n < RADAR_AP_CANDIDATES; i++) {
        if (strcmp(s_air[i].ssid, saved) != 0) {
            continue;
        }
        ap_candidate_t *cand = &s_cands[s_cand_n++];
        memcpy(cand->bssid, s_air[i].bssid, 6);
        cand->rssi = s_air[i].rssi;
        cand->channel = s_air[i].channel;
        cand->auth = s_air[i].auth;
        const uint8_t *mac = s_air[i].bssid;
        ESP_LOGI(TAG, "bssid %02x:%02x:%02x:%02x:%02x:%02x rssi=%d ch=%u auth=%s (%d)", mac[0], mac[1], mac[2],
                 mac[3], mac[4], mac[5], s_air[i].rssi, s_air[i].channel, auth_name(s_air[i].auth),
                 (int)s_air[i].auth);
    }
    status_unlock();
    s_cand_idx = s_cand_n > 0 ? 0 : -1;
    if (s_cand_n == 0) {
        ESP_LOGW(TAG, "survey has no BSSID for \"%s\"", saved);
        status_lock();
        snprintf(s_status.ap_info, sizeof(s_status.ap_info), "SSID not in scan");
        status_unlock();
    } else {
        publish_candidate(0);
        ESP_LOGI(TAG, "\"%s\" strongest is candidate 1/%d", saved, s_cand_n);
    }
}

static esp_err_t connect_current(void)
{
    esp_err_t err;
    if (s_cand_idx >= 0 && s_cand_idx < s_cand_n) {
        const ap_candidate_t *cand = &s_cands[s_cand_idx];
        const uint8_t *mac = cand->bssid;
        ESP_LOGI(TAG, "joining %d/%d %02x:%02x:%02x:%02x:%02x:%02x rssi=%d ch=%u auth=%s", s_cand_idx + 1,
                 s_cand_n, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], cand->rssi, cand->channel,
                 auth_name(cand->auth));
        publish_candidate(s_cand_idx);
        err = apply_sta_config(cand->channel, mac);
    } else {
        ESP_LOGI(TAG, "joining by SSID");
        publish_candidate(-1);
        err = apply_sta_config(0, NULL);
    }
    if (err != ESP_OK) {
        return err;
    }
    return esp_wifi_connect();
}

static esp_err_t ensure_sta(void)
{
    if (s_scanning) {
        return ESP_ERR_INVALID_STATE;
    }
    wifi_mode_t mode = WIFI_MODE_NULL;
    if (s_sta_running && esp_wifi_get_mode(&mode) == ESP_OK && mode == WIFI_MODE_STA) {
        return ESP_OK;
    }
    s_switching = true;
    captive_portal_stop();
    if (s_timers_ready) {
        esp_timer_stop(s_retry);
    }
    esp_wifi_scan_stop();
    esp_wifi_stop();
    s_sta_running = false;
    esp_err_t err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err == ESP_OK) {
        err = apply_sta_config(0, NULL);
    }
    if (err == ESP_OK) {
        err = esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
    }
    if (err == ESP_OK) {
        apply_country();
        apply_protocol(WIFI_IF_STA);
        err = esp_wifi_start();
    }
    s_switching = false;
    if (err != ESP_OK) {
        return err;
    }
    s_sta_running = true;
    apply_tx_power("after start");
    return ESP_OK;
}

esp_err_t radar_wifi_open_portal(void)
{
    ESP_RETURN_ON_ERROR(radar_wifi_start(), TAG, "start");
    if (s_scanning) {
        return ESP_ERR_INVALID_STATE;
    }
    if (survey_due()) {
        esp_err_t scan_err = ensure_sta();
        if (scan_err == ESP_OK) {
            run_survey();
        }
    }
    s_switching = true;
    captive_portal_stop();
    if (s_timers_ready) {
        esp_timer_stop(s_retry);
    }
    esp_wifi_scan_stop();
    esp_wifi_stop();
    s_sta_running = false;
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_AP), TAG, "ap mode");
    wifi_config_t ap = {0};
    strncpy((char *)ap.ap.ssid, RADAR_AP_SSID, sizeof(ap.ap.ssid) - 1);
    strncpy((char *)ap.ap.password, RADAR_AP_PASS, sizeof(ap.ap.password) - 1);
    ap.ap.ssid_len = strlen(RADAR_AP_SSID);
    ap.ap.channel = 6;
    ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
    ap.ap.max_connection = 4;
    ap.ap.pmf_cfg.required = false;
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_AP, &ap), TAG, "ap config");
    apply_country();
    apply_protocol(WIFI_IF_AP);
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "ap start");
    s_switching = false;
    apply_tx_power("after ap start");
    ESP_RETURN_ON_ERROR(captive_portal_start(), TAG, "portal");
    s_join_fails = 0;
    status_lock();
    s_status.fail_count = 0;
    status_unlock();
    set_state(RADAR_WIFI_PORTAL);
    ESP_LOGI(TAG, "portal %s / %s", RADAR_AP_SSID, RADAR_AP_IP);
    return ESP_OK;
}

esp_err_t radar_wifi_connect_saved(void)
{
    esp_err_t err = radar_wifi_start();
    if (err != ESP_OK) {
        set_reason(esp_err_to_name(err));
        set_state(RADAR_WIFI_JOINING);
        schedule_retry();
        return err;
    }
    if (s_scanning) {
        schedule_retry();
        return ESP_ERR_INVALID_STATE;
    }
    radar_config_t cfg;
    radar_config_get(&cfg);
    if (cfg.ssid[0] == '\0') {
        return radar_wifi_open_portal();
    }
    err = ensure_sta();
    set_state(RADAR_WIFI_JOINING);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "STA start failed: %s", esp_err_to_name(err));
        set_reason(esp_err_to_name(err));
        schedule_retry();
        return err;
    }
    s_need_rescan = false;
    err = run_survey();
    if (err != ESP_OK && s_air_n == 0) {
        set_reason(esp_err_to_name(err));
    }
    candidates_from_survey();
    /* STA_START can fire inside esp_wifi_start, while s_switching is still set,
     * so the handler skips it. Connect here and check the result. */
    err = connect_current();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "STA connect failed: %s", esp_err_to_name(err));
        set_reason(esp_err_to_name(err));
        schedule_retry();
        return err;
    }
    ESP_LOGI(TAG, "STA connecting");
    return ESP_OK;
}

void radar_wifi_status(radar_wifi_status_t *out)
{
    if (!out) {
        return;
    }
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    *out = s_status;
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
}

bool radar_wifi_sta_ready(void)
{
    radar_wifi_status_t st;
    radar_wifi_status(&st);
    return st.state == RADAR_WIFI_UP;
}
