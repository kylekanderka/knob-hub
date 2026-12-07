/* Host checks for projection, ring labels, dead reckoning, and JSON parsing. */
#include "adsb_parse.h"
#include "radar_geo.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int fails;

static void expect_str(const char *name, const char *got, const char *want)
{
    if (strcmp(got, want) != 0) {
        printf("FAIL %s: got \"%s\" want \"%s\"\n", name, got, want);
        fails++;
    }
}

static void expect_int(const char *name, int got, int want)
{
    if (got != want) {
        printf("FAIL %s: got %d want %d\n", name, got, want);
        fails++;
    }
}

static void expect_near(const char *name, double got, double want, double tol)
{
    if (fabs(got - want) > tol) {
        printf("FAIL %s: got %.6f want %.6f\n", name, got, want);
        fails++;
    }
}

int main(void)
{
    expect_int("25km", radar_query_radius_nm(25), 14);
    expect_int("200km", radar_query_radius_nm(200), 108);
    expect_int("50km", radar_query_radius_nm(50), 27);
    expect_int("5km", radar_query_radius_nm(5), 3);
    expect_int("10km", radar_query_radius_nm(10), 6);
    expect_int("100nm", radar_query_radius_nm(100 * 1.852), 100);
    expect_int("zoom steps", RADAR_RANGE_STEPS, 4);
    expect_int("zoom0", radar_range_nm_step(0), 10);
    expect_int("zoom2", radar_range_nm_step(2), 50);
    expect_int("zoom3", radar_range_nm_step(3), 100);
    expect_int("fetch", RADAR_FETCH_NM, 100);
    expect_int("cap", radar_query_radius_nm(500), 250);

    char label[8];
    radar_ring_label(25, 1, label, sizeof(label));
    expect_str("25/3", label, "8");
    radar_ring_label(25, 2, label, sizeof(label));
    expect_str("50/3", label, "17");
    radar_ring_label(25, 3, label, sizeof(label));
    expect_str("25", label, "25");
    radar_ring_label(5, 1, label, sizeof(label));
    expect_str("5a", label, "1.7");
    radar_ring_label(5, 2, label, sizeof(label));
    expect_str("5b", label, "3.3");
    radar_ring_label(5, 3, label, sizeof(label));
    expect_str("5c", label, "5");
    radar_ring_label(10, 1, label, sizeof(label));
    expect_str("10a", label, "3.3");
    radar_ring_label(10, 2, label, sizeof(label));
    expect_str("10b", label, "6.7");
    radar_ring_label(10, 3, label, sizeof(label));
    expect_str("10c", label, "10");

    int x = 0;
    int y = 0;
    bool inside = false;
    /* 100 km due north on a 200 km range is half of RADAR_PLOT_R. */
    radar_project(100.0 / 110.57, 0.0, 0.0, 0.0, 200.0, &x, &y, &inside);
    expect_int("north x", x, 233);
    expect_int("north y", y, 233 - RADAR_PLOT_R / 2);
    expect_int("inside", inside, 1);

    double lat = 0;
    double lon = 0;
    radar_dead_reckon(0, 0, 360, 90, 10, &lat, &lon);
    expect_near("dr lat", lat, 0, 1e-6);
    expect_near("dr lon", lon, 1.852 / 111.32, 1e-4);

    const char *json =
        "{\"ac\":[{\"hex\":\"c030dc\",\"flight\":\"CFSNB   \",\"r\":\"C-FSNB\",\"t\":\"C172\","
        "\"alt_baro\":5500,\"gs\":130.9,\"track\":108.7,\"lat\":52.274392,\"lon\":-114.125898,"
        "\"seen_pos\":0.5,\"squawk\":\"1200\",\"baro_rate\":640},"
        "{\"hex\":\"abc123\",\"flight\":\"EMERG\",\"lat\":52.03,\"lon\":-113.95,\"alt_baro\":\"ground\","
        "\"squawk\":\"7700\",\"seen_pos\":1},"
        "{\"hex\":\"oldold\",\"lat\":52.1,\"lon\":-114.0,\"seen_pos\":45,\"gs\":10,\"track\":0}],"
        "\"total\":3}";
    adsb_ac_t ac[8];
    bool found = false;
    int n = adsb_parse(json, strlen(json), 52.03, -113.95, ac, 8, &found);
    expect_int("found", found, 1);
    expect_int("kept", n, 2);
    int emerg = -1;
    int cessna = -1;
    for (int i = 0; i < n; i++) {
        if (strcmp(ac[i].hex, "abc123") == 0) {
            emerg = i;
        }
        if (strcmp(ac[i].hex, "c030dc") == 0) {
            cessna = i;
        }
    }
    expect_int("emerg idx", emerg >= 0, 1);
    expect_int("cessna idx", cessna >= 0, 1);
    if (cessna >= 0) {
        expect_str("call", ac[cessna].callsign, "CFSNB");
        expect_str("type", ac[cessna].type, "C172");
        expect_str("reg", ac[cessna].reg, "C-FSNB");
        expect_int("alt", ac[cessna].alt_ft, 5500);
        expect_int("rate", ac[cessna].has_rate, 1);
    }
    if (emerg >= 0) {
        expect_int("ground", ac[emerg].on_ground, 1);
        expect_int("squawk", ac[emerg].emergency, 1);
    }

    const char *empty = "{\"ac\":[],\"total\":0}";
    found = false;
    n = adsb_parse(empty, strlen(empty), 0, 0, ac, 8, &found);
    expect_int("empty found", found, 1);
    expect_int("empty n", n, 0);
    found = true;
    n = adsb_parse("not json", 8, 0, 0, ac, 8, &found);
    expect_int("bad found", found, 0);

    if (fails) {
        printf("%d failed\n", fails);
        return 1;
    }
    printf("ok\n");
    return 0;
}
