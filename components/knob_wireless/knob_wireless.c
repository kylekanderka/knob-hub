/*
 * SPDX-FileCopyrightText: 2026 Waveshare
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Modified by Kyle Kanderka, 2026: SDIO coprocessor start matches the
 * vendor 03_wifi example, without Bluetooth.
 */

#include <stdbool.h>

#include "sdkconfig.h"

#include "esp_board_manager.h"
#include "esp_extconn.h"
#include "esp_log.h"
#include "dev_custom.h"

#include "knob_wireless.h"

static const char *TAG = "knob_wireless";

#define KNOB_BOARD_DEVICE_WIRELESS "wireless"

static uint8_t s_wireless_handle;
static bool s_extconn_initialized;

static int wireless_init(void *config, int config_size, void **device_handle)
{
    (void)config;
    (void)config_size;
    if (device_handle == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (!s_extconn_initialized) {
        esp_extconn_config_t extconn_config = ESP_EXTCONN_CONFIG_DEFAULT();
        esp_err_t ret = esp_extconn_init(&extconn_config);
        if (ret != ESP_OK) {
            return ret;
        }
        s_extconn_initialized = true;
    }

    *device_handle = &s_wireless_handle;
    return ESP_OK;
}

static int wireless_deinit(void *device_handle)
{
    /* esp-extconn 0.3.3 has no public transport deinitialization API. The
     * device therefore remains active for this application process. Do not
     * report a successful shutdown that did not happen. */
    return device_handle == &s_wireless_handle ? ESP_ERR_NOT_SUPPORTED : ESP_ERR_INVALID_ARG;
}

CUSTOM_DEVICE_IMPLEMENT(wireless, wireless_init, wireless_deinit);

esp_err_t knob_wireless_init(void)
{
    esp_err_t ret = esp_board_manager_prepare();
    if (ret != ESP_OK) {
        return ret;
    }
    ret = esp_board_manager_init_device_by_name(KNOB_BOARD_DEVICE_WIRELESS);
    if (ret == ESP_OK) {
        /* Same pins and esp-extconn 0.3.3 as examples/esp-idf/03_wifi. The
         * driver holds BOOT low, pulses ENABLE (GPIO54), then downloads the
         * coprocessor image over SDIO. There is no separate slave firmware. */
        ESP_LOGI(TAG, "extconn 0.3.3 SDIO slot %d clk %d cmd %d d0 %d d1 %d d2 %d d3 %d en %d boot %d",
                 CONFIG_ESP_EXT_CONN_SDIO_SLOT, CONFIG_ESP_EXT_CONN_SDIO_CLK_PIN,
                 CONFIG_ESP_EXT_CONN_SDIO_CMD_PIN, CONFIG_ESP_EXT_CONN_SDIO_D0_PIN,
                 CONFIG_ESP_EXT_CONN_SDIO_D1_PIN, CONFIG_ESP_EXT_CONN_SDIO_D2_PIN,
                 CONFIG_ESP_EXT_CONN_SDIO_D3_PIN, CONFIG_ESP_EXT_CONN_SLAVE_ENABLE_PIN,
                 CONFIG_ESP_EXT_CONN_SLAVE_BOOT_PIN);
    }
    return ret;
}

uint8_t *knob_wireless_get_mac(void)
{
    return esp_extconn_get_mac();
}
