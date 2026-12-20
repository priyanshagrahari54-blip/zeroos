/* zdemux - MP4 (ISO-BMFF) + WebM (Matroska) demuxer, fixed capacity. */
#include <zeroos/desktop/zdemux.h>

/* ---------------- big-endian helpers ---------------- */
static uint32_t rd32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static int fourcc(const uint8_t *p, const char *s) {
    return p[0] == (uint8_t)s[0] && p[1] == (uint8_t)s[1] &&
           p[2] == (uint8_t)s[2] && p[3] == (uint8_t)s[3];
}

/* ---------------- MP4 ---------------- */

struct mp4_stbl {
    const uint8_t *stts, *stsc, *stsz, *stco, *stss, *ctts;
};

static uint64_t us_scale(uint64_t v, uint32_t timescale) {
    if (!timescale)
        return 0;
    return (v * 1000000ull) / timescale;
}

/* Walk box tree inside [p, end), find first box of `type` at this level. */
static int mp4_find_box(const uint8_t *p, const uint8_t *end, const char *type,
                        const uint8_t **out, uint32_t *out_len) {
    while (p + 8 <= end) {
        uint32_t size = rd32(p);
        uint32_t hdr = 8;
        if (size == 1) {
            if (p + 16 > end)
                return -1;
            /* 64-bit size: cap at 32 bits for this demuxer */
            if (rd32(p + 8) != 0)
                return -1;
            size = rd32(p + 12);
            hdr = 16;
        } else if (size == 0) {
            size = (uint32_t)(end - p);
        }
        if (size < hdr || p + size > end)
            return -1;
        if (fourcc(p + 4, type)) {
            *out = p + hdr;
            *out_len = size - hdr;
            return 0;
        }
        p += size;
    }
    return -1;
}

static int mp4_parse_stsd(const uint8_t *p, uint32_t len,
                          struct zdm_track *t) {
    uint32_t count;
    const uint8_t *entry;
    uint32_t elen;
    if (len < 8)
        return -1;
    count = rd32(p + 4);
    if (count < 1)
        return -1;
    entry = p + 8;
    elen = len - 8;
    if (elen < 8)
        return -1;
    {
        uint32_t esize = rd32(entry);
        if (esize < 16 || esize > elen)
            return -1;
        if (fourcc(entry + 4, "avc1") || fourcc(entry + 4, "avc3")) {
            t->codec = ZDM_CODEC_H264;
            t->kind = ZDM_KIND_VIDEO;
            t->width = rd16(entry + 32);
            t->height = rd16(entry + 34);
            {
                const uint8_t *box;
                uint32_t blen;
                if (mp4_find_box(entry + 86, entry + esize, "avcC", &box,
                                 &blen) == 0) {
                    if (blen > ZDM_MAX_PRIVATE)
                        return -1;
                    zd_memcpy(t->codec_private, box, blen);
                    t->private_len = (uint16_t)blen;
                }
            }
        } else if (fourcc(entry + 4, "mp4a")) {
            t->codec = ZDM_CODEC_AAC;
            t->kind = ZDM_KIND_AUDIO;
            if (esize >= 28) {
                t->channels = rd16(entry + 24);
                t->sample_rate = rd32(entry + 32) >> 16;
            }
            {
                const uint8_t *box;
                uint32_t blen;
                if (mp4_find_box(entry + 36, entry + esize, "esds", &box,
                                 &blen) == 0 && blen > 4) {
                    /* ES_Descriptor: find DecoderSpecificInfo tag 0x05 */
                    uint32_t i = 4; /* skip ES descriptor header bytes */
                    while (i + 2 < blen) {
                        uint8_t tag = box[i];
                        uint32_t j = i + 1, dlen = 0, sh = 0;
                        while (j < blen && sh < 4) {
                            uint8_t b = box[j++];
                            dlen = (dlen << 7) | (b & 0x7f);
                            if (!(b & 0x80))
                                break;
                            sh++;
                        }
                        if (j + dlen > blen)
                            break;
                        if (tag == 0x05) {
                            uint32_t cp = dlen < ZDM_MAX_PRIVATE
                                          ? dlen : ZDM_MAX_PRIVATE;
                            zd_memcpy(t->codec_private, box + j, cp);
                            t->private_len = (uint16_t)cp;
                            break;
                        }
                        i = j + dlen;
                    }
                }
            }
        } else if (fourcc(entry + 4, "vp09")) {
            t->codec = ZDM_CODEC_VP9;
            t->kind = ZDM_KIND_VIDEO;
            t->width = rd16(entry + 32);
            t->height = rd16(entry + 34);
            {
                const uint8_t *box;
                uint32_t blen;
                if (mp4_find_box(entry + 86, entry + esize, "vpcC", &box,
                                 &blen) == 0 && blen <= ZDM_MAX_PRIVATE) {
                    zd_memcpy(t->codec_private, box, blen);
                    t->private_len = (uint16_t)blen;
                }
            }
        } else if (fourcc(entry + 4, "av01")) {
            t->codec = ZDM_CODEC_AV1;
            t->kind = ZDM_KIND_VIDEO;
            t->width = rd16(entry + 32);
            t->height = rd16(entry + 34);
        } else if (fourcc(entry + 4, "Opus")) {
            t->codec = ZDM_CODEC_OPUS;
            t->kind = ZDM_KIND_AUDIO;
        } else {
            return -1; /* fail closed on unknown codecs */
        }
    }
    return 0;
}

static int mp4_parse_stbl(struct zdm *d, uint32_t ti,
                          const uint8_t *stbl, uint32_t stbl_len,
                          uint32_t timescale) {
    struct zdm_track *t = &d->tracks[ti];
    struct mp4_stbl s;
    const uint8_t *p;
    uint32_t len;
    uint32_t i, n;

    s.stts = s.stsc = s.stsz = s.stco = s.stss = s.ctts = NULL;

    if (mp4_find_box(stbl, stbl + stbl_len, "stsd", &p, &len))
        return -1;
    if (mp4_parse_stsd(p, len, t))
        return -1;
    if (mp4_find_box(stbl, stbl + stbl_len, "stts", &s.stts, &len))
        return -1;
    if (mp4_find_box(stbl, stbl + stbl_len, "stsc", &s.stsc, &len))
        return -1;
    if (mp4_find_box(stbl, stbl + stbl_len, "stsz", &s.stsz, &len))
        return -1;
    if (mp4_find_box(stbl, stbl + stbl_len, "stco", &s.stco, &len))
        return -1;
    (void)mp4_find_box(stbl, stbl + stbl_len, "stss", &s.stss, &len);
    (void)mp4_find_box(stbl, stbl + stbl_len, "ctts", &s.ctts, &len);
    (void)stbl_len;

    /* sample sizes */
    {
        uint32_t fixed_sz = rd32(s.stsz + 4);
        uint32_t count = rd32(s.stsz + 8);
        uint32_t first = d->nsamples;
        if (count > ZDM_MAX_SAMPLES - first)
            return -ZD_ENOSPC;
        t->first_sample = first;
        t->nsamples = count;
        t->timescale = timescale;
        for (i = 0; i < count; ++i) {
            struct zdm_sample *sm = &d->samples[first + i];
            sm->size = fixed_sz ? fixed_sz : rd32(s.stsz + 12 + i * 4);
            sm->offset = 0;
            sm->pts_us = 0;
            sm->dts_us = 0;
            sm->dur_us = 0;
            sm->keyframe = t->kind == ZDM_KIND_AUDIO ? 1 : 0;
            sm->track = (uint8_t)ti;
        }
        /* durations from stts */
        {
            uint32_t entries = rd32(s.stts + 4);
            uint32_t si = 0;
            uint64_t dts = 0;
            for (n = 0; n < entries && si < count; ++n) {
                uint32_t cnt = rd32(s.stts + 8 + n * 8);
                uint32_t delta = rd32(s.stts + 12 + n * 8);
                for (i = 0; i < cnt && si < count; ++i, ++si) {
                    d->samples[first + si].dur_us =
                        (uint32_t)us_scale(delta, timescale);
                    d->samples[first + si].dts_us = us_scale(dts, timescale);
                    d->samples[first + si].pts_us =
                        d->samples[first + si].dts_us;
                    dts += delta;
                }
            }
        }
        /* composition offsets from ctts (if any) */
        if (s.ctts) {
            uint32_t entries = rd32(s.ctts + 4);
            uint32_t si = 0;
            for (n = 0; n < entries && si < count; ++n) {
                uint32_t cnt = rd32(s.ctts + 8 + n * 8);
                int32_t off = (int32_t)rd32(s.ctts + 12 + n * 8);
                for (i = 0; i < cnt && si < count; ++i, ++si) {
                    uint64_t pts = d->samples[first + si].dts_us;
                    if (off >= 0)
                        pts += us_scale((uint32_t)off, timescale);
                    d->samples[first + si].pts_us = pts;
                }
            }
        }
        /* sample locations: stsc runs over chunks in stco */
        {
            uint32_t nchunks = rd32(s.stco + 4);
            uint32_t nsc = rd32(s.stsc + 4);
            uint32_t si = 0;
            uint32_t chunk = 0;
            uint32_t run = 0;
            for (chunk = 0; chunk < nchunks && si < count; ++chunk) {
                uint32_t chunk_off = rd32(s.stco + 8 + chunk * 4);
                uint32_t spc = 1;
                while (run + 1 < nsc &&
                       rd32(s.stsc + 8 + (run + 1) * 12) <= chunk + 1)
                    run++;
                if (nsc)
                    spc = rd32(s.stsc + 12 + run * 12);
                for (i = 0; i < spc && si < count; ++i, ++si) {
                    d->samples[first + si].offset = chunk_off;
                    chunk_off += d->samples[first + si].size;
                }
            }
        }
        /* keyframes from stss (video only; absent = all key) */
        if (s.stss) {
            uint32_t entries = rd32(s.stss + 4);
            for (i = 0; i < count; ++i)
                d->samples[first + i].keyframe = 0;
            for (n = 0; n < entries; ++n) {
                uint32_t sn = rd32(s.stss + 8 + n * 4);
                if (sn >= 1 && sn <= count)
                    d->samples[first + sn - 1].keyframe = 1;
            }
        } else {
            for (i = 0; i < count; ++i)
                d->samples[first + i].keyframe = 1;
        }
        d->nsamples = first + count;
    }
    return 0;
}

int zdm_open_mp4(struct zdm *d, const uint8_t *buf, uint32_t len) {
    const uint8_t *moov, *mvhd, *p, *end;
    uint32_t moov_len, len2;
    uint32_t movie_ts = 1000;

    if (!d || !buf || len < 16)
        return -ZD_EINVAL;
    zd_memset(d, 0, sizeof(*d));
    d->data = buf;
    d->len = len;
    d->container = 0;

    if (!fourcc(buf + 4, "ftyp"))
        return -ZD_EINVAL; /* accept any major brand */
    if (mp4_find_box(buf, buf + len, "moov", &moov, &moov_len))
        return -ZD_EINVAL;
    if (!mp4_find_box(moov, moov + moov_len, "mvhd", &mvhd, &len2) &&
        len2 >= 20) {
        movie_ts = rd32(mvhd + 12);
        if (!movie_ts)
            movie_ts = 1000;
    }

    /* one pass over traks */
    p = moov;
    end = moov + moov_len;
    while (p + 8 <= end && d->ntracks < ZDM_MAX_TRACKS) {
        uint32_t size = rd32(p);
        if (size < 8 || p + size > end)
            break;
        if (fourcc(p + 4, "trak")) {
            const uint8_t *tkhd, *mdia, *mdhd, *hdlr, *minf, *stbl;
            uint32_t l, l2;
            uint32_t timescale = movie_ts;
            struct zdm_track *t = &d->tracks[d->ntracks];
            uint32_t ti = d->ntracks;
            (void)t;
            if (mp4_find_box(p + 8, p + size, "tkhd", &tkhd, &l) == 0 &&
                l >= 84) {
                /* width/height at tkhd payload + 76 (version 0) */
                uint32_t v = tkhd[0];
                uint32_t wh = v ? 92 : 76;
                if (l >= wh + 8) {
                    d->tracks[ti].width = (uint16_t)(rd32(tkhd + wh) >> 16);
                    d->tracks[ti].height =
                        (uint16_t)(rd32(tkhd + wh + 4) >> 16);
                }
            }
            if (mp4_find_box(p + 8, p + size, "mdia", &mdia, &l))
                goto next_trak;
            if (mp4_find_box(mdia, mdia + l, "mdhd", &mdhd, &l2) == 0 &&
                l2 >= 20) {
                uint32_t v = mdhd[0];
                timescale = rd32(mdhd + (v ? 20 : 12));
                if (!timescale)
                    timescale = movie_ts;
            }
            if (mp4_find_box(mdia, mdia + l, "hdlr", &hdlr, &l2) == 0 &&
                l2 >= 12) {
                if (fourcc(hdlr + 8, "soun"))
                    d->tracks[ti].kind = ZDM_KIND_AUDIO;
                else if (fourcc(hdlr + 8, "vide"))
                    d->tracks[ti].kind = ZDM_KIND_VIDEO;
                else
                    goto next_trak;
            } else {
                goto next_trak;
            }
            if (mp4_find_box(mdia, mdia + l, "minf", &minf, &l2))
                goto next_trak;
            if (mp4_find_box(minf, minf + l2, "stbl", &stbl, &l2))
                goto next_trak;
            if (mp4_parse_stbl(d, ti, stbl, l2, timescale)) {
                d->nsamples = d->tracks[ti].first_sample; /* roll back */
                goto next_trak;
            }
            d->ntracks++;
        }
    next_trak:
        p += size;
    }
    return d->ntracks ? 0 : -ZD_ENOENT;
}

/* ---------------- WebM / Matroska (EBML) ---------------- */

/* EBML varint id: keeps marker bit.  Returns id, advances *pp. */
static uint32_t ebml_id(const uint8_t **pp, const uint8_t *end) {
    const uint8_t *p = *pp;
    uint32_t v;
    int n = 1, i;
    if (p >= end)
        return 0;
    v = p[0];
    if (v == 0)
        return 0;
    while (n < 4 && !(v & (0x80u >> (n - 1))))
        n++;
    if (p + n > end)
        return 0;
    for (i = 1; i < n; ++i)
        v = (v << 8) | p[i];
    *pp = p + n;
    return v;
}

/* EBML data size varint.  Returns length, or -1 unknown/invalid. */
static int64_t ebml_size(const uint8_t **pp, const uint8_t *end) {
    static const uint64_t mask[8] = {
        0x7full, 0x3fffull, 0x1fffffull, 0x0fffffffull,
        0x07ffffffffull, 0x03ffffffffffull, 0x01ffffffffffffull,
        0x00ffffffffffffffull
    };
    const uint8_t *p = *pp;
    uint64_t v = 0;
    int n = 1, i;
    if (p >= end || p[0] == 0)
        return -1;
    while (n < 8 && !(p[0] & (0x80u >> (n - 1))))
        n++;
    if (p + n > end)
        return -1;
    for (i = 0; i < n; ++i)
        v = (v << 8) | p[i];
    *pp = p + n;
    v &= mask[n - 1];
    if (v == mask[n - 1])
        return -1; /* unknown size unsupported */
    return (int64_t)v;
}

static uint64_t ebml_uint(const uint8_t *p, uint32_t n) {
    uint64_t v = 0;
    uint32_t i;
    if (n > 8)
        n = 8;
    for (i = 0; i < n; ++i)
        v = (v << 8) | p[i];
    return v;
}

/* EBML float (IEEE-754 BE, 4 or 8 bytes) -> uint32 (rates, counts). */
static uint32_t ebml_float_u32(const uint8_t *p, uint32_t n) {
    uint64_t v = 0;
    int32_t exp;
    uint64_t mant;
    uint32_t i;
    if (n != 4 && n != 8)
        return 0;
    for (i = 0; i < n; ++i)
        v = (v << 8) | p[i];
    if (n == 4) {
        exp = (int32_t)((v >> 23) & 0xff) - 127;
        mant = (v & 0x7fffff) | 0x800000u;
        if (exp >= 23)
            return (uint32_t)(mant << (exp - 23));
        return (uint32_t)(mant >> (23 - exp));
    }
    exp = (int32_t)((v >> 52) & 0x7ff) - 1023;
    mant = (v & 0xfffffffffffffull) | 0x10000000000000ull;
    if (exp >= 52)
        return (uint32_t)(mant << (exp - 52));
    return (uint32_t)(mant >> (52 - exp));
}

struct webm_ctx {
    struct zdm *d;
    uint64_t timecode_scale; /* ns per tick, default 1000000 */
    uint64_t cluster_tc;
    uint32_t cur_track;      /* track number currently parsed */
};

static int str_eq(const uint8_t *s, uint32_t n, const char *lit) {
    uint32_t i;
    for (i = 0; lit[i]; ++i)
        if (i >= n || s[i] != (uint8_t)lit[i])
            return 0;
    return i == n;
}

static void webm_codec_id(struct zdm_track *t, const uint8_t *s, uint32_t n) {
    if (str_eq(s, n, "V_MPEG4/ISO/AVC"))
        t->codec = ZDM_CODEC_H264;
    else if (str_eq(s, n, "V_VP9"))
        t->codec = ZDM_CODEC_VP9;
    else if (str_eq(s, n, "V_VP8"))
        t->codec = ZDM_CODEC_VP8;
    else if (str_eq(s, n, "A_OPUS"))
        t->codec = ZDM_CODEC_OPUS;
    else if (str_eq(s, n, "A_AAC"))
        t->codec = ZDM_CODEC_AAC;
    else if (str_eq(s, n, "V_AV1"))
        t->codec = ZDM_CODEC_AV1;
    else
        t->codec = ZDM_CODEC_UNKNOWN;
}

/* Build one sample slot; returns 0 / -ZD_ENOSPC. */
static int webm_add_sample(struct zdm *d, uint32_t track_no, uint32_t offset,
                           uint32_t size, uint64_t pts_us, uint64_t dur_us,
                           uint8_t keyframe) {
    uint32_t i;
    struct zdm_sample *sm;
    if (d->nsamples >= ZDM_MAX_SAMPLES)
        return -ZD_ENOSPC;
    /* locate the track by its Matroska track number (stored in channels
     * of no field? use width? -> we stash it in timescale-high? no:
     * scan tracks for matching mk_number) */
    for (i = 0; i < d->ntracks; ++i) {
        if (d->tracks[i].timescale == 0x4d4b0000u + track_no)
            break;
    }
    if (i == d->ntracks)
        return 0; /* block for an unlisted track: skip silently */
    sm = &d->samples[d->nsamples];
    sm->track = (uint8_t)i;
    d->tracks[i].nsamples++;
    sm->offset = offset;
    sm->size = size;
    sm->pts_us = pts_us;
    sm->dts_us = pts_us;
    sm->dur_us = (uint32_t)dur_us;
    sm->keyframe = keyframe;
    d->nsamples++;
    return 0;
}

static int webm_parse_block(struct webm_ctx *wc, const uint8_t *p,
                            uint32_t len, uint8_t is_keyframe_group) {
    struct zdm *d = wc->d;
    const uint8_t *end = p + len;
    uint32_t track_no;
    int64_t rel;
    uint8_t flags;
    uint32_t lace;
    uint64_t pts_us;
    uint32_t frame_sz[258];
    uint32_t nframes = 1, i;
    const uint8_t *data;
    uint64_t dur_us = 0;

    /* Matroska track number vint (with marker) */
    if (p >= end)
        return -1;
    {
        int n = 1;
        while (n < 8 && !(p[0] & (0x80u >> (n - 1))))
            n++;
        if (p + n + 3 > end)
            return -1;
        track_no = 0;
        for (i = 0; i < (uint32_t)n; ++i) {
            uint32_t m = (i == 0) ? (uint32_t)((0x80u >> (n - 1)) - 1) : 0xffu;
            track_no = (track_no << 8) | (p[i] & m);
        }
        p += n;
    }
    rel = (int16_t)(((uint16_t)p[0] << 8) | p[1]);
    p += 2;
    flags = *p++;
    lace = (flags >> 1) & 3;

    /* default frame duration for this track */
    dur_us = 0;
    for (i = 0; i < d->ntracks; ++i) {
        if (d->tracks[i].timescale == 0x4d4b0000u + track_no) {
            dur_us = d->tracks[i].default_dur_us;
            break;
        }
    }

    {
        int64_t tc = (int64_t)wc->cluster_tc + rel;
        if (tc < 0)
            tc = 0;
        pts_us = (uint64_t)tc * wc->timecode_scale;
    }

    data = p;
    if (lace == 0) {
        frame_sz[0] = (uint32_t)(end - data);
    } else if (lace == 3) { /* fixed */
        uint32_t count = data[0] + 1;
        uint32_t total = (uint32_t)(end - data - 1);
        data++;
        if (!count || total % count)
            return -1;
        nframes = count > 256 ? 256 : count;
        for (i = 0; i < nframes; ++i)
            frame_sz[i] = total / count;
    } else if (lace == 1) { /* Xiph */
        uint32_t count = data[0] + 1;
        uint32_t pos = 1, acc = 0;
        nframes = count > 256 ? 256 : count;
        for (i = 0; i + 1 < nframes; ++i) {
            uint32_t sz = 0, b;
            do {
                if (data + pos >= end)
                    return -1;
                b = data[pos++];
                sz += b;
            } while (b == 255);
            frame_sz[i] = sz;
            acc += sz;
        }
        if (data + pos > end)
            return -1;
        frame_sz[nframes - 1] = (uint32_t)(end - data - pos) - acc;
        data += pos;
    } else { /* EBML lacing (lace == 2) */
        uint32_t count = data[0] + 1;
        const uint8_t *q = data + 1;
        int64_t sz;
        nframes = count > 256 ? 256 : count;
        /* first size: plain unsigned vint */
        {
            int n = 1;
            while (n < 8 && !(q[0] & (0x80u >> (n - 1))))
                n++;
            if (q + n > end)
                return -1;
            sz = 0;
            for (i = 0; i < (uint32_t)n; ++i) {
                uint32_t m = (i == 0) ? (uint32_t)((0x80u >> (n - 1)) - 1)
                                      : 0xffu;
                sz = (sz << 8) | (q[i] & m);
            }
            q += n;
            frame_sz[0] = (uint32_t)sz;
        }
        for (i = 1; i + 1 < nframes; ++i) {
            /* signed vint delta */
            int n = 1;
            int64_t delta;
            uint64_t raw = 0;
            uint32_t bias;
            while (n < 8 && !(q[0] & (0x80u >> (n - 1))))
                n++;
            if (q + n > end)
                return -1;
            for (uint32_t k = 0; k < (uint32_t)n; ++k) {
                uint32_t m = (k == 0) ? (uint32_t)((0x80u >> (n - 1)) - 1)
                                      : 0xffu;
                raw = (raw << 8) | (q[k] & m);
            }
            bias = (1u << (7 * n - 1)) - 1;
            delta = (int64_t)raw - (int64_t)bias;
            q += n;
            sz += delta;
            if (sz <= 0)
                return -1;
            frame_sz[i] = (uint32_t)sz;
        }
        if (nframes > 1) {
            uint32_t acc = 0;
            for (i = 0; i + 1 < nframes; ++i)
                acc += frame_sz[i];
            if ((uint32_t)(end - q) < acc)
                return -1;
            frame_sz[nframes - 1] = (uint32_t)(end - q) - acc;
        } else {
            frame_sz[0] = (uint32_t)(end - q);
        }
        data = q;
    }

    {
        const uint8_t *fp = data;
        for (i = 0; i < nframes; ++i) {
            if (fp + frame_sz[i] > end)
                return -1;
            {
                int rc = webm_add_sample(wc->d, track_no,
                                         (uint32_t)(fp - wc->d->data),
                                         frame_sz[i], pts_us, dur_us,
                                         (uint8_t)(is_keyframe_group &&
                                                   (flags & 0x80) != 0));
                if (rc)
                    return rc;
            }
            fp += frame_sz[i];
        }
    }
    return 0;
}

/* Parse a TrackEntry element body. */
static int webm_parse_track_entry(struct webm_ctx *wc, const uint8_t *p,
                                  uint32_t len) {
    struct zdm *d = wc->d;
    const uint8_t *end = p + len;
    struct zdm_track *t;
    uint32_t track_no = 0;
    uint8_t track_type = 0;

    if (d->ntracks >= ZDM_MAX_TRACKS)
        return -ZD_ENOSPC;
    t = &d->tracks[d->ntracks];
    zd_memset(t, 0, sizeof(*t));

    while (p < end) {
        const uint8_t *el = p;
        uint32_t id = ebml_id(&p, end);
        int64_t sz = ebml_size(&p, end);
        if (!id || sz < 0 || p + sz > end)
            return -1;
        switch (id) {
        case 0xD7: /* TrackNumber */
            track_no = (uint32_t)ebml_uint(p, (uint32_t)sz);
            break;
        case 0x83: /* TrackType */
            track_type = (uint8_t)ebml_uint(p, (uint32_t)sz);
            break;
        case 0x86: /* CodecID */
            webm_codec_id(t, p, (uint32_t)sz);
            break;
        case 0x63A2: /* CodecPrivate */
            if (sz <= ZDM_MAX_PRIVATE) {
                zd_memcpy(t->codec_private, p, (uint32_t)sz);
                t->private_len = (uint16_t)sz;
            }
            break;
        case 0x23E383: /* DefaultDuration (ns) */
            t->default_dur_us = ebml_uint(p, (uint32_t)sz) / 1000ull;
            break;
        case 0xE0: { /* Video */
            const uint8_t *q = p, *e2 = p + sz;
            while (q < e2) {
                uint32_t id2 = ebml_id(&q, e2);
                int64_t sz2 = ebml_size(&q, e2);
                if (!id2 || sz2 < 0 || q + sz2 > e2)
                    break;
                if (id2 == 0xB0) /* PixelWidth */
                    t->width = (uint16_t)ebml_uint(q, (uint32_t)sz2);
                else if (id2 == 0xBA) /* PixelHeight */
                    t->height = (uint16_t)ebml_uint(q, (uint32_t)sz2);
                q += sz2;
            }
            break;
        }
        case 0xE1: { /* Audio */
            const uint8_t *q = p, *e2 = p + sz;
            while (q < e2) {
                uint32_t id2 = ebml_id(&q, e2);
                int64_t sz2 = ebml_size(&q, e2);
                if (!id2 || sz2 < 0 || q + sz2 > e2)
                    break;
                if (id2 == 0xB5) /* SamplingFrequency (EBML float) */
                    t->sample_rate = ebml_float_u32(q, (uint32_t)sz2);
                else if (id2 == 0x9F) /* Channels */
                    t->channels = (uint16_t)ebml_uint(q, (uint32_t)sz2);
                q += sz2;
            }
            break;
        }
        default:
            break;
        }
        (void)el;
        p += sz;
    }
    if (!track_no || (track_type != 1 && track_type != 2))
        return 0; /* skip non-av tracks */
    if (t->codec == ZDM_CODEC_UNKNOWN)
        return 0;
    t->kind = track_type == 2 ? ZDM_KIND_AUDIO : ZDM_KIND_VIDEO;
    t->timescale = 0x4d4b0000u + track_no; /* stash Matroska track number */
    if (t->kind == ZDM_KIND_AUDIO && !t->sample_rate)
        t->sample_rate = 48000;
    d->ntracks++;
    return 0;
}

int zdm_open_webm(struct zdm *d, const uint8_t *buf, uint32_t len) {
    struct webm_ctx wc;
    const uint8_t *p, *end;
    uint64_t seg_ts_ns = 1000000; /* TimecodeScale default */

    if (!d || !buf || len < 8)
        return -ZD_EINVAL;
    if (rd32(buf) != 0x1A45DFA3u)
        return -ZD_EINVAL;
    zd_memset(d, 0, sizeof(*d));
    d->data = buf;
    d->len = len;
    d->container = 1;
    wc.d = d;
    wc.timecode_scale = 1000;
    wc.cluster_tc = 0;

    p = buf;
    end = buf + len;
    /* skip EBML header, find Segment (0x18538067) */
    while (p < end) {
        uint32_t id = ebml_id(&p, end);
        int64_t sz = ebml_size(&p, end);
        if (!id || sz < 0 || p + sz > end)
            return -ZD_EINVAL;
        if (id == 0x18538067u) {
            end = p + sz;
            break;
        }
        p += sz;
    }
    if (p >= end)
        return -ZD_EINVAL;

    /* pass 1: Info + Tracks */
    {
        const uint8_t *q = p;
        while (q < end) {
            const uint8_t *el = q;
            uint32_t id = ebml_id(&q, end);
            int64_t sz = ebml_size(&q, end);
            if (!id || sz < 0 || q + sz > end)
                break;
            if (id == 0x1549A966u) { /* Info */
                const uint8_t *r = q, *e2 = q + sz;
                while (r < e2) {
                    uint32_t id2 = ebml_id(&r, e2);
                    int64_t sz2 = ebml_size(&r, e2);
                    if (!id2 || sz2 < 0 || r + sz2 > e2)
                        break;
                    if (id2 == 0x2AD7B1) /* TimecodeScale (ns) */
                        seg_ts_ns = ebml_uint(r, (uint32_t)sz2);
                    r += sz2;
                }
            } else if (id == 0x1654AE6Bu) { /* Tracks */
                const uint8_t *r = q, *e2 = q + sz;
                while (r < e2) {
                    uint32_t id2 = ebml_id(&r, e2);
                    int64_t sz2 = ebml_size(&r, e2);
                    if (!id2 || sz2 < 0 || r + sz2 > e2)
                        break;
                    if (id2 == 0xAE) /* TrackEntry */
                        (void)webm_parse_track_entry(&wc, r, (uint32_t)sz2);
                    r += sz2;
                }
            }
            (void)el;
            q += sz;
        }
    }
    wc.timecode_scale = seg_ts_ns / 1000ull; /* ticks -> microseconds base */
    if (!wc.timecode_scale)
        wc.timecode_scale = 1000;
    if (!d->ntracks)
        return -ZD_ENOENT;

    /* pass 2: Clusters */
    {
        const uint8_t *q = p;
        while (q < end) {
            uint32_t id = ebml_id(&q, end);
            int64_t sz = ebml_size(&q, end);
            if (!id || sz < 0 || q + sz > end)
                break;
            if (id == 0x1F43B675u) { /* Cluster */
                const uint8_t *r = q, *e2 = q + sz;
                wc.cluster_tc = 0;
                while (r < e2) {
                    uint32_t id2 = ebml_id(&r, e2);
                    int64_t sz2 = ebml_size(&r, e2);
                    if (!id2 || sz2 < 0 || r + sz2 > e2)
                        break;
                    if (id2 == 0xE7) /* Timecode */
                        wc.cluster_tc = ebml_uint(r, (uint32_t)sz2);
                    else if (id2 == 0xA3) { /* SimpleBlock */
                        if (webm_parse_block(&wc, r, (uint32_t)sz2, 1))
                            return -ZD_EINVAL;
                    } else if (id2 == 0xA0) { /* BlockGroup */
                        const uint8_t *bq = r, *be = r + sz2;
                        const uint8_t *blk_ptr = NULL;
                        uint32_t blk_len = 0;
                        uint8_t key = 1;
                        while (bq < be) {
                            uint32_t id3 = ebml_id(&bq, be);
                            int64_t sz3 = ebml_size(&bq, be);
                            if (!id3 || sz3 < 0 || bq + sz3 > be)
                                break;
                            if (id3 == 0xFB) /* ReferenceBlock: not key */
                                key = 0;
                            else if (id3 == 0xA1) { /* Block */
                                blk_ptr = bq;
                                blk_len = (uint32_t)sz3;
                            }
                            bq += sz3;
                        }
                        if (blk_ptr &&
                            webm_parse_block(&wc, blk_ptr, blk_len, key))
                            return -ZD_EINVAL;
                    }
                    r += sz2;
                }
            }
            q += sz;
        }
    }
    return d->nsamples ? 0 : -ZD_ENOENT;
}

int zdm_open(struct zdm *d, const uint8_t *buf, uint32_t len) {
    if (!d || !buf || len < 8)
        return -ZD_EINVAL;
    if (rd32(buf) == 0x1A45DFA3u)
        return zdm_open_webm(d, buf, len);
    return zdm_open_mp4(d, buf, len);
}

int zdm_read(const struct zdm *d, uint32_t sample_idx,
             const uint8_t **ptr, uint32_t *size) {
    if (!d || !ptr || !size || sample_idx >= d->nsamples)
        return -ZD_EINVAL;
    if ((uint64_t)d->samples[sample_idx].offset + d->samples[sample_idx].size >
        d->len)
        return -ZD_EINVAL;
    *ptr = d->data + d->samples[sample_idx].offset;
    *size = d->samples[sample_idx].size;
    return 0;
}
