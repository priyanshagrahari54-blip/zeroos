/*
 * Host checks for the pure thermal-zone policy (kernel/thermal_core.c):
 * threshold coherence, state transitions at the warn/critical edges,
 * and the fail-safe rule that an invalid sample forces CRITICAL.
 */
#include <assert.h>
#include <stdio.h>

#include "../kernel/thermal_core.h"

static int checks;

#define CHECK(cond) do { ++checks; assert(cond); } while (0)

int main(void) {
    struct zeroos_thermal_zone zone;

    /* Incoherent thresholds and a null zone are rejected. */
    CHECK(thermal_zone_init(0, 70000, 90000) == -1);
    CHECK(thermal_zone_init(&zone, 90000, 90000) == -1);
    CHECK(thermal_zone_init(&zone, 95000, 90000) == -1);
    CHECK(thermal_zone_init(&zone, 70000, 90000) == 0);
    CHECK(zone.state == ZEROOS_THERMAL_NORMAL);
    CHECK(zone.valid == 1);

    /* Update before init / on a null zone fails closed with -1. */
    {
        struct zeroos_thermal_zone raw = {0};
        CHECK(thermal_zone_update(&raw, 1, 50000) == -1);
    }
    CHECK(thermal_zone_update(0, 1, 50000) == -1);

    /* Normal band, including just below the warning threshold. */
    CHECK(thermal_zone_update(&zone, 1, 25000) == ZEROOS_THERMAL_NORMAL);
    CHECK(zone.temp_mc == 25000);
    CHECK(thermal_zone_update(&zone, 1, 69999) == ZEROOS_THERMAL_NORMAL);

    /* Warning band: at warn_mc up to (not including) crit_mc. */
    CHECK(thermal_zone_update(&zone, 1, 70000) == ZEROOS_THERMAL_WARNING);
    CHECK(zone.state == ZEROOS_THERMAL_WARNING);
    CHECK(thermal_zone_update(&zone, 1, 89999) == ZEROOS_THERMAL_WARNING);

    /* Critical band: at crit_mc and above. */
    CHECK(thermal_zone_update(&zone, 1, 90000) == ZEROOS_THERMAL_CRITICAL);
    CHECK(zone.state == ZEROOS_THERMAL_CRITICAL);
    CHECK(thermal_zone_update(&zone, 1, 120000) == ZEROOS_THERMAL_CRITICAL);

    /* Recovery: a cool valid sample returns the zone to NORMAL. */
    CHECK(thermal_zone_update(&zone, 1, 40000) == ZEROOS_THERMAL_NORMAL);

    /* Fail-safe: an invalid sample forces CRITICAL and does not
     * overwrite the last good temperature. */
    CHECK(thermal_zone_update(&zone, 0, 0) == ZEROOS_THERMAL_CRITICAL);
    CHECK(zone.temp_mc == 40000);
    CHECK(zone.state == ZEROOS_THERMAL_CRITICAL);

    /* DTS decode: sensor-present + valid status, readout 55 -> 45 C. */
    {
        int32_t mc = -1;
        uint32_t status = (1U << 31) | (55U << 16);

        CHECK(thermal_dts_decode(status, 1U, &mc) == 0);
        CHECK(mc == 45000);
        /* No sensor reported. */
        CHECK(thermal_dts_decode(status, 0U, &mc) == -1);
        /* Reading not valid (bit 31 clear). */
        CHECK(thermal_dts_decode(55U << 16, 1U, &mc) == -1);
        /* Zero readout is ambiguous (at/above TjMax): refused. */
        CHECK(thermal_dts_decode(1U << 31, 1U, &mc) == -1);
        /* Null output rejected. */
        CHECK(thermal_dts_decode(status, 1U, 0) == -1);
        /* Hot die: readout 5 -> 95 C, inside the critical band. */
        CHECK(thermal_dts_decode((1U << 31) | (5U << 16), 1U, &mc) == 0);
        CHECK(mc == 95000);
    }

    printf("thermal-core-test: %d checks passed\n", checks);
    return 0;
}
