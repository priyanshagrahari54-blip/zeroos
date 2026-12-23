#ifndef ZEROOS_AUDIO_AC97_H
#define ZEROOS_AUDIO_AC97_H

/*
 * AC97 (Intel 82801AA, PCI 8086:2415) playback measurement probe.
 *
 * The implementation in audio_ac97.c is compiled only under
 * ZEROOS_TEST_AUDIO_PROBE (the `make iso-audio-probe` gate image). It
 * attaches to the QEMU AC97 device, programs stereo 48 kHz buffers
 * into the playback DMA engine and times consumption against the PIT
 * tick, grading the implied rate with audio_probe_core. Production
 * builds carry no audio device driver and make no audio claim beyond
 * the host-tested bounded ring in audio_core.
 *
 * Idempotent: starts the probe task at most once.
 */
void audio_probe_start(void);

#endif
