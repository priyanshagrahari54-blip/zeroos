/* Media decode path for Stage 7: real format parsing and decode, plus
 * the A/V sync clock the player drives frames with.
 *
 *  - zd_wav_parse: strict RIFF/WAVE header gate (PCM16 and the ZEROOS
 *    IMA-ADPCM block format); malformed headers never reach a decoder.
 *  - zd_adpcm_*: IMA/Intel ADPCM block decode with the reference step
 *    and index tables; predictor/index are clamped every step.
 *  - zd_av_*: audio-mastered sync clock — schedule each video frame
 *    against the audio clock and decide WAIT / RENDER / DROP, with
 *    underrun accounting when the audio device runs dry.
 *
 * Fixed capacity, zero heap, deterministic, host-tested vectors. */
#ifndef ZEROOS_DESKTOP_AVCODEC_H
#define ZEROOS_DESKTOP_AVCODEC_H

#include <stdint.h>

/* --- WAV container gate ---------------------------------------------- */

#define ZD_WAV_FORMAT_PCM 1u
#define ZD_WAV_FORMAT_IMA_ADPCM 0x11u

struct zd_wav_fmt {
    uint16_t format;          /* ZD_WAV_FORMAT_* */
    uint16_t channels;        /* 1..2 */
    uint32_t sample_rate;     /* 8000..192000 */
    uint16_t bits_per_sample; /* 16 (PCM) or 4 (IMA-ADPCM) */
    uint32_t data_bytes;      /* payload length */
    uint32_t frame_count;     /* sample frames in the payload */
};

/* Validate a RIFF/WAVE header prefix (fmt + data chunks, little-endian,
 * chunk sizes bounds-checked against `len`).  Returns 0, -22 bad args /
 * malformed layout, -75 unsupported format/parameters. */
int zd_wav_parse(const uint8_t *hdr, uint32_t len, struct zd_wav_fmt *out);

/* --- IMA ADPCM block decode ------------------------------------------ */

/* ZEROOS IMA block layout (mono): int16 predictor (LE), uint8 step
 * index, uint8 reserved, then packed nibbles low-first — one output
 * sample per nibble after the header's predictor sample. */
#define ZD_ADPCM_HEADER_BYTES 4u

struct zd_adpcm_state {
    int32_t predictor;
    int32_t step_index;
    uint32_t samples_out;
};

void zd_adpcm_init(struct zd_adpcm_state *st, int32_t predictor,
                   int32_t step_index);

/* Decode one block: reads in_len bytes (>= 4), writes up to out_cap
 * int16 samples.  Returns samples written, or -22 on bad args /
 * reserved byte set / out_cap too small / step index out of range.
 * Every step clamps predictor to int16 and index to [0, 88]. */
int32_t zd_adpcm_decode_block(struct zd_adpcm_state *st,
                              const uint8_t *in, uint32_t in_len,
                              int16_t *out, uint32_t out_cap);

/* --- A/V sync clock --------------------------------------------------- */

enum zd_av_decision {
    ZD_AV_WAIT = 0,   /* frame is early: wait for the audio clock */
    ZD_AV_RENDER = 1, /* on time (or within the lateness window) */
    ZD_AV_DROP = 2    /* too late to present: drop, count it */
};

struct zd_av_sync {
    uint64_t audio_clock_ms;   /* master clock position */
    uint8_t stalled;           /* audio underrun: clock frozen */
    uint32_t frame_duration_ms;/* video frame duration */
    uint32_t lateness_drop_ms; /* beyond this late -> DROP */
    uint32_t early_window_ms;  /* earlier than this -> WAIT */
    struct {
        uint32_t renders;
        uint32_t waits;
        uint32_t drops;
        uint32_t underruns;
    } stats;
};

void zd_av_init(struct zd_av_sync *av, uint32_t frame_duration_ms,
                uint32_t lateness_drop_ms, uint32_t early_window_ms);

/* Decide the fate of a frame with presentation timestamp pts_ms.
 * Audio underruns freeze the clock (the device stalled), so a stalled
 * clock never manufactures drops by itself. */
enum zd_av_decision zd_av_schedule(struct zd_av_sync *av, uint64_t pts_ms);

/* The audio device ran dry: count it and stall the clock.  While
 * stalled, zd_av_advance is a no-op and schedule keeps returning WAIT,
 * so a device stall never manufactures drops by itself. */
void zd_av_audio_underrun(struct zd_av_sync *av);

/* The device refilled: release the stall. */
void zd_av_audio_ready(struct zd_av_sync *av);

/* Advance the master clock (audio callback drained `ms`).  Returns 1
 * when the clock moved, 0 while stalled. */
int zd_av_advance(struct zd_av_sync *av, uint64_t ms);

#endif
