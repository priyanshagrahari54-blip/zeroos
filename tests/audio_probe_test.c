/*
 * Host checks for the AC97 playback-measurement grading maths
 * (kernel/audio_probe_core.c): rate derivation from PIT ticks, signed
 * permille error, pass/fail grading and buffer-descriptor encoding.
 */
#include <assert.h>
#include <stdio.h>

#include "../kernel/audio_probe_core.h"

static int checks;

#define CHECK(cond) do { ++checks; assert(cond); } while (0)

int main(void) {
    /* Rate derivation at the 100 Hz PIT tick. */
    CHECK(audio_probe_measured_rate(48000U, 100U) == 48000U);
    CHECK(audio_probe_measured_rate(65536U, 137U) == 47836U);
    CHECK(audio_probe_measured_rate(96000U, 100U) == 96000U);
    CHECK(audio_probe_measured_rate(48000U, 0U) == 0U);
    CHECK(audio_probe_measured_rate(0U, 100U) == 0U);

    /* Signed permille error, including truncation toward zero. */
    CHECK(audio_probe_error_permille(48000U, 48000U) == 0);
    CHECK(audio_probe_error_permille(52800U, 48000U) == 100);
    CHECK(audio_probe_error_permille(43200U, 48000U) == -100);
    CHECK(audio_probe_error_permille(47836U, 48000U) == -3);
    CHECK(audio_probe_error_permille(48100U, 48000U) == 2);
    CHECK(audio_probe_error_permille(48000U, 0U) == 0);

    /* Grading: within 200 permille passes, outside fails, zero fails. */
    CHECK(audio_probe_rate_passes(48000U, 48000U) == 1);
    CHECK(audio_probe_rate_passes(57600U, 48000U) == 1); /* +200 exactly */
    CHECK(audio_probe_rate_passes(38400U, 48000U) == 1); /* -200 exactly */
    CHECK(audio_probe_rate_passes(58000U, 48000U) == 0); /* +208 */
    CHECK(audio_probe_rate_passes(38000U, 48000U) == 0); /* -208 */
    CHECK(audio_probe_rate_passes(96000U, 48000U) == 0); /* unpaced */
    CHECK(audio_probe_rate_passes(0U, 48000U) == 0);
    CHECK(audio_probe_rate_passes(48000U, 0U) == 0);

    /* Buffer descriptor: sample count in bits 15:0, IOC/BUP clear. */
    CHECK(audio_probe_bd_ctl(16384U) == 16384U);
    CHECK(audio_probe_bd_ctl(2U) == 2U);
    CHECK(audio_probe_bd_ctl(65535U) == 65535U);
    CHECK(audio_probe_bd_ctl(0U) == 0U);
    CHECK(audio_probe_bd_ctl(65536U) == 0U);
    CHECK((audio_probe_bd_ctl(16384U) & 0xC0000000U) == 0U);

    printf("audio-probe-test: %d checks passed\n", checks);
    return 0;
}
