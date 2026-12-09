/*
 * Copyright 2026 Kyle Kanderka
 *
 * SPDX-License-Identifier: MIT
 *
 * Bring-up order follows the vendor examples: board prepare, wireless
 * coprocessor, then the LVGL display. Pins come from the board definition.
 */

#include "adsb_client.h"
#include "knob_hub.h"
#include "knob_input.h"
#include "knob_board.h"
#include "knob_wireless.h"
#include "radar_config.h"
#include "radar_model.h"
#include "radar_ui.h"
#include "radar_wifi.h"

#include "esp_log.h"
#include "nvs_flash.h"

static const char *TAG = "radar";

static void init_nvs(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
}

void app_main(void)
{
    init_nvs();
    knob_hub_start();
    radar_config_init();
    radar_model_init();

    esp_err_t err = knob_board_prepare();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "board prepare failed: %s", esp_err_to_name(err));
        return;
    }
    bool radio_ok = knob_wireless_init() == ESP_OK;
    if (!radio_ok) {
        ESP_LOGE(TAG, "wireless coprocessor init failed");
    } else {
        uint8_t *mac = knob_wireless_get_mac();
        if (mac) {
            ESP_LOGI(TAG, "coprocessor MAC %02x:%02x:%02x:%02x:%02x:%02x",
                     mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        }
    }

    knob_board_display_config_t display = {
        .adapter_config = ESP_LV_ADAPTER_DEFAULT_CONFIG(),
        .rotation = ESP_LV_ADAPTER_ROTATE_0,
        .tear_avoid_mode = ESP_LV_ADAPTER_TEAR_AVOID_MODE_TRIPLE_PARTIAL,
        .enable_touch = true,
    };
    display.adapter_config.task_stack_size = 48 * 1024;
    display.adapter_config.stack_in_psram = false;
    lv_display_t *screen = knob_board_display_start(&display);
    if (!screen) {
        ESP_LOGE(TAG, "display start failed");
        return;
    }
    radar_config_t cfg;
    radar_config_get(&cfg);
    esp_err_t bright = knob_board_display_brightness_set(cfg.brightness);
    if (bright != ESP_OK) {
        ESP_LOGW(TAG, "brightness: %s", esp_err_to_name(bright));
    }
    if (knob_input_init() != ESP_OK) {
        ESP_LOGE(TAG, "knob input init failed");
    }

    if (knob_board_display_lock(-1)) {
        radar_ui_start(radio_ok);
        knob_board_display_unlock();
    }

    if (radar_wifi_start() != ESP_OK) {
        ESP_LOGE(TAG, "wifi stack init failed");
    }
    adsb_client_start();
    if (!radio_ok) {
        return;
    }
    if (!cfg.provisioned || cfg.ssid[0] == '\0') {
        radar_wifi_open_portal();
    } else {
        radar_wifi_connect_saved();
    }
}
