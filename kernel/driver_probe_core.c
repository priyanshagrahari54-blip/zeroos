/*
 * Pure verdict helpers for the driver isolation probe. See
 * driver_probe_core.h. The PIT tick is 100 Hz (kernel/timer.c PIT_HZ).
 */
#include "driver_probe_core.h"

int driver_probe_heartbeat_stalled(uint64_t last_tick, uint64_t now_tick) {
    if (now_tick < last_tick)
        return 0;
    return (now_tick - last_tick) > DRIVER_PROBE_STALL_TICKS;
}

uint32_t driver_probe_advance(uint32_t start_seq, uint32_t now_seq) {
    return now_seq - start_seq;
}

int driver_probe_witness_ok(uint32_t advanced) {
    return advanced >= DRIVER_PROBE_MIN_WITNESS_ADVANCE;
}

int driver_probe_verdict(int isolated, int restarted, int witness_ok) {
    return (isolated != 0) && (restarted != 0) && (witness_ok != 0);
}
