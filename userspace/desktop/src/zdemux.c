#include <zeroos/desktop/zdemux.h>

/* RIFF/WAVE demuxer.  See zdemux.h for scope and return conventions. */

static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint16_t le16(const uint8_t *p) {
    return (uint16_t)(p[0] | (p[1] << 8));
}

static int tag_is(const uint8_t *p, const char *tag) {
    return p[0] == (uint8_t)tag[0] && p[1] == (uint8_t)tag[1] && p[2] == (uint8_t)tag[2] &&
           p[3] == (uint8_t)tag[3];
}

int zdm_sniff(const uint8_t *buf, uint32_t len) {
    if (!buf || len < 12) return ZDM_UNKNOWN;
    if (tag_is(buf, "RIFF") && tag_is(buf + 8, "WAVE")) return ZDM_WAV;
    return ZDM_UNKNOWN;
}

/* Validates the fmt chunk body (at least 16 bytes) and fills the format fields. */
static int parse_fmt(struct zdm_wav *w, const uint8_t *body, uint32_t size) {
    uint16_t tag, channels, bits, align;
    uint32_t rate, byte_rate;
    if (size < 16) return -ZD_EINVAL;
    tag = le16(body);
    channels = le16(body + 2);
    rate = le32(body + 4);
    byte_rate = le32(body + 8);
    align = le16(body + 12);
    bits = le16(body + 14);

    if (tag != 1 && tag != 3) return -ZD_EINVAL; /* extensible and others are not supported */
    if (channels < 1 || channels > ZDM_MAX_CHANNELS) return -ZD_EINVAL;
    if (rate < 1 || rate > ZDM_MAX_RATE) return -ZD_EINVAL;
    if (tag == 1) {
        if (bits != 8 && bits != 16 && bits != 24 && bits != 32) return -ZD_EINVAL;
    } else {
        if (bits != 32 && bits != 64) return -ZD_EINVAL;
    }
    if (align == 0 || align != channels * (bits / 8)) return -ZD_EINVAL;
    if (byte_rate != rate * (uint32_t)align) return -ZD_EINVAL;

    w->format_tag = tag;
    w->channels = channels;
    w->sample_rate = rate;
    w->block_align = align;
    w->bits_per_sample = bits;
    return 0;
}

int zdm_wav_parse(struct zdm_wav *out, const uint8_t *buf, uint32_t len) {
    uint32_t pos = 12, chunks = 0;
    uint8_t have_fmt = 0;
    struct zdm_wav w;
    if (!out || !buf) return -ZD_EINVAL;
    if (len < 12) return -ZD_EAGAIN;
    if (zdm_sniff(buf, len) != ZDM_WAV) return -ZD_EINVAL;
    if (le32(buf + 4) < 4) return -ZD_EINVAL; /* RIFF size counts "WAVE" at least */
    zd_memset(&w, 0, sizeof(w));

    while (chunks < ZDM_MAX_CHUNKS) {
        uint32_t size, next;
        const uint8_t *body;
        if (pos > len || len - pos < 8) return -ZD_EAGAIN;
        size = le32(buf + pos + 4);
        body = buf + pos + 8;
        ++chunks;

        if (tag_is(buf + pos, "data")) {
            uint32_t avail = len - (pos + 8);
            uint32_t present;
            if (!have_fmt) return -ZD_EINVAL; /* data before fmt cannot be interpreted */
            if (size == 0) {
                w.data = body;
                w.data_len = 0;
                w.frames = 0;
                w.data_complete = 1;
                *out = w;
                return 0;
            }
            if (avail == 0) return -ZD_EAGAIN;
            present = size < avail ? size : avail;
            w.data = body;
            w.frames = present / w.block_align;
            w.data_len = w.frames * w.block_align;
            w.data_complete = (size <= avail) ? 1 : 0;
            if (w.frames == 0 && !w.data_complete) return -ZD_EAGAIN;
            *out = w;
            return 0;
        }

        /* the chunk must be complete before the walk can move past it */
        if (size > len - pos - 8) return -ZD_EAGAIN;
        if (tag_is(buf + pos, "fmt ")) {
            int rc = parse_fmt(&w, body, size);
            if (rc != 0) return rc;
            have_fmt = 1;
        }
        next = pos + 8 + size + (size & 1u);
        if (next <= pos) return -ZD_EINVAL;
        pos = next;
    }
    return -ZD_EINVAL; /* too many chunks before data */
}

int zdm_wav_read_frames(const struct zdm_wav *w, uint32_t first, uint32_t count, uint8_t *dst,
                        uint32_t cap) {
    uint64_t bytes;
    if (!w || !dst) return -ZD_EINVAL;
    if ((uint64_t)first + (uint64_t)count > w->frames) return -ZD_EINVAL;
    bytes = (uint64_t)count * w->block_align;
    if (bytes > cap) return -ZD_EOVERFLOW;
    if (bytes) zd_memcpy(dst, w->data + (uint64_t)first * w->block_align, (size_t)bytes);
    return (int)bytes;
}
