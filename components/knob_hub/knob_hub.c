/*
 * Copyright 2026 Kyle Kanderka
 *
 * SPDX-License-Identifier: MIT
 */

#include "knob_hub.h"

#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "mbedtls/md.h"
#include "nvs.h"
#include "nvs_flash.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <ctype.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

static const char *TAG = "knob";

#define KNOB_NVS_NS "knob"
#define KNOB_URL_MAX 180
#define MANIFEST_MAX (24 * 1024)
#define HTTP_CHUNK 4096

static char s_url[KNOB_URL_MAX + 1];
static char s_status[24] = "Check";
static bool s_auto;
static bool s_busy;
static int64_t s_next_check_us;
static nvs_handle_t s_nvs;
static bool s_nvs_open;

static void set_status(const char *text)
{
    snprintf(s_status, sizeof(s_status), "%.23s", text ? text : "Check");
}

static void load_nvs(void)
{
    s_url[0] = '\0';
    s_auto = false;
    if (nvs_open(KNOB_NVS_NS, NVS_READWRITE, &s_nvs) != ESP_OK) {
        s_nvs_open = false;
        return;
    }
    s_nvs_open = true;
    size_t len = sizeof(s_url);
    if (nvs_get_str(s_nvs, "url", s_url, &len) != ESP_OK) {
        s_url[0] = '\0';
    }
    uint8_t auto_check = 0;
    if (nvs_get_u8(s_nvs, "auto", &auto_check) == ESP_OK) {
        s_auto = auto_check != 0;
    }
}

static void save_nvs(void)
{
    if (!s_nvs_open) {
        return;
    }
    nvs_set_str(s_nvs, "url", s_url);
    nvs_set_u8(s_nvs, "auto", s_auto ? 1 : 0);
    nvs_commit(s_nvs);
}

const char *knob_hub_status(void)
{
    return s_status;
}

const char *knob_hub_manifest_url(void)
{
    return s_url[0] ? s_url : KNOB_DEFAULT_MANIFEST_URL;
}

void knob_hub_set_manifest_url(const char *url)
{
    if (!url || !url[0] || strcmp(url, KNOB_DEFAULT_MANIFEST_URL) == 0) {
        s_url[0] = '\0';
    } else {
        snprintf(s_url, sizeof(s_url), "%s", url);
    }
    save_nvs();
}

bool knob_hub_auto_check(void)
{
    return s_auto;
}

void knob_hub_set_auto_check(bool on)
{
    s_auto = on;
    if (on && s_next_check_us == 0) {
        s_next_check_us = esp_timer_get_time() + 60LL * 1000000LL;
    }
    save_nvs();
}

static void print_banner(void)
{
    const esp_app_desc_t *desc = esp_app_get_description();
    const esp_partition_t *run = esp_ota_get_running_partition();
    const char *slot = (run && run->label[0]) ? run->label : "app";
    const char *id = (desc && desc->project_name[0]) ? desc->project_name : "app";
    const char *ver = (desc && desc->version[0]) ? desc->version : "0.0.0";
    printf("KNOBAPP id=%s ver=%s layout=%d slot=%s\n", id, ver, KNOB_LAYOUT_VERSION, slot);
    fflush(stdout);
    ESP_LOGI(TAG, "KNOBAPP id=%s ver=%s layout=%d slot=%s", id, ver, KNOB_LAYOUT_VERSION, slot);
}

static void banner_again(void *arg)
{
    (void)arg;
    print_banner();
}

static void mark_valid(void *arg)
{
    (void)arg;
    const esp_partition_t *run = esp_ota_get_running_partition();
    esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
    if (run && esp_ota_get_state_partition(run, &state) == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY) {
        if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
            ESP_LOGI(TAG, "update confirmed");
        }
    }
}

static void identify_task(void *arg)
{
    (void)arg;
    int fd = fileno(stdin);
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) {
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
    char line[80];
    int n = 0;
    for (;;) {
        int c = fgetc(stdin);
        if (c == EOF) {
            clearerr(stdin);
            vTaskDelay(pdMS_TO_TICKS(40));
            continue;
        }
        if (c == '\r' || c == '\n') {
            line[n] = '\0';
            if (strcasecmp(line, "KNOBAPP?") == 0) {
                print_banner();
            }
            n = 0;
        } else if (n < (int)sizeof(line) - 1 && c >= 32) {
            line[n++] = (char)c;
        }
    }
}

static int ver_part(const char *s, int *maj, int *min, int *pat)
{
    *maj = 0;
    *min = 0;
    *pat = 0;
    if (!s || !s[0]) {
        return -1;
    }
    sscanf(s, "%d.%d.%d", maj, min, pat);
    return 0;
}

static int ver_cmp(const char *a, const char *b)
{
    int am, an, ap, bm, bn, bp;
    ver_part(a, &am, &an, &ap);
    ver_part(b, &bm, &bn, &bp);
    if (am != bm) {
        return am - bm;
    }
    if (an != bn) {
        return an - bn;
    }
    return ap - bp;
}

static void resolve_url(const char *base, const char *rel, char *out, size_t n)
{
    out[0] = '\0';
    if (!rel || !rel[0] || n < 8) {
        return;
    }
    if (strncmp(rel, "https://", 8) == 0 || strncmp(rel, "http://", 7) == 0) {
        snprintf(out, n, "%s", rel);
        return;
    }
    const char *slash = base ? strrchr(base, '/') : NULL;
    if (!slash) {
        snprintf(out, n, "%s", rel);
        return;
    }
    size_t pre = (size_t)(slash - base + 1);
    if (pre + strlen(rel) + 1 > n) {
        return;
    }
    memcpy(out, base, pre);
    memcpy(out + pre, rel, strlen(rel) + 1);
}

static bool hex_eq(const char *hex, const uint8_t hash[32])
{
    if (!hex) {
        return false;
    }
    while (*hex == ' ' || *hex == '\n') {
        hex++;
    }
    for (int i = 0; i < 32; i++) {
        char pair[3] = {hex[i * 2], hex[i * 2 + 1], 0};
        if (!isxdigit((unsigned char)pair[0]) || !isxdigit((unsigned char)pair[1])) {
            return false;
        }
        if ((uint8_t)strtol(pair, NULL, 16) != hash[i]) {
            return false;
        }
    }
    return true;
}

static esp_err_t http_open(const char *url, esp_http_client_handle_t *out)
{
    esp_http_client_config_t cfg = {
        .url = url,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 30000,
        .buffer_size = HTTP_CHUNK,
        .max_redirection_count = 8,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) {
        return ESP_ERR_NO_MEM;
    }
    esp_err_t err = esp_http_client_open(client, 0);
    if (err != ESP_OK) {
        esp_http_client_cleanup(client);
        return err;
    }
    esp_http_client_fetch_headers(client);
    int status = esp_http_client_get_status_code(client);
    if (status != 200) {
        ESP_LOGW(TAG, "HTTP %d for %.80s", status, url);
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return ESP_FAIL;
    }
    *out = client;
    return ESP_OK;
}

static char *http_body(const char *url, int *out_len)
{
    esp_http_client_handle_t client = NULL;
    esp_err_t err = http_open(url, &client);
    if (err != ESP_OK) {
        return NULL;
    }
    char *body = heap_caps_malloc(MANIFEST_MAX + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!body) {
        body = malloc(MANIFEST_MAX + 1);
    }
    if (!body) {
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return NULL;
    }
    int got = 0;
    while (got < MANIFEST_MAX) {
        int n = esp_http_client_read(client, body + got, MANIFEST_MAX - got);
        if (n < 0) {
            free(body);
            body = NULL;
            got = 0;
            break;
        }
        if (n == 0) {
            break;
        }
        got += n;
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    if (!body) {
        return NULL;
    }
    body[got] = '\0';
    if (out_len) {
        *out_len = got;
    }
    return body;
}

static const char *skip_string(const char *s)
{
    if (*s != '"') {
        return s;
    }
    s++;
    while (*s && *s != '"') {
        if (*s == '\\' && s[1]) {
            s += 2;
        } else {
            s++;
        }
    }
    if (*s == '"') {
        s++;
    }
    return s;
}

static void copy_json_string(const char *s, char *out, size_t n)
{
    out[0] = '\0';
    if (*s != '"' || n == 0) {
        return;
    }
    s++;
    size_t w = 0;
    while (*s && *s != '"') {
        char c = *s++;
        if (c == '\\' && *s) {
            char e = *s++;
            if (e == 'n') {
                c = '\n';
            } else if (e == 'u') {
                c = '?';
                for (int i = 0; i < 4 && *s; i++) {
                    s++;
                }
            } else {
                c = e;
            }
        }
        if (w + 1 < n) {
            out[w++] = c;
        }
    }
    out[w] = '\0';
}

static const char *match_brace(const char *s, const char **end)
{
    if (*s != '{') {
        return NULL;
    }
    int depth = 0;
    bool in_str = false;
    for (const char *p = s; *p; p++) {
        if (in_str) {
            if (*p == '\\' && p[1]) {
                p++;
                continue;
            }
            if (*p == '"') {
                in_str = false;
            }
            continue;
        }
        if (*p == '"') {
            in_str = true;
        } else if (*p == '{') {
            depth++;
        } else if (*p == '}') {
            depth--;
            if (depth == 0) {
                *end = p + 1;
                return s;
            }
        }
    }
    return NULL;
}

static bool object_string(const char *obj, const char *key, char *out, size_t n)
{
    const char *end = NULL;
    if (!match_brace(obj, &end)) {
        return false;
    }
    const char *p = obj + 1;
    int depth = 1;
    bool in_str = false;
    while (p < end) {
        if (in_str) {
            if (*p == '\\' && p[1]) {
                p += 2;
                continue;
            }
            if (*p == '"') {
                in_str = false;
            }
            p++;
            continue;
        }
        if (*p == '"') {
            char name[32];
            copy_json_string(p, name, sizeof(name));
            const char *after = skip_string(p);
            while (*after == ' ' || *after == '\n' || *after == '\r' || *after == '\t') {
                after++;
            }
            if (*after == ':' && depth == 1 && strcmp(name, key) == 0) {
                after++;
                while (*after == ' ' || *after == '\n' || *after == '\r' || *after == '\t') {
                    after++;
                }
                if (*after == '"') {
                    copy_json_string(after, out, n);
                    return out[0] != '\0';
                }
                return false;
            }
            p = after;
            continue;
        }
        if (*p == '{' || *p == '[') {
            depth++;
        } else if (*p == '}' || *p == ']') {
            depth--;
        }
        p++;
    }
    return false;
}

static int object_int(const char *obj, const char *key)
{
    char buf[16];
    const char *end = NULL;
    if (!match_brace(obj, &end)) {
        return 0;
    }
    const char *p = obj + 1;
    int depth = 1;
    bool in_str = false;
    while (p < end) {
        if (in_str) {
            if (*p == '\\' && p[1]) {
                p += 2;
                continue;
            }
            if (*p == '"') {
                in_str = false;
            }
            p++;
            continue;
        }
        if (*p == '"') {
            char name[32];
            copy_json_string(p, name, sizeof(name));
            const char *after = skip_string(p);
            while (*after == ' ' || *after == '\n' || *after == '\r' || *after == '\t') {
                after++;
            }
            if (*after == ':' && depth == 1 && strcmp(name, key) == 0) {
                after++;
                while (*after == ' ' || *after == '\n' || *after == '\r' || *after == '\t') {
                    after++;
                }
                size_t i = 0;
                while (i + 1 < sizeof(buf) && (isdigit((unsigned char)after[i]) || after[i] == '-')) {
                    buf[i] = after[i];
                    i++;
                }
                buf[i] = '\0';
                return atoi(buf);
            }
            p = after;
            continue;
        }
        if (*p == '{' || *p == '[') {
            depth++;
        } else if (*p == '}' || *p == ']') {
            depth--;
        }
        p++;
    }
    return 0;
}

static void ota_task(void *arg)
{
    (void)arg;
    const esp_app_desc_t *desc = esp_app_get_description();
    const char *self_id = (desc && desc->project_name[0]) ? desc->project_name : "";
    const char *self_ver = (desc && desc->version[0]) ? desc->version : "0.0.0";
    const char *manifest_url = knob_hub_manifest_url();
    set_status("Checking");
    ESP_LOGI(TAG, "manifest %s", manifest_url);

    char *body = http_body(manifest_url, NULL);
    if (!body) {
        set_status("Failed");
        s_busy = false;
        vTaskDelete(NULL);
        return;
    }
    char new_ver[24] = {0};
    char bin_rel[200] = {0};
    char sha[80] = {0};
    int min_part = 0;
    bool found = false;
    const char *programs_key = strstr(body, "\"programs\"");
    if (programs_key) {
        const char *arr = strchr(programs_key, '[');
        const char *p = arr ? arr + 1 : NULL;
        while (p && *p) {
            while (*p && *p != '{' && *p != ']') {
                p++;
            }
            if (*p != '{') {
                break;
            }
            const char *obj_end = NULL;
            if (!match_brace(p, &obj_end)) {
                break;
            }
            char id[32];
            if (object_string(p, "id", id, sizeof(id)) && strcmp(id, self_id) == 0) {
                object_string(p, "version", new_ver, sizeof(new_ver));
                if (!object_string(p, "app_bin_url", bin_rel, sizeof(bin_rel))) {
                    object_string(p, "url", bin_rel, sizeof(bin_rel));
                }
                object_string(p, "sha256", sha, sizeof(sha));
                min_part = object_int(p, "min_partition");
                found = true;
                break;
            }
            p = obj_end;
        }
    }
    free(body);
    if (!found) {
        ESP_LOGW(TAG, "manifest has no id=%s", self_id);
        set_status("Failed");
        s_busy = false;
        vTaskDelete(NULL);
        return;
    }
    if (min_part > KNOB_LAYOUT_VERSION) {
        ESP_LOGW(TAG, "manifest wants partition %d; this bootloader layout is %d", min_part, KNOB_LAYOUT_VERSION);
        set_status("Need PC");
        s_busy = false;
        vTaskDelete(NULL);
        return;
    }
    if (ver_cmp(new_ver, self_ver) <= 0) {
        ESP_LOGI(TAG, "already %s (manifest %s)", self_ver, new_ver);
        set_status("Current");
        s_busy = false;
        vTaskDelete(NULL);
        return;
    }
    char bin_url[256];
    resolve_url(manifest_url, bin_rel, bin_url, sizeof(bin_url));
    if (!bin_url[0] || !sha[0]) {
        set_status("Failed");
        s_busy = false;
        vTaskDelete(NULL);
        return;
    }

    set_status("Installing");
    ESP_LOGI(TAG, "install %s from %.120s", new_ver, bin_url);
    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    if (!part) {
        set_status("Failed");
        s_busy = false;
        vTaskDelete(NULL);
        return;
    }
    esp_ota_handle_t handle = 0;
    if (esp_ota_begin(part, OTA_WITH_SEQUENTIAL_WRITES, &handle) != ESP_OK) {
        set_status("Failed");
        s_busy = false;
        vTaskDelete(NULL);
        return;
    }
    esp_http_client_handle_t client = NULL;
    if (http_open(bin_url, &client) != ESP_OK) {
        esp_ota_abort(handle);
        set_status("Failed");
        s_busy = false;
        vTaskDelete(NULL);
        return;
    }
    mbedtls_md_context_t md;
    mbedtls_md_init(&md);
    const mbedtls_md_info_t *info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    bool hash_ok = info && mbedtls_md_setup(&md, info, 0) == 0 && mbedtls_md_starts(&md) == 0;
    char chunk[HTTP_CHUNK];
    bool write_ok = hash_ok;
    while (write_ok) {
        int n = esp_http_client_read(client, chunk, sizeof(chunk));
        if (n < 0) {
            write_ok = false;
            break;
        }
        if (n == 0) {
            break;
        }
        if (mbedtls_md_update(&md, (const unsigned char *)chunk, (size_t)n) != 0 ||
            esp_ota_write(handle, chunk, (size_t)n) != ESP_OK) {
            write_ok = false;
            break;
        }
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    uint8_t hash[32];
    if (write_ok) {
        write_ok = mbedtls_md_finish(&md, hash) == 0 && hex_eq(sha, hash);
    }
    mbedtls_md_free(&md);
    if (!write_ok) {
        esp_ota_abort(handle);
        set_status("Bad hash");
        ESP_LOGW(TAG, "update rejected");
        s_busy = false;
        vTaskDelete(NULL);
        return;
    }
    if (esp_ota_end(handle) != ESP_OK || esp_ota_set_boot_partition(part) != ESP_OK) {
        set_status("Failed");
        s_busy = false;
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "rebooting into %s on %s", new_ver, part->label);
    esp_restart();
}

void knob_hub_check_now(void)
{
    if (s_busy) {
        return;
    }
    s_busy = true;
    set_status("Checking");
    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(ota_task, "knobota", 32 * 1024, NULL, 4, NULL, tskNO_AFFINITY,
                                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ok != pdPASS) {
        s_busy = false;
        set_status("Failed");
    }
}

void knob_hub_tick(bool net_ready)
{
    if (!s_auto || !net_ready || s_busy) {
        return;
    }
    int64_t now = esp_timer_get_time();
    if (s_next_check_us == 0) {
        s_next_check_us = now + 60LL * 1000000LL;
    }
    if (now < s_next_check_us) {
        return;
    }
    s_next_check_us = now + 24LL * 3600LL * 1000000LL;
    knob_hub_check_now();
}

void knob_hub_start(void)
{
    load_nvs();
    print_banner();
    const esp_timer_create_args_t again = {.callback = banner_again, .name = "knob_id"};
    esp_timer_handle_t again_timer = NULL;
    if (esp_timer_create(&again, &again_timer) == ESP_OK) {
        esp_timer_start_once(again_timer, 2000000);
    }
    const esp_timer_create_args_t mark = {.callback = mark_valid, .name = "knob_ok"};
    esp_timer_handle_t mark_timer = NULL;
    if (esp_timer_create(&mark, &mark_timer) == ESP_OK) {
        esp_timer_start_once(mark_timer, 20000000);
    }
    xTaskCreate(identify_task, "knobid", 4096, NULL, 3, NULL);
    if (s_auto) {
        s_next_check_us = esp_timer_get_time() + 60LL * 1000000LL;
    }
}
