/*
 * Copyright 2026 Kyle Kanderka
 *
 * SPDX-License-Identifier: MIT
 *
 * Shared by every Knob Hub program: identity banner, hub NVS (manifest URL
 * and the daily-check switch), and the HTTPS update client.
 */

#pragma once

#include <stdbool.h>

#define KNOB_LAYOUT_VERSION 1

/* Stable public manifest. GitHub redirects /releases/latest/download/ to the
 * newest release asset of this name. */
#define KNOB_DEFAULT_MANIFEST_URL "https://github.com/kylekanderka/knob-hub/releases/latest/download/manifest.json"

void knob_hub_start(void);

/* Call about once a second. Starts the daily check only when auto-check is on. */
void knob_hub_tick(bool net_ready);

/* Settings action: fetch the manifest and install this program if it is newer. */
void knob_hub_check_now(void);

const char *knob_hub_status(void);
const char *knob_hub_manifest_url(void);
void knob_hub_set_manifest_url(const char *url);
bool knob_hub_auto_check(void);
void knob_hub_set_auto_check(bool on);
