/*
 * Copyright 2026 Kyle Kanderka
 *
 * SPDX-License-Identifier: MIT
 *
 * Two independent direction switches, not a quadrature encoder.
 * The pin numbers come from the Waveshare board definition. A falling edge
 * is counted only if the line is still low 2 ms later, matching the vendor
 * limit-switch debounce.
 */

#include "knob_input.h"

#include "driver/gpio.h"
#include "esp_board_manager.h"
#include "esp_board_periph.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "knob_board.h"
#include "periph_gpio.h"

#include <stdatomic.h>
#include <stdint.h>

static const char *TAG = "knob";

static int s_cw_gpio = -1;
static int s_ccw_gpio = -1;
static atomic_uint s_cw_edges;
static atomic_uint s_ccw_edges;
static atomic_uint s_cw_pulses;
static atomic_uint s_ccw_pulses;
static unsigned s_cw_seen;
static unsigned s_ccw_seen;
static bool s_cw_armed = true;
static bool s_ccw_armed = true;
static TaskHandle_t s_task;

static void IRAM_ATTR on_edge(void *arg)
{
    if ((uintptr_t)arg == 0) {
        atomic_fetch_add_explicit(&s_cw_edges, 1, memory_order_relaxed);
    } else {
        atomic_fetch_add_explicit(&s_ccw_edges, 1, memory_order_relaxed);
    }
    BaseType_t wake = pdFALSE;
    if (s_task) {
        vTaskNotifyGiveFromISR(s_task, &wake);
    }
    if (wake == pdTRUE) {
        portYIELD_FROM_ISR();
    }
}

static esp_err_t configure_switch(const char *name, int *gpio_num, int expected, gpio_isr_t isr, void *arg)
{
    periph_gpio_config_t *board_config = NULL;
    esp_err_t err = esp_board_manager_get_periph_config(name, (void **)&board_config);
    if (err != ESP_OK || !board_config) {
        ESP_LOGE(TAG, "no board config for %s", name);
        return err == ESP_OK ? ESP_ERR_INVALID_STATE : err;
    }
    periph_gpio_config_t config = *board_config;
    config.gpio_config.mode = GPIO_MODE_INPUT;
    config.gpio_config.pull_up_en = GPIO_PULLUP_ENABLE;
    config.gpio_config.pull_down_en = GPIO_PULLDOWN_DISABLE;
    config.gpio_config.intr_type = GPIO_INTR_NEGEDGE;
    err = esp_board_periph_override_config(name, &config, sizeof(config));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "override %s failed: %s", name, esp_err_to_name(err));
        return err;
    }
    err = knob_board_gpio_init(name, gpio_num);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "init %s failed: %s", name, esp_err_to_name(err));
        return err;
    }
    if (*gpio_num != expected) {
        ESP_LOGW(TAG, "%s is GPIO%d; the wiki lists GPIO%d", name, *gpio_num, expected);
    } else {
        ESP_LOGI(TAG, "%s GPIO%d", name, *gpio_num);
    }
    err = gpio_isr_handler_add(*gpio_num, isr, arg);
    if (err == ESP_ERR_INVALID_STATE) {
        err = gpio_install_isr_service(0);
        if (err == ESP_OK || err == ESP_ERR_INVALID_STATE) {
            err = gpio_isr_handler_add(*gpio_num, isr, arg);
        }
    }
    return err;
}

static void knob_task(void *arg)
{
    (void)arg;
    while (true) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(200));
        unsigned cw = atomic_load_explicit(&s_cw_edges, memory_order_relaxed);
        unsigned ccw = atomic_load_explicit(&s_ccw_edges, memory_order_relaxed);
        bool cw_new = s_cw_armed && cw != s_cw_seen;
        bool ccw_new = s_ccw_armed && ccw != s_ccw_seen;
        if (cw_new || ccw_new) {
            vTaskDelay(pdMS_TO_TICKS(2));
        }
        if (cw_new) {
            s_cw_seen = atomic_load_explicit(&s_cw_edges, memory_order_relaxed);
            if (gpio_get_level(s_cw_gpio) == 0) {
                atomic_fetch_add_explicit(&s_cw_pulses, 1, memory_order_relaxed);
                s_cw_armed = false;
            }
        } else if (!s_cw_armed && gpio_get_level(s_cw_gpio) != 0) {
            s_cw_armed = true;
            s_cw_seen = atomic_load_explicit(&s_cw_edges, memory_order_relaxed);
        }
        if (ccw_new) {
            s_ccw_seen = atomic_load_explicit(&s_ccw_edges, memory_order_relaxed);
            if (gpio_get_level(s_ccw_gpio) == 0) {
                atomic_fetch_add_explicit(&s_ccw_pulses, 1, memory_order_relaxed);
                s_ccw_armed = false;
            }
        } else if (!s_ccw_armed && gpio_get_level(s_ccw_gpio) != 0) {
            s_ccw_armed = true;
            s_ccw_seen = atomic_load_explicit(&s_ccw_edges, memory_order_relaxed);
        }
    }
}

esp_err_t knob_input_init(void)
{
    esp_err_t err = configure_switch(KNOB_BOARD_PERIPH_KNOB_CW, &s_cw_gpio, 20, on_edge, (void *)0);
    if (err != ESP_OK) {
        return err;
    }
    err = configure_switch(KNOB_BOARD_PERIPH_KNOB_CCW, &s_ccw_gpio, 21, on_edge, (void *)1);
    if (err != ESP_OK) {
        return err;
    }
    if (xTaskCreate(knob_task, "knob", 3072, NULL, 6, &s_task) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void knob_input_take(int *cw, int *ccw)
{
    static unsigned taken_cw;
    static unsigned taken_ccw;
    unsigned now_cw = atomic_load_explicit(&s_cw_pulses, memory_order_relaxed);
    unsigned now_ccw = atomic_load_explicit(&s_ccw_pulses, memory_order_relaxed);
    if (cw) {
        *cw = (int)(now_cw - taken_cw);
    }
    if (ccw) {
        *ccw = (int)(now_ccw - taken_ccw);
    }
    taken_cw = now_cw;
    taken_ccw = now_ccw;
}
