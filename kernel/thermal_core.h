#ifndef ZEROOS_THERMAL_CORE_H
#define ZEROOS_THERMAL_CORE_H

#include "types.h"

/*
 * Pure thermal-zone policy core (Stage 4).
 *
 * A zone carries warn/critical thresholds in millicelsius and a
 * three-state policy result: NORMAL, WARNING, CRITICAL. The core is
 * deliberately only policy: it consumes temperature samples and
 * reports the state the system should act on. Sensor drivers and the
 * shutdown response live outside (kernel/thermal.c owns the zone0
 * instance; no sensor driver feeds it in production yet, so the
 * production state stays NORMAL until a driver or the test-only
 * fault injection calls thermal_zone_update).
 *
 * Fail-safe contract: an invalid/absent sample is treated as
 * CRITICAL. A zone that cannot prove it is cool must not be trusted
 * to be cool; the caller decides the response (throttle, logging,
 * controlled shutdown).
 */

enum zeroos_thermal_state {
    ZEROOS_THERMAL_NORMAL = 0,
    ZEROOS_THERMAL_WARNING = 1,
    ZEROOS_THERMAL_CRITICAL = 2
};

struct zeroos_thermal_zone {
    int32_t warn_mc;
    int32_t crit_mc;
    int32_t temp_mc;
    enum zeroos_thermal_state state;
    uint8_t valid;
};

/* Configure a zone. Requires crit_mc > warn_mc. Returns 0 on success,
 * -1 on a null zone or an incoherent threshold pair. The zone starts
 * in NORMAL at 0 mC. */
int thermal_zone_init(struct zeroos_thermal_zone *zone, int32_t warn_mc,
                      int32_t crit_mc);

/* Feed one sample. sample_valid == 0 means the reading could not be
 * taken and forces CRITICAL (temp_mc is left unchanged). A valid
 * sample at or above crit_mc is CRITICAL, at or above warn_mc is
 * WARNING, otherwise NORMAL. Returns the resulting state, or -1 when
 * the zone is null or was never initialised (fail-closed: callers
 * must treat -1 as CRITICAL). */
int thermal_zone_update(struct zeroos_thermal_zone *zone, int sample_valid,
                        int32_t temp_mc);

/* Decode one Intel digital thermal sensor (DTS) sample into
 * milli-degrees C. thermal_status is IA32_THERMAL_STATUS (MSR 0x19C):
 * bit 31 = reading valid, bits 22:16 = digital readout = degrees
 * below TjMax. cpuid6_eax is CPUID leaf 6 EAX (bit 0 = digital
 * temperature sensor present). TjMax is assumed to be 100 C, the
 * common Intel desktop/mobile value; parts with a different TjMax
 * (some HEDT/mobile SKUs) shift absolute readings by the difference,
 * which the 70/90 C zone thresholds tolerate. Returns 0 on success
 * and -1 when the sensor is absent, the reading is invalid, the
 * readout is zero (die at/above TjMax — ambiguous), or temp_mc is
 * null. Pure: host-testable. */
int thermal_dts_decode(uint32_t thermal_status, uint32_t cpuid6_eax,
                       int32_t *temp_mc);

#endif
