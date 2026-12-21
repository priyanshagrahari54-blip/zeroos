#ifndef ZEROOS_DESKTOP_ZDEMUX_H
#define ZEROOS_DESKTOP_ZDEMUX_H

/* Container demuxer for the browser (demux only, no decoding).
 *
 * Scope: RIFF/WAVE with PCM (format 1, 8/16/24/32-bit) and IEEE float
 * (format 3, 32/64-bit) samples.  Other containers are reported as
 * ZDM_UNKNOWN; they are not guessed at.  This module does not touch the
 * codec modules (zavc, zaac, zopus, ...).
 *
 * Input is a complete buffer, or a prefix of one: when the data chunk is only
 * partly present the result reports data_complete = 0 and the frames that are
 * whole, so streaming callers can take what has arrived.  Every size field is
 * checked against the buffer before it is used. */

#include <zeroos/desktop/common.h>

#define ZDM_MAX_CHUNKS 64
#define ZDM_MAX_CHANNELS 8
#define ZDM_MAX_RATE 384000u

enum zdm_format {
    ZDM_UNKNOWN = 0,
    ZDM_WAV = 1
};

struct zdm_wav {
    uint16_t format_tag;      /* 1 = PCM, 3 = IEEE float */
    uint16_t channels;
    uint32_t sample_rate;
    uint16_t block_align;     /* bytes per frame */
    uint16_t bits_per_sample;
    const uint8_t *data;      /* first sample byte inside the input buffer */
    uint32_t data_len;        /* bytes of data present (whole frames only) */
    uint32_t frames;          /* data_len / block_align */
    uint8_t data_complete;    /* 1 when the data chunk is fully present */
};

/* Identifies a container from its first bytes.  Needs at least 12 bytes;
 * shorter input returns ZDM_UNKNOWN. */
int zdm_sniff(const uint8_t *buf, uint32_t len);

/* Parses a WAV header and locates the data chunk.  fmt must precede data.
 * Returns 0; -ZD_EAGAIN when the input ends before the fmt chunk is complete
 * or before any data byte is present (retry with more input); -ZD_EINVAL for
 * malformed or unsupported input (bad RIFF/WAVE tags, unsupported format,
 * inconsistent block_align or byte rate, out-of-range channel count or rate,
 * chunk sizes that overflow the buffer before the data chunk). */
int zdm_wav_parse(struct zdm_wav *out, const uint8_t *buf, uint32_t len);

/* Copies frames [first, first+count) into dst (cap bytes).  Returns the number
 * of bytes copied, or -ZD_EINVAL for an out-of-range request or -ZD_EOVERFLOW
 * when dst is too small for the requested frames. */
int zdm_wav_read_frames(const struct zdm_wav *w, uint32_t first, uint32_t count, uint8_t *dst,
                        uint32_t cap);

#endif
