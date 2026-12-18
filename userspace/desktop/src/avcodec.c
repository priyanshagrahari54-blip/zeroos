/* Media decode path — see avcodec.h for the contract. */
#include <zeroos/desktop/avcodec.h>

/* --- WAV gate --------------------------------------------------------- */

static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int tag_is(const uint8_t *p, const char *tag) {
    return p[0] == (uint8_t)tag[0] && p[1] == (uint8_t)tag[1] &&
           p[2] == (uint8_t)tag[2] && p[3] == (uint8_t)tag[3];
}

int zd_wav_parse(const uint8_t *hdr, uint32_t len, struct zd_wav_fmt *out) {
    uint32_t pos = 12; /* after RIFF....WAVE */
    int have_fmt = 0;
    struct zd_wav_fmt fmt;

    if (!hdr || !out || len < 12)
        return -22;
    if (!tag_is(hdr, "RIFF") || !tag_is(hdr + 8, "WAVE"))
        return -22;
    if ((uint64_t)rd32(hdr + 4) + 8 > 0xFFFFFFFFULL)
        return -22; /* RIFF size overflow vs 32-bit stream */

    while (pos + 8 <= len) {
        const uint8_t *ch = hdr + pos;
        uint32_t size = rd32(ch + 4);
        uint64_t body = (uint64_t)pos + 8 + size;

        if (body > len)
            return -22; /* chunk runs past the buffer */
        if (tag_is(ch, "fmt ")) {
            if (size < 16)
                return -22;
            fmt.format = rd16(ch + 8);
            fmt.channels = rd16(ch + 10);
            fmt.sample_rate = rd32(ch + 12);
            fmt.bits_per_sample = rd16(ch + 22);
            fmt.data_bytes = 0;
            fmt.frame_count = 0;
            if (fmt.channels < 1 || fmt.channels > 2 ||
                fmt.sample_rate < 8000 || fmt.sample_rate > 192000)
                return -75;
            if (fmt.format == ZD_WAV_FORMAT_PCM) {
                if (fmt.bits_per_sample != 16 || fmt.channels > 2)
                    return -75;
            } else if (fmt.format == ZD_WAV_FORMAT_IMA_ADPCM) {
                /* mono blocks only in this build */
                if (fmt.bits_per_sample != 4 || fmt.channels != 1)
                    return -75;
            } else {
                return -75; /* unknown codec never reaches a decoder */
            }
            have_fmt = 1;
        } else if (tag_is(ch, "data")) {
            if (!have_fmt)
                return -22; /* data before fmt: malformed */
            fmt.data_bytes = size;
            if (fmt.format == ZD_WAV_FORMAT_PCM) {
                uint32_t frame_bytes = (uint32_t)fmt.channels * 2u;
                if (frame_bytes == 0 || size % frame_bytes)
                    return -22; /* partial final frame */
                fmt.frame_count = size / frame_bytes;
            } else {
                uint32_t block_align = size; /* single-block shortcut */
                (void)block_align;
                /* frame_count filled by the caller's block math; keep
                 * the byte count authoritative here. */
                fmt.frame_count = 0;
            }
            *out = fmt;
            return 0;
        }
        /* odd-sized chunks are word-padded per RIFF */
        pos = (uint32_t)(body + (size & 1u));
    }
    return -22; /* no data chunk */
}

/* --- IMA ADPCM -------------------------------------------------------- */

static const int16_t step_table[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37,
    41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173,
    190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598,
    658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878,
    2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
    5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};

static const int8_t index_table[16] = {
    -1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8
};

static int16_t clamp16(int32_t v) {
    if (v > 32767)
        return 32767;
    if (v < -32768)
        return -32768;
    return (int16_t)v;
}

void zd_adpcm_init(struct zd_adpcm_state *st, int32_t predictor,
                   int32_t step_index) {
    if (!st)
        return;
    st->predictor = clamp16(predictor);
    st->step_index = step_index < 0 ? 0
                                    : (step_index > 88 ? 88 : step_index);
    st->samples_out = 0;
}

int32_t zd_adpcm_decode_block(struct zd_adpcm_state *st,
                              const uint8_t *in, uint32_t in_len,
                              int16_t *out, uint32_t out_cap) {
    uint32_t need, i, o = 0;

    if (!st || !in || !out)
        return -22;
    if (in_len < ZD_ADPCM_HEADER_BYTES)
        return -22;
    if (in[3] != 0)
        return -22; /* reserved byte must be zero (malformed block) */
    need = (in_len - ZD_ADPCM_HEADER_BYTES) * 2u + 1u;
    if (out_cap < need)
        return -22; /* refuse a short buffer, never overflow */

    st->predictor = (int32_t)(int16_t)((uint16_t)in[0] |
                                       ((uint16_t)in[1] << 8));
    st->step_index = in[2];
    if (st->step_index > 88)
        return -22; /* index out of range: malformed header */
    out[o++] = (int16_t)st->predictor;

    for (i = ZD_ADPCM_HEADER_BYTES; i < in_len; ++i) {
        uint32_t half;

        for (half = 0; half < 2; ++half) {
            uint32_t nib = half ? ((uint32_t)in[i] >> 4)
                                : ((uint32_t)in[i] & 0x0Fu);
            int32_t step = step_table[st->step_index];
            int32_t diff = step >> 3;

            if (nib & 1u)
                diff += step >> 2;
            if (nib & 2u)
                diff += step >> 1;
            if (nib & 4u)
                diff += step;
            if (nib & 8u)
                st->predictor -= diff;
            else
                st->predictor += diff;
            st->predictor = clamp16(st->predictor);
            st->step_index += index_table[nib];
            if (st->step_index < 0)
                st->step_index = 0;
            else if (st->step_index > 88)
                st->step_index = 88;
            out[o++] = (int16_t)st->predictor;
        }
    }
    st->samples_out += o;
    return (int32_t)o;
}

/* --- A/V sync --------------------------------------------------------- */

void zd_av_init(struct zd_av_sync *av, uint32_t frame_duration_ms,
                uint32_t lateness_drop_ms, uint32_t early_window_ms) {
    uint32_t i;

    if (!av)
        return;
    for (i = 0; i < sizeof(*av); ++i)
        ((uint8_t *)av)[i] = 0;
    av->frame_duration_ms =
        frame_duration_ms ? frame_duration_ms : 16;
    av->lateness_drop_ms = lateness_drop_ms;
    av->early_window_ms = early_window_ms;
}

enum zd_av_decision zd_av_schedule(struct zd_av_sync *av, uint64_t pts_ms) {
    int64_t delta;

    if (!av)
        return ZD_AV_DROP;
    delta = (int64_t)pts_ms - (int64_t)av->audio_clock_ms;
    if (av->stalled) {
        av->stats.waits++; /* clock frozen: nothing may drop yet */
        return ZD_AV_WAIT;
    }
    if (delta > (int64_t)av->early_window_ms) {
        av->stats.waits++;
        return ZD_AV_WAIT;
    }
    if (delta < -(int64_t)av->lateness_drop_ms) {
        av->stats.drops++;
        return ZD_AV_DROP;
    }
    av->stats.renders++;
    return ZD_AV_RENDER;
}

void zd_av_audio_underrun(struct zd_av_sync *av) {
    if (!av)
        return;
    av->stats.underruns++;
    av->stalled = 1;
}

void zd_av_audio_ready(struct zd_av_sync *av) {
    if (av)
        av->stalled = 0;
}

int zd_av_advance(struct zd_av_sync *av, uint64_t ms) {
    if (!av || av->stalled)
        return 0;
    av->audio_clock_ms += ms;
    return 1;
}
