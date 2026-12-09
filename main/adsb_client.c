/*
 * Copyright 2026 Kyle Kanderka
 *
 * SPDX-License-Identifier: MIT
 *
 * adsb.fi is the default: personal, non-commercial, 1 request/s published limit,
 * no daily cap. This client never polls it faster than every 5 s (default 10 s).
 * adsb.lol is optional and follows the key tier (180 / 90 / 12 s). Both speak
 * the readsb `ac` array. HTTP 429 waits for Retry-After.
 */

#include "adsb_client.h"

#include "adsb_parse.h"
#include "radar_config.h"
#include "radar_geo.h"
#include "radar_model.h"
#include "radar_wifi.h"

#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_tls.h"
#include "mbedtls/error.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509.h"
#include "mbedtls/x509_crt.h"
#include "psa/crypto.h"

#include "gts_ca_pem.h"

#if !defined(MBEDTLS_SHA384_C) || !defined(MBEDTLS_SHA512_C) || !defined(MBEDTLS_ECP_DP_SECP384R1_ENABLED) || \
    !defined(MBEDTLS_ECP_DP_SECP256R1_ENABLED) || !defined(MBEDTLS_ECDSA_C)
#error SHA-384, SHA-512, secp256r1, secp384r1, and ECDSA verify must be enabled
#endif
#if !defined(PSA_WANT_ALG_SHA_384) || !defined(PSA_WANT_ECC_SECP_R1_384)
#error PSA_WANT_ALG_SHA_384 and PSA_WANT_ECC_SECP_R1_384 must be enabled
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"

#include <errno.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <arpa/inet.h>
#include <sys/socket.h>

static const char *TAG = "adsb";

#define ADSB_BODY_MAX (256 * 1024)
#define ADSB_READ_CHUNK 4096
#define ADSB_TASK_STACK (48 * 1024)

static char s_retry_after[24];
static char s_location[160];
static char *s_body;
static int s_body_cap;
static int s_body_len;
static bool s_probed;
static bool s_plain_tried;

static esp_err_t http_event(esp_http_client_event_t *evt);

static void host_of(const char *url, char *host, size_t host_len, const char **port)
{
    const char *p = strstr(url, "://");
    p = p ? p + 3 : url;
    size_t i = 0;
    while (p[i] && p[i] != '/' && p[i] != ':' && i + 1 < host_len) {
        host[i] = p[i];
        i++;
    }
    host[i] = '\0';
    *port = (strncmp(url, "https://", 8) == 0) ? "443" : "80";
    if (p[i] == ':') {
        static char custom[8];
        size_t n = 0;
        const char *d = p + i + 1;
        while (d[n] >= '0' && d[n] <= '9' && n + 1 < sizeof(custom)) {
            custom[n] = d[n];
            n++;
        }
        custom[n] = '\0';
        if (n > 0) {
            *port = custom;
        }
    }
}

static bool resolve_v4(const char *host, const char *port)
{
    struct addrinfo hints = {
        .ai_family = AF_INET,
        .ai_socktype = SOCK_STREAM,
    };
    struct addrinfo *res = NULL;
    int rc = getaddrinfo(host, port, &hints, &res);
    if (rc != 0 || !res) {
        ESP_LOGW(TAG, "getaddrinfo %s:%s failed rc=%d", host, port, rc);
        return false;
    }
    int n = 0;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        if (ai->ai_family != AF_INET || !ai->ai_addr) {
            continue;
        }
        char ip[16];
        const struct sockaddr_in *in = (const struct sockaddr_in *)ai->ai_addr;
        inet_ntop(AF_INET, &in->sin_addr, ip, sizeof(ip));
        ESP_LOGI(TAG, "getaddrinfo %s -> %s", host, ip);
        n++;
    }
    freeaddrinfo(res);
    return n > 0;
}

static void log_mbedtls(int code, int flags)
{
    int neg = code > 0 ? -code : code;
    char text[160];
    mbedtls_strerror(neg, text, sizeof(text));
    ESP_LOGW(TAG, "mbedtls %s (tls=%d -0x%04x flags=0x%x)", text, code, (unsigned)(neg < 0 ? -neg : neg), flags);
}

static void log_http_fail(esp_http_client_handle_t client, esp_err_t err, const char *url)
{
    int sock_err = esp_http_client_get_errno(client);
    int tls_code = 0;
    int tls_flags = 0;
    esp_http_client_get_and_clear_last_tls_error(client, &tls_code, &tls_flags);
    ESP_LOGW(TAG, "open failed: %s errno=%d (%s) url=%s", esp_err_to_name(err), sock_err,
             sock_err ? strerror(sock_err) : "ok", url);
    if (tls_code != 0 || tls_flags != 0) {
        log_mbedtls(tls_code, tls_flags);
    }
}

static void log_peer_chain(mbedtls_ssl_context *ssl)
{
    if (!ssl) {
        ESP_LOGW(TAG, "no ssl context for the peer chain");
        return;
    }
    const mbedtls_x509_crt *crt = mbedtls_ssl_get_peer_cert(ssl);
    if (!crt) {
        ESP_LOGW(TAG, "no peer certificate captured");
    }
    static char subject[180];
    static char issuer[180];
    static char info[240];
    for (int depth = 0; crt && depth < 6; crt = crt->next, depth++) {
        mbedtls_x509_dn_gets(subject, sizeof(subject), &crt->subject);
        mbedtls_x509_dn_gets(issuer, sizeof(issuer), &crt->issuer);
        ESP_LOGW(TAG, "peer %d subject: %.160s", depth, subject);
        ESP_LOGW(TAG, "peer %d issuer: %.160s", depth, issuer);
    }
    uint32_t flags = mbedtls_ssl_get_verify_result(ssl);
    info[0] = '\0';
    if (flags != 0 && flags != (uint32_t)-1) {
        mbedtls_x509_crt_verify_info(info, sizeof(info), " ! ", flags);
    }
    ESP_LOGW(TAG, "verify_info flags=0x%lx%s%s", (unsigned long)flags, info[0] ? " " : "", info);
}

static void log_poll(int status, int64_t content_len, int aircraft)
{
    unsigned free_stack = (unsigned)uxTaskGetStackHighWaterMark(NULL);
    ESP_LOGI(TAG, "poll status=%d content_length=%lld aircraft=%d stack_free=%u", status, (long long)content_len,
             aircraft, free_stack);
}

static bool body_reserve(int need)
{
    if (need < 0 || need > ADSB_BODY_MAX) {
        return false;
    }
    if (s_body && need + 1 <= s_body_cap) {
        return true;
    }
    int cap = s_body_cap > 0 ? s_body_cap : 8192;
    while (cap < need + 1) {
        if (cap > ADSB_BODY_MAX / 2) {
            cap = ADSB_BODY_MAX + 1;
            break;
        }
        cap *= 2;
    }
    if (cap < need + 1) {
        return false;
    }
    char *grown = heap_caps_realloc(s_body, (size_t)cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!grown) {
        grown = heap_caps_realloc(s_body, (size_t)cap, MALLOC_CAP_8BIT);
    }
    if (!grown) {
        return false;
    }
    s_body = grown;
    s_body_cap = cap;
    return true;
}

static bool tls_probe(const char *url, const char *host)
{
    psa_status_t psa = psa_crypto_init();
    ESP_LOGI(TAG, "psa_crypto_init=%d SNI=%s CA=GTS Root R4+R1+WE1 TLS1.2 SHA-384 secp384r1", (int)psa, host);
    esp_tls_t *tls = esp_tls_init();
    if (!tls) {
        ESP_LOGE(TAG, "esp_tls_init failed");
        return false;
    }
    esp_tls_cfg_t cfg = {
        .cacert_buf = (const unsigned char *)GTS_CA_PEM,
        .cacert_bytes = sizeof(GTS_CA_PEM),
        .timeout_ms = 20000,
        .common_name = host,
    };
    int ret = esp_tls_conn_http_new_sync(url, &cfg, tls);
    mbedtls_ssl_context *ssl = esp_tls_get_ssl_context(tls);
    if (ret == 1) {
        ESP_LOGI(TAG, "TLS handshake ok version=%s ciphersuite=%s",
                 ssl ? mbedtls_ssl_get_version(ssl) : "?", ssl ? mbedtls_ssl_get_ciphersuite(ssl) : "?");
        esp_tls_conn_destroy(tls);
        return true;
    }
    esp_tls_error_handle_t handle = NULL;
    int code = 0;
    int flags = 0;
    if (esp_tls_get_error_handle(tls, &handle) == ESP_OK && handle) {
        esp_tls_get_and_clear_last_error(handle, &code, &flags);
    }
    ESP_LOGW(TAG, "TLS handshake failed ret=%d", ret);
    log_mbedtls(code, flags);
    log_peer_chain(ssl);
    esp_tls_conn_destroy(tls);
    return false;
}

static void probe_plain_http(const char *https_url)
{
    if (strncmp(https_url, "https://", 8) != 0) {
        return;
    }
    char url[192];
    snprintf(url, sizeof(url), "http://%.180s", https_url + 8);
    s_location[0] = '\0';
    esp_http_client_config_t http_cfg = {
        .url = url,
        .timeout_ms = 10000,
        .event_handler = http_event,
        .method = HTTP_METHOD_GET,
        .buffer_size = 1024,
        .buffer_size_tx = 512,
    };
    esp_http_client_handle_t client = esp_http_client_init(&http_cfg);
    if (!client) {
        ESP_LOGE(TAG, "plain HTTP init failed");
        return;
    }
    esp_err_t err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    ESP_LOGW(TAG, "plain %s -> %s HTTP %d location=%s", url, esp_err_to_name(err), status,
             s_location[0] ? s_location : "-");
    if (status == 301 || status == 302 || status == 307 || status == 308) {
        ESP_LOGW(TAG, "plain HTTP does not serve the API; the server redirects to HTTPS");
    }
    esp_http_client_cleanup(client);
}

static void probe_example(void)
{
    esp_http_client_config_t http_cfg = {
        .url = "http://example.com/",
        .timeout_ms = 10000,
        .method = HTTP_METHOD_GET,
        .buffer_size = 1024,
        .buffer_size_tx = 512,
    };
    esp_http_client_handle_t client = esp_http_client_init(&http_cfg);
    if (!client) {
        ESP_LOGE(TAG, "probe http://example.com init failed");
        return;
    }
    esp_err_t err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    int sock_err = esp_http_client_get_errno(client);
    ESP_LOGI(TAG, "probe http://example.com -> %s HTTP %d errno=%d (%s)", esp_err_to_name(err), status, sock_err,
             sock_err ? strerror(sock_err) : "ok");
    esp_http_client_cleanup(client);
}

static esp_err_t http_event(esp_http_client_event_t *evt)
{
    if (evt->event_id == HTTP_EVENT_ON_HEADER && evt->header_key && evt->header_value) {
        if (strcasecmp(evt->header_key, "Retry-After") == 0) {
            snprintf(s_retry_after, sizeof(s_retry_after), "%.22s", evt->header_value);
        } else if (strcasecmp(evt->header_key, "Location") == 0) {
            snprintf(s_location, sizeof(s_location), "%.158s", evt->header_value);
        }
    }
    return ESP_OK;
}

static int parse_retry_after(void)
{
    if (s_retry_after[0] == '\0') {
        return 60;
    }
    char *end = NULL;
    long v = strtol(s_retry_after, &end, 10);
    if (end == s_retry_after || v < 1) {
        return 60;
    }
    if (v > 86400) {
        v = 86400;
    }
    return (int)v;
}

static void build_url(const radar_config_t *cfg, int radius_nm, char *url, size_t url_len)
{
    if (cfg->source == RADAR_SRC_READSB) {
        snprintf(url, url_len, "%.180s", cfg->readsb_url);
        return;
    }
    if (cfg->source == RADAR_SRC_ADSBLOL) {
        snprintf(url, url_len, "https://api.adsb.lol/v2/point/%.5f/%.5f/%d", cfg->lat, cfg->lon, radius_nm);
        return;
    }
    snprintf(url, url_len, "https://opendata.adsb.fi/api/v3/lat/%.5f/lon/%.5f/dist/%d",
             cfg->lat, cfg->lon, radius_nm);
}

static void fetch_once(void)
{
    radar_config_t cfg;
    radar_config_get(&cfg);
    int period = radar_config_poll_s(&cfg);
    int radius = RADAR_FETCH_NM;
    int64_t now = esp_timer_get_time();
    if (cfg.source == RADAR_SRC_READSB && strncmp(cfg.readsb_url, "http", 4) != 0) {
        radar_model_fail(now, 0, false, 0, period, "readsb URL");
        return;
    }

    char url[192];
    build_url(&cfg, radius, url, sizeof(url));
    ESP_LOGI(TAG, "GET %s", url);
    s_retry_after[0] = '\0';
    bool https = strncmp(url, "https://", 8) == 0;
    char host[64];
    const char *port = "443";
    host_of(url, host, sizeof(host), &port);
    esp_http_client_config_t http_cfg = {
        .url = url,
        .timeout_ms = 20000,
        .event_handler = http_event,
        .method = HTTP_METHOD_GET,
        .buffer_size = 4096,
        .buffer_size_tx = 1024,
        .user_agent = "desk-radar/" RADAR_VERSION " (personal, non-commercial)",
        .common_name = https ? host : NULL,
        .cert_pem = https ? GTS_CA_PEM : NULL,
        .cert_len = https ? sizeof(GTS_CA_PEM) : 0,
    };
    esp_http_client_handle_t client = esp_http_client_init(&http_cfg);
    if (!client) {
        log_poll(0, -1, -1);
        radar_model_fail(now, 0, false, 0, period, "http init");
        return;
    }
    if (cfg.source == RADAR_SRC_ADSBLOL && cfg.api_key[0]) {
        esp_http_client_set_header(client, "x-api-key", cfg.api_key);
    }
    esp_err_t err = esp_http_client_open(client, 0);
    if (err != ESP_OK && https) {
        log_http_fail(client, err, url);
        esp_http_client_cleanup(client);
        if (!s_plain_tried) {
            s_plain_tried = true;
            probe_plain_http(url);
        }
        ESP_LOGW(TAG, "INSECURE TLS fallback: certificate verification skipped for %s", host);
        esp_http_client_config_t insecure = http_cfg;
        insecure.cert_pem = NULL;
        insecure.cert_len = 0;
        insecure.common_name = host;
        client = esp_http_client_init(&insecure);
        if (!client) {
            log_poll(0, -1, -1);
            radar_model_fail(esp_timer_get_time(), 0, false, 0, period, "http init");
            return;
        }
        if (cfg.source == RADAR_SRC_ADSBLOL && cfg.api_key[0]) {
            esp_http_client_set_header(client, "x-api-key", cfg.api_key);
        }
        err = esp_http_client_open(client, 0);
    }
    if (err != ESP_OK) {
        log_http_fail(client, err, url);
        esp_http_client_cleanup(client);
        log_poll(0, -1, -1);
        radar_model_fail(esp_timer_get_time(), 0, false, 0, period, "network");
        return;
    }
    esp_http_client_fetch_headers(client);
    int status = esp_http_client_get_status_code(client);
    if (status == 429) {
        int wait = parse_retry_after();
        ESP_LOGW(TAG, "429 retry-after %ds", wait);
        log_poll(status, esp_http_client_get_content_length(client), -1);
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        int64_t until = esp_timer_get_time() + (int64_t)wait * 1000000LL;
        radar_model_fail(esp_timer_get_time(), 429, true, until, period, "429");
        return;
    }
    if (status != 200) {
        ESP_LOGW(TAG, "HTTP %d", status);
        log_poll(status, esp_http_client_get_content_length(client), -1);
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        char msg[24];
        snprintf(msg, sizeof(msg), "HTTP %d", status);
        /* 4xx counts toward adsb.fi's abuse limit. The scheduler still waits a full period. */
        radar_model_fail(esp_timer_get_time(), status, false, 0, period, msg);
        return;
    }
    int64_t content_len = esp_http_client_get_content_length(client);
    s_body_len = 0;
    char *chunk = heap_caps_malloc(ADSB_READ_CHUNK, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!chunk) {
        chunk = malloc(ADSB_READ_CHUNK);
    }
    if (!chunk) {
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        log_poll(status, content_len, -1);
        radar_model_fail(esp_timer_get_time(), status, false, 0, period, "oom");
        return;
    }
    bool too_large = false;
    bool read_err = false;
    while (s_body_len < ADSB_BODY_MAX) {
        int n = esp_http_client_read(client, chunk, ADSB_READ_CHUNK);
        if (n < 0) {
            read_err = true;
            break;
        }
        if (n == 0) {
            break;
        }
        if (!body_reserve(s_body_len + n)) {
            too_large = true;
            break;
        }
        memcpy(s_body + s_body_len, chunk, (size_t)n);
        s_body_len += n;
    }
    if (!too_large && !read_err && s_body_len >= ADSB_BODY_MAX) {
        int extra = esp_http_client_read(client, chunk, 1);
        too_large = extra > 0;
    }
    free(chunk);
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    if (read_err) {
        log_poll(status, content_len, -1);
        radar_model_fail(esp_timer_get_time(), status, false, 0, period, "read");
        return;
    }
    if (too_large) {
        log_poll(status, content_len, -1);
        radar_model_fail(esp_timer_get_time(), status, false, 0, period, "response too large");
        return;
    }
    if (!s_body) {
        log_poll(status, content_len, 0);
        radar_model_fail(esp_timer_get_time(), status, false, 0, period, "empty");
        return;
    }
    s_body[s_body_len] = '\0';
    adsb_ac_t *list = heap_caps_calloc(ADSB_MAX_KEEP, sizeof(adsb_ac_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!list) {
        list = calloc(ADSB_MAX_KEEP, sizeof(adsb_ac_t));
    }
    if (!list) {
        log_poll(status, content_len, -1);
        radar_model_fail(esp_timer_get_time(), status, false, 0, period, "oom");
        return;
    }
    bool found = false;
    int count = adsb_parse(s_body, (size_t)s_body_len, cfg.lat, cfg.lon, list, ADSB_MAX_KEEP, &found);
    if (!found) {
        free(list);
        log_poll(status, content_len, -1);
        radar_model_fail(esp_timer_get_time(), status, false, 0, period, "bad json");
        return;
    }
    radar_model_publish(list, count, esp_timer_get_time(), period, radius);
    free(list);
    log_poll(status, content_len, count);
    ESP_LOGI(TAG, "source %s radius %d nm body %d",
             cfg.source == RADAR_SRC_ADSBFI ? "adsb.fi" : (cfg.source == RADAR_SRC_ADSBLOL ? "adsb.lol" : "readsb"),
             radius, s_body_len);
}

static void client_task(void *arg)
{
    (void)arg;
    int64_t next = 0;
    bool resolved = false;
    while (true) {
        if (!radar_wifi_sta_ready() || !radar_wifi_net_ready()) {
            resolved = false;
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        if (!resolved) {
            radar_config_t ready_cfg;
            radar_config_get(&ready_cfg);
            int ready_radius = RADAR_FETCH_NM;
            (void)ready_cfg.source;
            char ready_url[192];
            build_url(&ready_cfg, ready_radius, ready_url, sizeof(ready_url));
            char host[64];
            const char *port = "443";
            host_of(ready_url, host, sizeof(host), &port);
            radar_wifi_log_net();
            ESP_LOGI(TAG, "resolve %s", ready_url);
            if (!resolve_v4(host, port)) {
                vTaskDelay(pdMS_TO_TICKS(2000));
                continue;
            }
            resolved = true;
            if (!s_probed) {
                s_probed = true;
                probe_example();
                if (!tls_probe(ready_url, host)) {
                    probe_plain_http(ready_url);
                    s_plain_tried = true;
                }
            }
        }
        int64_t now = esp_timer_get_time();
        radar_link_t link;
        radar_model_snapshot(NULL, 0, &link);
        int64_t wait_until = next;
        if (link.backoff_until_us > wait_until) {
            wait_until = link.backoff_until_us;
        }
        if (now < wait_until) {
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }
        int64_t started = esp_timer_get_time();
        fetch_once();
        radar_config_t cfg;
        radar_config_get(&cfg);
        int period = radar_config_poll_s(&cfg);
        int64_t ended = esp_timer_get_time();
        next = started + (int64_t)period * 1000000LL;
        if (next < ended) {
            next = ended;
        }
        /* Hard floor so a bad setting cannot exceed adsb.fi's 1 request/s. */
        if (cfg.source == RADAR_SRC_ADSBFI && next < ended + 1000000LL) {
            next = ended + 1000000LL;
        }
    }
}

void adsb_client_start(void)
{
    static bool started;
    if (started) {
        return;
    }
    started = true;
    if (xTaskCreatePinnedToCoreWithCaps(client_task, "adsb", ADSB_TASK_STACK, NULL, 4, NULL, tskNO_AFFINITY,
                                       MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        started = false;
        ESP_LOGE(TAG, "task create failed");
    } else {
        ESP_LOGI(TAG, "adsb task stack %d in PSRAM", ADSB_TASK_STACK);
    }
}
