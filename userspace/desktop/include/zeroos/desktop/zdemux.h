/* zdemux - fixed-capacity MP4 (ISO-BMFF) + WebM (Matroska) demuxer.
 * Zero-copy sample access: the caller owns the file buffer.  Decode order
 * preserved per track; timestamps converted to microseconds. */
#ifndef ZEROOS_DESKTOP_ZDEMUX_H
#define ZEROOS_DESKTOP_ZDEMUX_H

#include <zeroos/desktop/common.h>

enum zdm_codec {
    ZDM_CODEC_UNKNOWN = 0,
    ZDM_CODEC_H264,   /* avc1/avcC */
    ZDM_CODEC_AAC,    /* mp4a/esds, A_AAC */
    ZDM_CODEC_VP8,    /* V_VP8 */
    ZDM_CODEC_VP9,    /* vp09/vpcC, V_VP9 */
    ZDM_CODEC_OPUS,   /* Opus/dOps, A_OPUS */
    ZDM_CODEC_AV1     /* av01/av1C, V_AV1 */
};

enum zdm_kind {
    ZDM_KIND_VIDEO = 0,
    ZDM_KIND_AUDIO = 1
};

#define ZDM_MAX_TRACKS   4
#define ZDM_MAX_SAMPLES  4096
#define ZDM_MAX_PRIVATE  1024

struct zdm_sample {
    uint32_t offset;   /* byte offset of the sample payload in the file */
    uint32_t size;
    uint64_t pts_us;
    uint64_t dts_us;
    uint32_t dur_us;
    uint8_t keyframe;
    uint8_t track;    /* index into struct zdm::tracks */
};

struct zdm_track {
    uint8_t kind;
    uint8_t codec;
    uint16_t width, height;
    uint32_t timescale;
    uint32_t sample_rate;
    uint16_t channels;
    uint8_t codec_private[ZDM_MAX_PRIVATE]; /* avcC / esds / vpcC / dOps */
    uint16_t private_len;
    uint32_t first_sample; /* index into struct zdm::samples */
    uint32_t nsamples;
    uint64_t default_dur_us; /* WebM DefaultDuration */
};

struct zdm {
    const uint8_t *data;
    uint32_t len;
    struct zdm_track tracks[ZDM_MAX_TRACKS];
    uint32_t ntracks;
    struct zdm_sample samples[ZDM_MAX_SAMPLES];
    uint32_t nsamples;
    uint8_t container; /* 0 = mp4, 1 = webm */
};

/* Parse.  0 / -ZD_EINVAL / -ZD_ENOSPC (capacity) / -ZD_ENOENT. */
int zdm_open_mp4(struct zdm *d, const uint8_t *buf, uint32_t len);
int zdm_open_webm(struct zdm *d, const uint8_t *buf, uint32_t len);
int zdm_open(struct zdm *d, const uint8_t *buf, uint32_t len); /* sniff */

/* Zero-copy access to a sample's payload bytes.  0 / -ZD_EINVAL. */
int zdm_read(const struct zdm *d, uint32_t sample_idx,
             const uint8_t **ptr, uint32_t *size);

#endif /* ZEROOS_DESKTOP_ZDEMUX_H */
