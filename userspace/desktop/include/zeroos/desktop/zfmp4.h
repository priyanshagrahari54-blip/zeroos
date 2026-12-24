/* zfmp4.h — fragmented MP4 (fMP4) demuxer for MSE playback.
 *
 * Parses the ISO-BMFF box structure of fragmented MP4 streams: ftyp, moov
 * (mvhd + trak/mdia/hdlr + stsd codec entries), and the moof/mdat fragment
 * pairs.  This is the demux layer the MediaSource pipeline feeds: the
 * browser accumulates appended fMP4 segments and DirectShow plays the
 * assembled file.
 */
#ifndef ZEROOS_DESKTOP_ZFMP4_H
#define ZEROOS_DESKTOP_ZFMP4_H

#include <stdint.h>

struct zfmp4_info {
    uint8_t valid;
    uint8_t has_ftyp, has_moov;
    uint8_t has_video, has_audio;
    char video_codec[24]; /* e.g. "avc1.42E01E" (fourcc + profile) */
    char audio_codec[24]; /* e.g. "mp4a.40.2" */
    uint32_t timescale;   /* mvhd timescale */
    uint32_t duration_ms; /* mvhd duration (fragmented: often 0) */
    uint32_t fragments;   /* moof+mdat pairs seen */
    uint32_t bytes;
};

/* 1 when the buffer starts with a plausible ISO-BMFF box (size + fourcc). */
int zfmp4_sniff(const uint8_t *d, uint32_t len);

/* Parse structure; fills `info` and returns 0 when a valid moov or at
 * least one fragment pair was found.  <0 = not fMP4 / malformed. */
int zfmp4_probe(const uint8_t *d, uint32_t len, struct zfmp4_info *info);

#endif
