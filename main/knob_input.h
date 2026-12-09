/*
 * Copyright 2026 Kyle Kanderka
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "esp_err.h"

/* Direction switches from the board definition. Wiki and the vendor
 * limit-switch example: GPIO20 falls once per CW detent, GPIO21 per CCW.
 * There is no knob push. BOOT and PWR are not read. */
esp_err_t knob_input_init(void);
void knob_input_take(int *cw, int *ccw);
