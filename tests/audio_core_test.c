#include <assert.h>
#include <stdio.h>
#include "../kernel/audio_core.h"
int main(void){
    int16_t store[4],in[]={1,2,3,4,5},out[6]={0};
    struct audio_ring r;
    assert(audio_ring_init(&r,store,4)==0);
    assert(audio_ring_write(&r,in,5)==4&&r.overruns==1);
    assert(audio_ring_read(&r,out,6)==4&&r.underruns==1);
    assert(out[0]==1&&out[3]==4&&r.used==0);

    /* ZeroSpatial 3D Surround DSP test (honest open spatializer, zero FP). */
    struct zspatial_ctx sp;
    zspatial_init(&sp, ZSPATIAL_CINEMA_3D);
    int16_t pcm[64];
    for (int i = 0; i < 32; ++i) { pcm[i*2] = 12000; pcm[i*2+1] = 2000; }
    assert(zspatial_process_stereo(&sp, pcm, 32U) == 0);
    assert(sp.frames_processed == 32ULL);
    /* Widening must increase stereo separation (L - R). */
    assert((pcm[0] - pcm[1]) > 10000);

    /* Equalizer APO / Peace-style 3-band EQ + zero-clipping loudness maximizer. */
    struct zeq_ctx eq;
    zeq_init_preset(&eq, ZEQ_LOUDNESS_MAX);
    int16_t spk[16];
    for (int i = 0; i < 8; ++i) { spk[i * 2] = 6000; spk[i * 2 + 1] = 6000; }
    assert(zeq_process_stereo(&eq, spk, 8U) == 0);
    assert(spk[0] > 6000); /* safe preamp loudness boost applied */
    for (int i = 0; i < 8; ++i) { spk[i * 2] = 28000; spk[i * 2 + 1] = -28000; }
    assert(zeq_process_stereo(&eq, spk, 8U) == 0);
    assert(eq.clips_limited > 0U); /* brickwall soft limiter caught hot peak */

    /* Conexant CX20585 Microphone DSP: DC-block + noise gate + AGC + mute. */
    struct zmic_ctx mic;
    zmic_init(&mic, 6U);
    int16_t hiss[16];
    for (int i = 0; i < 16; ++i) hiss[i] = 40; /* low-level fan hiss + DC */
    assert(zmic_process_mono(&mic, hiss, 16U) == 0);
    assert(mic.gate_active == 1U && mic.level_pct == 0U && hiss[15] == 0);
    int16_t voice[16];
    for (int i = 0; i < 16; ++i) voice[i] = (i & 1) ? 4000 : -4000;
    assert(zmic_process_mono(&mic, voice, 16U) == 0);
    assert(mic.gate_active == 0U && mic.level_pct > 10U);
    mic.muted = 1U;
    assert(zmic_process_mono(&mic, voice, 16U) == 0 && voice[0] == 0 && mic.level_pct == 0U);

    /* Stage D1: per-app multi-stream stereo mixer + Q16 44.1 -> 48 kHz resampler. */
    int16_t s_a[8] = { 10000, -10000, 30000, -30000, 0, 0, 2000, -2000 };
    int16_t s_b[8] = { 10000, -10000, 20000, -20000, 4000, -4000, 2000, -2000 };
    int16_t mix_out[8];
    struct zaudio_stream_in ins[2] = {
        { s_a, 256U, 0U, 0U },
        { s_b, 256U, 0U, 0U }
    };
    assert(zaudio_mix_streams(ins, 2U, mix_out, 4U) == 0);
    assert(mix_out[0] == 20000 && mix_out[1] == -20000);
    assert(mix_out[2] == 32767 && mix_out[3] == -32768); /* saturating clamp */

    int16_t res_in[441 * 2];
    int16_t res_out[512 * 2];
    for (int i = 0; i < 441; ++i) {
        res_in[i * 2] = (int16_t)(i * 20);
        res_in[i * 2 + 1] = (int16_t)(-i * 20);
    }
    int out_fr = zaudio_resample_stereo_q16(res_in, 441U, 44100U, res_out, 512U, 48000U);
    assert(out_fr >= 478 && out_fr <= 482); /* 441 * 48000 / 44100 = 480 frames */
    assert(res_out[0] == 0 && res_out[1] == 0);

    puts("audio-core-test: PASS");
    return 0;
}
