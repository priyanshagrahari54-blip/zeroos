/*
 * Pure grading maths for the AC97 guest playback measurement. See
 * audio_probe_core.h. The PIT tick is 100 Hz (kernel/timer.c PIT_HZ).
 */
#include "audio_probe_core.h"

uint32_t audio_probe_measured_rate(uint32_t samples, uint32_t ticks) {
    if (!ticks)
        return 0;
    return (uint32_t)(((uint64_t)samples * 100ULL) / ticks);
}

int32_t audio_probe_error_permille(uint32_t measured, uint32_t nominal) {
    int64_t delta;

    if (!nominal)
        return 0;
    delta = (int64_t)measured - (int64_t)nominal;
    return (int32_t)((delta * 1000) / (int64_t)nominal);
}

int audio_probe_rate_passes(uint32_t measured, uint32_t nominal) {
    int32_t error;

    if (!measured || !nominal)
        return 0;
    error = audio_probe_error_permille(measured, nominal);
    if (error < 0)
        error = -error;
    return error <= AUDIO_PROBE_MAX_ERROR_PERMILLE;
}

uint32_t audio_probe_bd_ctl(uint32_t samples) {
    if (!samples || samples > 0xFFFFU)
        return 0;
    return samples;
}
