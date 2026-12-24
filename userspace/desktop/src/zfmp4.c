/* zfmp4.c — fragmented MP4 box-structure demuxer (freestanding). */
#include "zeroos/desktop/zfmp4.h"
#include <stddef.h>

static void zm_memset(void *d, int v, size_t n) {
    uint8_t *p = (uint8_t *)d;
    while (n--)
        *p++ = (uint8_t)v;
}

static uint32_t rd32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

int zfmp4_sniff(const uint8_t *d, uint32_t len) {
    uint32_t sz;
    if (len < 8)
        return 0;
    sz = rd32(d);
    if (sz == 0 || (sz == 1 && len < 16))
        return 0;
    /* fourcc should be printable ASCII (ftyp/moov/mdat/moof/free/styp) */
    return d[4] >= 0x20 && d[4] < 0x7f && d[5] >= 0x20 && d[5] < 0x7f &&
           d[6] >= 0x20 && d[6] < 0x7f && d[7] >= 0x20 && d[7] < 0x7f;
}

/* find a child box of type `cc` within [p, p+n); returns offset of the
 * box's payload start and its payload length via *plen. */
static int zm_find(const uint8_t *p, uint32_t n, const char *cc,
                   uint32_t *off, uint32_t *plen) {
    uint32_t i = 0;
    while (i + 8 <= n) {
        uint32_t sz = rd32(p + i);
        if (sz < 8 || i + sz > n)
            return -1;
        if (p[i + 4] == (uint8_t)cc[0] && p[i + 5] == (uint8_t)cc[1] &&
            p[i + 6] == (uint8_t)cc[2] && p[i + 7] == (uint8_t)cc[3]) {
            *off = i + 8;
            *plen = sz - 8;
            return 0;
        }
        i += sz;
    }
    return -1;
}

static void zm_fourcc(char *out, const uint8_t *p) {
    out[0] = (char)p[0];
    out[1] = (char)p[1];
    out[2] = (char)p[2];
    out[3] = (char)p[3];
    out[4] = 0;
}

/* scan a stsd payload for an avc1/avc3/mp4a entry */
static void zm_scan_stsd(const uint8_t *p, uint32_t n,
                         struct zfmp4_info *info) {
    uint32_t i;
    if (n < 8)
        return;
    /* version/flags (4) + entry_count (4) then sample entries */
    i = 8;
    while (i + 8 <= n) {
        uint32_t sz = rd32(p + i);
        if (sz < 8 || i + sz > n)
            return;
        if (p[i + 4] == 'a' && p[i + 5] == 'v' && p[i + 6] == 'c') {
            info->has_video = 1;
            zm_fourcc(info->video_codec, p + i + 4);
        } else if (p[i + 4] == 'h' && p[i + 5] == 'v') {
            info->has_video = 1;
            zm_fourcc(info->video_codec, p + i + 4);
        } else if (p[i + 4] == 'm' && p[i + 5] == 'p' && p[i + 6] == '4' &&
                   p[i + 7] == 'a') {
            info->has_audio = 1;
            zm_fourcc(info->audio_codec, p + i + 4);
        } else if (p[i + 4] == 'f' && p[i + 5] == 'L' && p[i + 6] == 'a') {
            info->has_audio = 1;
            zm_fourcc(info->audio_codec, p + i + 4);
        }
        i += sz;
    }
}

static void zm_parse_trak(const uint8_t *p, uint32_t n,
                          struct zfmp4_info *info) {
    uint32_t off, plen, off2, plen2, off3, plen3;
    uint32_t i;
    /* mdia -> hdlr gives the handler type (vide/soun) */
    if (zm_find(p, n, "mdia", &off, &plen) == 0) {
        if (zm_find(p + off, plen, "hdlr", &off2, &plen2) == 0 &&
            plen2 >= 12) {
            /* version/flags(4) pre_defined(4) handler_type(4) */
            const uint8_t *ht = p + off + off2 + 8;
            if (ht[0] == 'v' && ht[1] == 'i' && ht[2] == 'd' && ht[3] == 'e')
                info->has_video = 1;
            else if (ht[0] == 's' && ht[1] == 'o' && ht[2] == 'u' &&
                     ht[3] == 'n')
                info->has_audio = 1;
        }
        /* mdia -> minf -> stbl -> stsd gives the codec fourcc */
        if (zm_find(p + off, plen, "minf", &off2, &plen2) == 0) {
            if (zm_find(p + off + off2, plen2, "stbl", &off3, &plen3) == 0) {
                uint32_t o4, l4;
                if (zm_find(p + off + off2 + off3, plen3, "stsd", &o4,
                            &l4) == 0)
                    zm_scan_stsd(p + off + off2 + off3 + o4, l4, info);
            }
        }
    }
    (void)i;
}

int zfmp4_probe(const uint8_t *d, uint32_t len, struct zfmp4_info *info) {
    uint32_t i = 0;
    if (!d || !info)
        return -1;
    zm_memset(info, 0, sizeof(*info));
    info->bytes = len;
    if (!zfmp4_sniff(d, len))
        return -1;
    while (i + 8 <= len) {
        uint32_t sz = rd32(d + i);
        const uint8_t *cc = d + i + 4;
        if (sz == 1) {
            /* 64-bit size (rare here) */
            if (i + 16 > len)
                break;
            sz = 0; /* too big to matter: treat as rest */
            sz = len - i;
        }
        if (sz < 8 || i + sz > len)
            sz = len - i; /* tolerate truncated last box */
        if (cc[0] == 'f' && cc[1] == 't' && cc[2] == 'y' && cc[3] == 'p')
            info->has_ftyp = 1;
        else if (cc[0] == 'm' && cc[1] == 'o' && cc[2] == 'o' &&
                 cc[3] == 'v') {
            uint32_t off, plen;
            info->has_moov = 1;
            /* mvhd: version(1) flags(3) ctime mtime timescale duration... */
            if (zm_find(d + i + 8, sz - 8, "mvhd", &off, &plen) == 0 &&
                plen >= 20) {
                const uint8_t *p = d + i + 8 + off;
                if (p[0] == 0) { /* version 0 */
                    info->timescale = rd32(p + 12);
                    info->duration_ms = (uint32_t)(
                        (uint64_t)rd32(p + 16) * 1000 /
                        (info->timescale ? info->timescale : 1));
                } else if (plen >= 32) { /* version 1 */
                    info->timescale = rd32(p + 20);
                    info->duration_ms = (uint32_t)(
                        ((uint64_t)rd32(p + 24) << 32 | rd32(p + 28)) *
                        1000 / (info->timescale ? info->timescale : 1));
                }
            }
            /* each trak */
            {
                uint32_t j = i + 8;
                while (j + 8 <= i + sz) {
                    uint32_t tsz = rd32(d + j);
                    if (tsz < 8 || j + tsz > i + sz)
                        break;
                    if (d[j + 4] == 't' && d[j + 5] == 'r' && d[j + 6] == 'a' &&
                        d[j + 7] == 'k')
                        zm_parse_trak(d + j + 8, tsz - 8, info);
                    j += tsz;
                }
            }
        } else if (cc[0] == 'm' && cc[1] == 'o' && cc[2] == 'o' &&
                 cc[3] == 'f')
            info->fragments++;
        else if (cc[0] == 's' && cc[1] == 't' && cc[2] == 'y' &&
                 cc[3] == 'p')
            info->has_ftyp = 1; /* segment type box counts too */
        i += sz;
    }
    info->valid = (info->has_moov || info->fragments > 0) ? 1 : 0;
    return info->valid ? 0 : -1;
}
