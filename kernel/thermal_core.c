/*
 * Pure thermal-zone policy. See thermal_core.h for the contract.
 */
#include "thermal_core.h"

int thermal_zone_init(struct zeroos_thermal_zone *zone, int32_t warn_mc,
                      int32_t crit_mc) {
    if (!zone || crit_mc <= warn_mc)
        return -1;
    zone->warn_mc = warn_mc;
    zone->crit_mc = crit_mc;
    zone->temp_mc = 0;
    zone->state = ZEROOS_THERMAL_NORMAL;
    zone->valid = 1;
    return 0;
}

int thermal_zone_update(struct zeroos_thermal_zone *zone, int sample_valid,
                        int32_t temp_mc) {
    if (!zone || !zone->valid)
        return -1;
    if (!sample_valid) {
        zone->state = ZEROOS_THERMAL_CRITICAL;
        return (int)zone->state;
    }
    zone->temp_mc = temp_mc;
    if (temp_mc >= zone->crit_mc)
        zone->state = ZEROOS_THERMAL_CRITICAL;
    else if (temp_mc >= zone->warn_mc)
        zone->state = ZEROOS_THERMAL_WARNING;
    else
        zone->state = ZEROOS_THERMAL_NORMAL;
    return (int)zone->state;
}

int thermal_dts_decode(uint32_t thermal_status, uint32_t cpuid6_eax,
                       int32_t *temp_mc) {
    uint32_t readout;

    if (!temp_mc)
        return -1;
    if (!(cpuid6_eax & 1U))
        return -1;
    if (!(thermal_status & (1U << 31)))
        return -1;
    readout = (thermal_status >> 16) & 0x7FU;
    if (readout == 0U)
        return -1;
    *temp_mc = (int32_t)(100U - readout) * 1000;
    return 0;
}
