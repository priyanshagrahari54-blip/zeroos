#ifndef ZEROOS_AUDIO_PROBE_CORE_H
#define ZEROOS_AUDIO_PROBE_CORE_H

#include "types.h"

/*
 * Pure arithmetic for the AC97 guest playback measurement
 * (ZEROOS_TEST_AUDIO_PROBE in kernel/audio_ac97.c).
 *
 * The probe programs stereo 48 kHz buffers into the AC97 playback DMA
 * engine, times how long the device takes to consume their samples
 * with the 100 Hz PIT tick, and grades the implied samples/second
 * against the nominal clock. The grading maths lives here so it is
 * host-testable; no state and no I/O.
 */

/* Nominal PCM front-DAC rate the probe programs into the codec. */
#define AUDIO_PROBE_NOMINAL_RATE 48000U

/* A measured rate within this many permille of nominal passes. The
 * guest PIT and QEMU's audio timers both run on the virtual clock, so
 * a working device lands within a few permille; 200 permille (20%) is
 * a generous bound that still catches an unpaced or stalled engine. */
#define AUDIO_PROBE_MAX_ERROR_PERMILLE 200

/* Implied samples/second for `samples` consumed over `ticks` PIT
 * ticks at 100 Hz. Returns 0 when no time elapsed (cannot be
 * measured). Buffer-descriptor lengths count 16-bit samples, and the
 * device paces consumption in samples at the programmed DAC rate,
 * so samples/second is the unit graded against nominal. */
uint32_t audio_probe_measured_rate(uint32_t samples, uint32_t ticks);

/* Signed rate error in permille: (measured-nominal)*1000/nominal. */
int32_t audio_probe_error_permille(uint32_t measured, uint32_t nominal);

/* 1 when |error| is within AUDIO_PROBE_MAX_ERROR_PERMILLE. */
int audio_probe_rate_passes(uint32_t measured, uint32_t nominal);

/* AC97 buffer-descriptor control/length word for one buffer holding
 * `samples` interleaved int16 samples (stereo frame = 2 samples):
 * bits 15:0 are the sample count, IOC/BUP left clear (polled driver,
 * no completion interrupt). Returns 0 for an out-of-range count. */
uint32_t audio_probe_bd_ctl(uint32_t samples);

#endif
