/*
 * Copyright 2026 Kyle Kanderka
 *
 * SPDX-License-Identifier: MIT
 */

#include "adsb_parse.h"

#include "radar_geo.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *skip_ws(const char *p, const char *end)
{
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) {
        p++;
    }
    return p;
}

static const char *skip_string(const char *p, const char *end)
{
    if (p >= end || *p != '"') {
        return p;
    }
    p++;
    while (p < end) {
        if (*p == '\\') {
            p += (p + 1 < end) ? 2 : 1;
            continue;
        }
        if (*p == '"') {
            return p + 1;
        }
        p++;
    }
    return end;
}

static const char *skip_value(const char *p, const char *end)
{
    p = skip_ws(p, end);
    if (p >= end) {
        return end;
    }
    if (*p == '"') {
        return skip_string(p, end);
    }
    if (*p == '{' || *p == '[') {
        char open = *p;
        char close = (open == '{') ? '}' : ']';
        int depth = 1;
        bool in_str = false;
        bool esc = false;
        p++;
        while (p < end && depth > 0) {
            char c = *p++;
            if (in_str) {
                if (esc) {
                    esc = false;
                } else if (c == '\\') {
                    esc = true;
                } else if (c == '"') {
                    in_str = false;
                }
                continue;
            }
            if (c == '"') {
                in_str = true;
            } else if (c == open) {
                depth++;
            } else if (c == close) {
                depth--;
            }
        }
        return p;
    }
    while (p < end && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\n' && *p != '\r' && *p != '\t') {
        p++;
    }
    return p;
}

static bool key_is(const char *ks, const char *ke, const char *name)
{
    size_t n = (size_t)(ke - ks);
    size_t m = strlen(name);
    return n == m && memcmp(ks, name, n) == 0;
}

static void copy_unescape(const char *s, const char *e, char *out, size_t out_len)
{
    if (!out || out_len == 0) {
        return;
    }
    size_t w = 0;
    while (s < e && w + 1 < out_len) {
        if (*s == '\\' && s + 1 < e) {
            s++;
            char c = *s++;
            if (c == 'n') {
                c = ' ';
            } else if (c == 'u') {
                c = '?';
                for (int i = 0; i < 4 && s < e; i++) {
                    s++;
                }
            }
            out[w++] = c;
            continue;
        }
        out[w++] = *s++;
    }
    out[w] = '\0';
    /* Trim spaces. Callsigns arrive right-padded. */
    while (w > 0 && out[w - 1] == ' ') {
        out[--w] = '\0';
    }
    size_t lead = 0;
    while (out[lead] == ' ') {
        lead++;
    }
    if (lead > 0) {
        memmove(out, out + lead, strlen(out + lead) + 1);
    }
}

static bool value_string(const char *vs, const char *ve, char *out, size_t out_len)
{
    vs = skip_ws(vs, ve);
    if (vs >= ve || *vs != '"') {
        if (out && out_len) {
            out[0] = '\0';
        }
        return false;
    }
    const char *body = vs + 1;
    const char *q = body;
    while (q < ve) {
        if (*q == '\\' && q + 1 < ve) {
            q += 2;
            continue;
        }
        if (*q == '"') {
            break;
        }
        q++;
    }
    copy_unescape(body, q, out, out_len);
    return true;
}

static bool value_number(const char *vs, const char *ve, double *out)
{
    vs = skip_ws(vs, ve);
    if (vs >= ve) {
        return false;
    }
    if (*vs == '"') {
        return false;
    }
    if (!isdigit((unsigned char)*vs) && *vs != '-' && *vs != '+' && *vs != '.') {
        return false;
    }
    char tmp[48];
    size_t n = (size_t)(ve - vs);
    if (n >= sizeof(tmp)) {
        n = sizeof(tmp) - 1;
    }
    memcpy(tmp, vs, n);
    tmp[n] = '\0';
    char *end = NULL;
    double v = strtod(tmp, &end);
    if (end == tmp) {
        return false;
    }
    *out = v;
    return true;
}

static bool is_emergency_squawk(const char *squawk)
{
    return strcmp(squawk, "7500") == 0 || strcmp(squawk, "7600") == 0 || strcmp(squawk, "7700") == 0;
}

static void consider(const char *obj, const char *end, double home_lat, double home_lon,
                     adsb_ac_t *out, int max_out, int *count)
{
    adsb_ac_t ac;
    memset(&ac, 0, sizeof(ac));
    bool lat_set = false;
    bool lon_set = false;

    const char *p = obj + 1;
    while (p < end) {
        p = skip_ws(p, end);
        if (p >= end || *p == '}') {
            break;
        }
        if (*p == ',') {
            p++;
            continue;
        }
        if (*p != '"') {
            break;
        }
        const char *ks = p + 1;
        const char *after = skip_string(p, end);
        const char *ke = after - 1;
        if (ke < ks) {
            break;
        }
        p = skip_ws(after, end);
        if (p >= end || *p != ':') {
            break;
        }
        p++;
        const char *vs = p;
        const char *ve = skip_value(p, end);
        p = ve;

        if (key_is(ks, ke, "hex")) {
            value_string(vs, ve, ac.hex, sizeof(ac.hex));
        } else if (key_is(ks, ke, "flight")) {
            value_string(vs, ve, ac.callsign, sizeof(ac.callsign));
        } else if (key_is(ks, ke, "t")) {
            value_string(vs, ve, ac.type, sizeof(ac.type));
        } else if (key_is(ks, ke, "r")) {
            value_string(vs, ve, ac.reg, sizeof(ac.reg));
        } else if (key_is(ks, ke, "squawk")) {
            if (!value_string(vs, ve, ac.squawk, sizeof(ac.squawk))) {
                double n = 0;
                if (value_number(vs, ve, &n) && n >= 0 && n <= 9999) {
                    snprintf(ac.squawk, sizeof(ac.squawk), "%04d", (int)lround(n));
                }
            }
        } else if (key_is(ks, ke, "lat")) {
            if (value_number(vs, ve, &ac.lat)) {
                lat_set = true;
            }
        } else if (key_is(ks, ke, "lon")) {
            if (value_number(vs, ve, &ac.lon)) {
                lon_set = true;
            }
        } else if (key_is(ks, ke, "gs")) {
            double n = 0;
            if (value_number(vs, ve, &n)) {
                ac.gs_kt = (float)n;
                ac.has_gs = true;
            }
        } else if (key_is(ks, ke, "track")) {
            double n = 0;
            if (value_number(vs, ve, &n)) {
                ac.track_deg = (float)n;
                ac.has_track = true;
            }
        } else if (key_is(ks, ke, "baro_rate")) {
            double n = 0;
            if (value_number(vs, ve, &n)) {
                ac.baro_rate = (float)n;
                ac.has_rate = true;
            }
        } else if (key_is(ks, ke, "seen_pos")) {
            double n = 0;
            if (value_number(vs, ve, &n)) {
                ac.seen_pos = (float)n;
                ac.has_seen = true;
            }
        } else if (key_is(ks, ke, "alt_baro")) {
            char text[16];
            if (value_string(vs, ve, text, sizeof(text))) {
                if (strcasecmp(text, "ground") == 0) {
                    ac.on_ground = true;
                    ac.has_alt = true;
                    ac.alt_ft = 0;
                }
            } else {
                double n = 0;
                if (value_number(vs, ve, &n)) {
                    ac.alt_ft = (int)lround(n);
                    ac.has_alt = true;
                }
            }
        }
    }

    if (ac.hex[0] == '\0' || !lat_set || !lon_set) {
        return;
    }
    if (ac.has_seen && ac.seen_pos > 30.0f) {
        return;
    }
    if (ac.callsign[0] == '\0') {
        const char *fallback = ac.reg[0] ? ac.reg : ac.hex;
        snprintf(ac.callsign, sizeof(ac.callsign), "%.11s", fallback);
    }
    ac.emergency = is_emergency_squawk(ac.squawk);
    double dist = 0;
    radar_offset_km(ac.lat, ac.lon, home_lat, home_lon, NULL, NULL, &dist, NULL);
    ac.dist_km = dist;

    if (*count < max_out) {
        out[(*count)++] = ac;
        return;
    }
    int far = 0;
    for (int i = 1; i < *count; i++) {
        if (out[i].dist_km > out[far].dist_km) {
            far = i;
        }
    }
    if (ac.dist_km < out[far].dist_km) {
        out[far] = ac;
    }
}

static const char *find_array(const char *json, const char *end, const char *key)
{
    size_t key_len = strlen(key);
    bool in_str = false;
    bool esc = false;
    int depth = 0;
    for (const char *p = json; p < end; p++) {
        char c = *p;
        if (in_str) {
            if (esc) {
                esc = false;
            } else if (c == '\\') {
                esc = true;
            } else if (c == '"') {
                in_str = false;
            }
            continue;
        }
        if (c == '"') {
            if (depth == 1 && (size_t)(end - (p + 1)) > key_len + 1 &&
                memcmp(p + 1, key, key_len) == 0 && p[1 + key_len] == '"') {
                const char *q = skip_ws(p + 2 + key_len, end);
                if (q < end && *q == ':') {
                    q = skip_ws(q + 1, end);
                    if (q < end && *q == '[') {
                        return q;
                    }
                }
            }
            in_str = true;
            continue;
        }
        if (c == '{' || c == '[') {
            depth++;
        } else if (c == '}' || c == ']') {
            if (depth > 0) {
                depth--;
            }
        }
    }
    return NULL;
}

int adsb_parse(const char *json, size_t len, double home_lat, double home_lon,
               adsb_ac_t *out, int max_out, bool *found_array)
{
    if (found_array) {
        *found_array = false;
    }
    if (!json || !out || max_out <= 0) {
        return 0;
    }
    if (max_out > ADSB_MAX_KEEP) {
        max_out = ADSB_MAX_KEEP;
    }
    const char *end = json + len;
    const char *arr = find_array(json, end, "ac");
    if (!arr) {
        arr = find_array(json, end, "aircraft");
    }
    if (!arr) {
        return 0;
    }
    if (found_array) {
        *found_array = true;
    }
    int count = 0;
    const char *p = arr + 1;
    while (p < end) {
        p = skip_ws(p, end);
        if (p >= end || *p == ']') {
            break;
        }
        if (*p == ',') {
            p++;
            continue;
        }
        if (*p != '{') {
            break;
        }
        const char *obj_end = skip_value(p, end);
        if (obj_end <= p) {
            break;
        }
        /* skip_value returns just past the closing brace. */
        consider(p, obj_end, home_lat, home_lon, out, max_out, &count);
        p = obj_end;
    }
    return count;
}
