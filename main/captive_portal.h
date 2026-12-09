/*
 * Copyright 2026 Kyle Kanderka
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "esp_err.h"

esp_err_t captive_portal_start(void);
void captive_portal_stop(void);
