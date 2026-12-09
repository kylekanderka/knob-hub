/*
 * Copyright 2026 Kyle Kanderka
 *
 * SPDX-License-Identifier: MIT
 *
 * SoftAP setup page plus a DNS responder so phones treat the AP as a captive portal.
 * The user's Wi-Fi password is never written into the page.
 */

#include "captive_portal.h"

#include "knob_hub.h"
#include "radar_config.h"
#include "radar_plot.h"
#include "radar_wifi.h"

#include "esp_http_server.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char *TAG = "portal";

static httpd_handle_t s_httpd;
static int s_dns = -1;
static TaskHandle_t s_dns_task;
static volatile bool s_dns_run;

static const char *PAGE_HEAD =
    "<!DOCTYPE html><html><head><meta name=viewport content=\"width=device-width,initial-scale=1\">"
    "<title>Radar setup</title><style>"
    "body{background:#000;color:#e6e6e6;font-family:sans-serif;margin:16px}"
    "input,select,button{font-size:18px;width:100%;margin:8px 0;padding:10px;box-sizing:border-box}"
    "button{background:#ff5a36;color:#fff;border:0}small{color:#8a8a8a}"
    "</style></head><body><h1>Desk radar</h1>"
    "<p>2.4 GHz network only. adsb.fi is personal non-commercial use, polled every 5-10 s "
    "(published limit 1 request/s). The radar credits adsb.fi on screen.</p><form method=POST action=/save>";

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

static void url_decode(char *s)
{
    char *r = s;
    char *w = s;
    while (*r) {
        if (*r == '+' ) {
            *w++ = ' ';
            r++;
        } else if (*r == '%' && hex_nibble(r[1]) >= 0 && hex_nibble(r[2]) >= 0) {
            *w++ = (char)((hex_nibble(r[1]) << 4) | hex_nibble(r[2]));
            r += 3;
        } else {
            *w++ = *r++;
        }
    }
    *w = '\0';
}

static bool form_copy(const char *body, const char *key, char *out, size_t out_len)
{
    if (out && out_len) {
        out[0] = '\0';
    }
    if (!body || !key || !out || out_len == 0) {
        return false;
    }
    char *tmp = strdup(body);
    if (!tmp) {
        return false;
    }
    bool found = false;
    char *p = tmp;
    while (p && *p) {
        char *amp = strchr(p, '&');
        if (amp) {
            *amp = '\0';
        }
        char *eq = strchr(p, '=');
        if (eq) {
            *eq = '\0';
            url_decode(p);
            url_decode(eq + 1);
            if (strcmp(p, key) == 0) {
                strncpy(out, eq + 1, out_len - 1);
                out[out_len - 1] = '\0';
                found = true;
                break;
            }
        }
        if (!amp) {
            break;
        }
        p = amp + 1;
    }
    free(tmp);
    return found;
}

static void html_escape_attr(const char *in, char *out, size_t out_len)
{
    size_t w = 0;
    if (!in) {
        in = "";
    }
    for (const char *p = in; *p && w + 6 < out_len; p++) {
        if (*p == '&') {
            memcpy(out + w, "&amp;", 5);
            w += 5;
        } else if (*p == '"') {
            memcpy(out + w, "&quot;", 6);
            w += 6;
        } else if (*p == '<') {
            memcpy(out + w, "&lt;", 4);
            w += 4;
        } else {
            out[w++] = *p;
        }
    }
    out[w] = '\0';
}

static esp_err_t send_html(httpd_req_t *req, const char *body)
{
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_send(req, body, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t portal_get(httpd_req_t *req)
{
    const char *uri = req->uri[0] ? req->uri : "/";
    if (strstr(uri, "generate_204") || strstr(uri, "gen_204") || strstr(uri, "hotspot-detect") ||
        strstr(uri, "connecttest") || strstr(uri, "ncsi") || strstr(uri, "success.txt")) {
        httpd_resp_set_status(req, "302 Found");
        httpd_resp_set_hdr(req, "Location", "http://" RADAR_AP_IP "/");
        return httpd_resp_send(req, "", 0);
    }
    radar_config_t cfg;
    radar_config_get(&cfg);
    char ssid[64], lat[24], lon[24], url[160];
    html_escape_attr(cfg.ssid, ssid, sizeof(ssid));
    html_escape_attr(cfg.readsb_url, url, sizeof(url));
    snprintf(lat, sizeof(lat), "%.5f", cfg.lat);
    snprintf(lon, sizeof(lon), "%.5f", cfg.lon);
    char names[16][33];
    int8_t rssi[16];
    int nnet = radar_wifi_copy_ssids(names, rssi, 16);
    char *options = malloc(2400);
    char *page = malloc(11264);
    if (!options || !page) {
        free(options);
        free(page);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    size_t used = 0;
    const char *prompt = nnet ? "Choose a scanned name" : "No scan yet";
    snprintf(options, 2400, "<option value=\"\">%s</option>", prompt);
    used = strlen(options);
    for (int i = 0; i < nnet && used + 200 < 2400; i++) {
        char esc[96];
        html_escape_attr(names[i], esc, sizeof(esc));
        int wrote = snprintf(options + used, 2400 - used, "<option value=\"%s\"%s>%s (%d)</option>", esc,
                             strcmp(names[i], cfg.ssid) == 0 ? " selected" : "", esc, (int)rssi[i]);
        if (wrote < 0 || (size_t)wrote >= 2400 - used) {
            break;
        }
        used += (size_t)wrote;
    }
    char manifest_esc[256];
    html_escape_attr(knob_hub_manifest_url(), manifest_esc, sizeof(manifest_esc));
    snprintf(page, 11264,
             "%s"
             "<label>Nearby networks<br><select name=pick>%s</select></label>"
             "<label>SSID<br><input name=ssid maxlength=32 value=\"%s\" placeholder=\"or type the exact name\"></label>"
             "<label>Password<br><input name=pass type=password maxlength=64 placeholder=\"blank keeps the saved password\"></label>"
             "<label>Latitude<br><input name=lat required value=\"%s\"></label>"
             "<label>Longitude<br><input name=lon required value=\"%s\"></label>"
             "<label>Data source<br><select name=source>"
             "<option value=fi %s>adsb.fi (default)"
             "<option value=lol %s>adsb.lol"
             "<option value=rb %s>readsb on the LAN"
             "</select></label>"
             "<label>adsb.fi seconds (5-10)<br><input name=fi_s type=number min=5 max=10 value=\"%u\"></label>"
             "<label>adsb.lol key tier<br><select name=tier>"
             "<option value=0 %s>No key, 180 s"
             "<option value=1 %s>Adhoc key, 90 s"
             "<option value=2 %s>Feeder key, 12 s"
             "</select></label>"
             "<label>adsb.lol API key<br><input name=key maxlength=64 placeholder=\"blank keeps it, - clears it\"></label>"
             "<label>readsb URL<br><input name=rburl maxlength=120 value=\"%s\"></label>"
             "<label>readsb seconds (1-5)<br><input name=rs_s type=number min=1 max=5 value=\"%u\"></label>"
             "<label>UTC offset hours<br><input name=tz type=number min=-12 max=14 value=\"%d\"></label>"
             "<label>Radar theme<br><select name=theme>"
             "<option value=classic %s>Classic"
             "<option value=green %s>Green phosphor"
             "<option value=amber %s>Amber"
             "<option value=cyan %s>Blue / cyan"
             "<option value=red %s>Red night"
             "</select></label>"
             "<label>Update manifest URL<br><input name=manifest maxlength=180 value=\"%s\"></label>"
             "<label>Daily update check<br><select name=autocheck>"
             "<option value=0 %s>Off"
             "<option value=1 %s>On"
             "</select></label>"
             "<button type=submit>Save and connect</button></form>"
             "<p><small>Default home is Innisfail, Alberta. With adsb.fi the radar shows "
             "\"Data: adsb.fi\" and About links to https://adsb.fi/.</small></p></body></html>",
             PAGE_HEAD, options, ssid, lat, lon,
             cfg.source == RADAR_SRC_ADSBFI ? "selected" : "",
             cfg.source == RADAR_SRC_ADSBLOL ? "selected" : "",
             cfg.source == RADAR_SRC_READSB ? "selected" : "",
             (unsigned)cfg.fi_period_s,
             cfg.tier == RADAR_TIER_NONE ? "selected" : "",
             cfg.tier == RADAR_TIER_ADHOC ? "selected" : "",
             cfg.tier == RADAR_TIER_FEEDER ? "selected" : "",
             url, (unsigned)cfg.readsb_period_s, (int)cfg.utc_offset_h,
             cfg.theme == RADAR_THEME_CLASSIC ? "selected" : "",
             cfg.theme == RADAR_THEME_GREEN ? "selected" : "",
             cfg.theme == RADAR_THEME_AMBER ? "selected" : "",
             cfg.theme == RADAR_THEME_CYAN ? "selected" : "",
             cfg.theme == RADAR_THEME_RED ? "selected" : "",
             manifest_esc,
             knob_hub_auto_check() ? "" : "selected",
             knob_hub_auto_check() ? "selected" : "");
    esp_err_t err = send_html(req, page);
    free(options);
    free(page);
    return err;
}

static int clamp_int(const char *text, int fallback, int lo, int hi)
{
    if (!text || !text[0]) {
        return fallback;
    }
    int v = atoi(text);
    if (v < lo) {
        v = lo;
    }
    if (v > hi) {
        v = hi;
    }
    return v;
}

static esp_err_t portal_save(httpd_req_t *req)
{
    int len = req->content_len;
    if (len <= 0 || len > 4096) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "form");
    }
    char *body = calloc((size_t)len + 1, 1);
    if (!body) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
    }
    int got = 0;
    while (got < len) {
        int n = httpd_req_recv(req, body + got, (size_t)(len - got));
        if (n == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        }
        if (n <= 0) {
            free(body);
            return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "read");
        }
        got += n;
    }
    radar_config_t cfg;
    radar_config_get(&cfg);
    char ssid[40], pick[40], pass[72], lat[24], lon[24], source[8], fi_s[8], tier[8], key[88], rburl[140], rs_s[8],
        tz[8], theme[12], manifest[184], autocheck[8];
    form_copy(body, "ssid", ssid, sizeof(ssid));
    form_copy(body, "pick", pick, sizeof(pick));
    if (pick[0]) {
        snprintf(ssid, sizeof(ssid), "%.32s", pick);
    }
    radar_wifi_use_scanned_ssid(ssid, sizeof(ssid));
    form_copy(body, "pass", pass, sizeof(pass));
    form_copy(body, "lat", lat, sizeof(lat));
    form_copy(body, "lon", lon, sizeof(lon));
    form_copy(body, "source", source, sizeof(source));
    form_copy(body, "fi_s", fi_s, sizeof(fi_s));
    form_copy(body, "tier", tier, sizeof(tier));
    form_copy(body, "key", key, sizeof(key));
    form_copy(body, "rburl", rburl, sizeof(rburl));
    form_copy(body, "rs_s", rs_s, sizeof(rs_s));
    form_copy(body, "tz", tz, sizeof(tz));
    form_copy(body, "theme", theme, sizeof(theme));
    form_copy(body, "manifest", manifest, sizeof(manifest));
    form_copy(body, "autocheck", autocheck, sizeof(autocheck));

    if (ssid[0] == '\0' || strlen(ssid) > 32) {
        free(body);
        return send_html(req, "<!DOCTYPE html><html><body style=background:#000;color:#fff>"
                               "<p>SSID is required.</p><p><a href=/>Back</a></p></body></html>");
    }
    char *end = NULL;
    double lat_v = strtod(lat, &end);
    if (end == lat || lat_v < -90 || lat_v > 90) {
        free(body);
        return send_html(req, "<!DOCTYPE html><html><body style=background:#000;color:#fff>"
                               "<p>Latitude must be between -90 and 90.</p><p><a href=/>Back</a></p></body></html>");
    }
    end = NULL;
    double lon_v = strtod(lon, &end);
    if (end == lon || lon_v < -180 || lon_v > 180) {
        free(body);
        return send_html(req, "<!DOCTYPE html><html><body style=background:#000;color:#fff>"
                               "<p>Longitude must be between -180 and 180.</p><p><a href=/>Back</a></p></body></html>");
    }
    strncpy(cfg.ssid, ssid, sizeof(cfg.ssid) - 1);
    if (pass[0]) {
        strncpy(cfg.pass, pass, sizeof(cfg.pass) - 1);
        cfg.pass[sizeof(cfg.pass) - 1] = '\0';
    }
    cfg.lat = lat_v;
    cfg.lon = lon_v;
    if (strcmp(source, "lol") == 0) {
        cfg.source = RADAR_SRC_ADSBLOL;
    } else if (strcmp(source, "rb") == 0) {
        cfg.source = RADAR_SRC_READSB;
    } else {
        cfg.source = RADAR_SRC_ADSBFI;
    }
    cfg.fi_period_s = (uint8_t)clamp_int(fi_s, cfg.fi_period_s, 5, 10);
    cfg.tier = (uint8_t)clamp_int(tier, cfg.tier, 0, 2);
    if (strcmp(key, "-") == 0) {
        cfg.api_key[0] = '\0';
    } else if (key[0]) {
        strncpy(cfg.api_key, key, sizeof(cfg.api_key) - 1);
        cfg.api_key[sizeof(cfg.api_key) - 1] = '\0';
    }
    if (rburl[0]) {
        strncpy(cfg.readsb_url, rburl, sizeof(cfg.readsb_url) - 1);
        cfg.readsb_url[sizeof(cfg.readsb_url) - 1] = '\0';
    }
    cfg.readsb_period_s = (uint8_t)clamp_int(rs_s, cfg.readsb_period_s, 1, 5);
    cfg.utc_offset_h = (int8_t)clamp_int(tz, cfg.utc_offset_h, -12, 14);
    if (strcmp(theme, "green") == 0) {
        cfg.theme = RADAR_THEME_GREEN;
    } else if (strcmp(theme, "amber") == 0) {
        cfg.theme = RADAR_THEME_AMBER;
    } else if (strcmp(theme, "cyan") == 0) {
        cfg.theme = RADAR_THEME_CYAN;
    } else if (strcmp(theme, "red") == 0) {
        cfg.theme = RADAR_THEME_RED;
    } else if (strcmp(theme, "classic") == 0) {
        cfg.theme = RADAR_THEME_CLASSIC;
    }
    cfg.provisioned = 1;
    radar_config_set(&cfg);
    knob_hub_set_manifest_url(manifest);
    knob_hub_set_auto_check(strcmp(autocheck, "1") == 0);
    radar_plot_set_theme(cfg.theme);
    free(body);
    esp_err_t err = send_html(req, "<!DOCTYPE html><html><body style=background:#000;color:#e6e6e6;font-family:sans-serif>"
                                   "<h1>Saved</h1><p>The radar is joining that network. "
                                   "Reconnect your phone to it. If the screen says the join failed, "
                                   "this setup network will come back.</p></body></html>");
    /* Connect after the response is queued. A short delay lets the phone read it. */
    vTaskDelay(pdMS_TO_TICKS(400));
    radar_wifi_connect_saved();
    return err;
}

static void dns_task(void *arg)
{
    (void)arg;
    uint8_t buf[512];
    while (s_dns_run) {
        struct sockaddr_in from;
        socklen_t from_len = sizeof(from);
        int n = recvfrom(s_dns, buf, sizeof(buf), 0, (struct sockaddr *)&from, &from_len);
        if (n < 12) {
            if (!s_dns_run) {
                break;
            }
            continue;
        }
        uint16_t flags = (uint16_t)((buf[2] << 8) | buf[3]);
        if (flags & 0x8000) {
            continue;
        }
        uint16_t qd = (uint16_t)((buf[4] << 8) | buf[5]);
        if (qd < 1) {
            continue;
        }
        int i = 12;
        while (i < n && buf[i] != 0) {
            int lab = buf[i];
            if ((lab & 0xC0) == 0xC0) {
                i += 2;
                break;
            }
            i += lab + 1;
            if (i > n) {
                break;
            }
        }
        if (i >= n || buf[i] != 0) {
            continue;
        }
        i++;
        if (i + 4 > n) {
            continue;
        }
        uint16_t qtype = (uint16_t)((buf[i] << 8) | buf[i + 1]);
        int question_end = i + 4;
        buf[2] = 0x81;
        buf[3] = 0x80;
        buf[6] = 0;
        buf[7] = (qtype == 1) ? 1 : 0;
        buf[8] = buf[9] = buf[10] = buf[11] = 0;
        int out_len = question_end;
        if (qtype == 1 && out_len + 16 <= (int)sizeof(buf)) {
            buf[out_len++] = 0xC0;
            buf[out_len++] = 0x0C;
            buf[out_len++] = 0x00;
            buf[out_len++] = 0x01;
            buf[out_len++] = 0x00;
            buf[out_len++] = 0x01;
            buf[out_len++] = 0x00;
            buf[out_len++] = 0x00;
            buf[out_len++] = 0x00;
            buf[out_len++] = 60;
            buf[out_len++] = 0x00;
            buf[out_len++] = 0x04;
            buf[out_len++] = 192;
            buf[out_len++] = 168;
            buf[out_len++] = 4;
            buf[out_len++] = 1;
        }
        sendto(s_dns, buf, out_len, 0, (struct sockaddr *)&from, from_len);
    }
    vTaskDelete(NULL);
}

esp_err_t captive_portal_start(void)
{
    captive_portal_stop();
    s_dns = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s_dns < 0) {
        return ESP_FAIL;
    }
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(53);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(s_dns, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(s_dns);
        s_dns = -1;
        return ESP_FAIL;
    }
    struct timeval tv = {.tv_sec = 1, .tv_usec = 0};
    setsockopt(s_dns, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    s_dns_run = true;
    if (xTaskCreate(dns_task, "dns", 4096, NULL, 5, &s_dns_task) != pdPASS) {
        close(s_dns);
        s_dns = -1;
        s_dns_run = false;
        return ESP_ERR_NO_MEM;
    }

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.uri_match_fn = httpd_uri_match_wildcard;
    config.max_uri_handlers = 8;
    config.stack_size = 8192;
    config.lru_purge_enable = true;
    config.recv_wait_timeout = 10;
    config.send_wait_timeout = 10;
    if (httpd_start(&s_httpd, &config) != ESP_OK) {
        captive_portal_stop();
        return ESP_FAIL;
    }
    httpd_uri_t save = {.uri = "/save", .method = HTTP_POST, .handler = portal_save};
    httpd_uri_t get = {.uri = "/*", .method = HTTP_GET, .handler = portal_get};
    httpd_register_uri_handler(s_httpd, &save);
    httpd_register_uri_handler(s_httpd, &get);
    ESP_LOGI(TAG, "portal http://%s", RADAR_AP_IP);
    return ESP_OK;
}

void captive_portal_stop(void)
{
    s_dns_run = false;
    if (s_dns >= 0) {
        close(s_dns);
        s_dns = -1;
    }
    s_dns_task = NULL;
    if (s_httpd) {
        httpd_stop(s_httpd);
        s_httpd = NULL;
    }
}
