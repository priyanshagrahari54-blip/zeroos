/* test_zdemux - MP4 + WebM demuxer tests with hand-built containers. */
#include <zeroos/desktop/zdemux.h>
#include "test_harness.h"

/* ---------------- byte buffer fixture builder ---------------- */
static uint8_t fx[8192];
static uint32_t fxlen;

static void pb(const void *s, uint32_t n) {
    zd_memcpy(fx + fxlen, s, n);
    fxlen += n;
}
static void pb8(uint8_t v) { pb(&v, 1); }
static void pb16(uint16_t v) {
    uint8_t b[2] = { (uint8_t)(v >> 8), (uint8_t)v };
    pb(b, 2);
}
static void pb32(uint32_t v) {
    uint8_t b[4] = { (uint8_t)(v >> 24), (uint8_t)(v >> 16),
                     (uint8_t)(v >> 8), (uint8_t)v };
    pb(b, 4);
}
static void pb4(const char *s) { pb(s, 4); }
static uint32_t box_begin(const char *type) {
    uint32_t mark = fxlen;
    pb32(0); /* size patched later */
    pb4(type);
    return mark;
}
static void box_end(uint32_t mark) {
    uint32_t sz = fxlen - mark;
    fx[mark] = (uint8_t)(sz >> 24);
    fx[mark + 1] = (uint8_t)(sz >> 16);
    fx[mark + 2] = (uint8_t)(sz >> 8);
    fx[mark + 3] = (uint8_t)sz;
}
static void patch32(uint32_t at, uint32_t v) {
    fx[at] = (uint8_t)(v >> 24);
    fx[at + 1] = (uint8_t)(v >> 16);
    fx[at + 2] = (uint8_t)(v >> 8);
    fx[at + 3] = (uint8_t)v;
}

/* ---------------- minimal MP4 builder ---------------- */
/* one video trak (avc1 + avcC) and one audio trak (mp4a + esds). */
static void build_mp4(void) {
    uint32_t m, moov, mvhd, trak, tkhd, mdia, mdhd, hdlr, minf, stbl;
    uint32_t stsd, ent, stts, stsc, stsz, stco, stss;
    int t, i;
    static const uint32_t vsizes[3] = { 10, 20, 30 };
    static const uint32_t asizes[3] = { 5, 6, 7 };

    fxlen = 0;
    m = box_begin("ftyp");
    pb4("iso5");
    pb32(0);
    pb4("iso5");
    box_end(m);

    moov = box_begin("moov");
    mvhd = box_begin("mvhd");
    pb32(0);          /* version 0 + flags */
    pb32(0);          /* creation */
    pb32(0);          /* modification */
    pb32(1000);       /* timescale */
    pb32(3000);       /* duration */
    pb32(0x00010000); /* rate */
    pb16(0x0100);     /* volume */
    pb16(0);
    pb32(0); pb32(0);
    { /* matrix */
        pb32(0x00010000); pb32(0); pb32(0);
        pb32(0); pb32(0x00010000); pb32(0);
        pb32(0); pb32(0); pb32(0x40000000);
    }
    { int k; for (k = 0; k < 6; ++k) pb32(0); }
    pb32(2); /* next track id */
    box_end(mvhd);

    for (t = 0; t < 2; ++t) {
        int video = t == 0;
        trak = box_begin("trak");
        tkhd = box_begin("tkhd");
        pb32(0x00000007); /* version 0 + flags: enabled */
        pb32(0); pb32(0);
        pb32(t + 1);      /* track id */
        pb32(0);
        pb32(video ? 3000 : 3000); /* duration */
        pb32(0); pb32(0);
        pb16(0); pb16(0);
        pb16(video ? 0 : 0x0100);
        pb16(0);
        { pb32(0x00010000); pb32(0); pb32(0);
          pb32(0); pb32(0x00010000); pb32(0);
          pb32(0); pb32(0); pb32(0x40000000); }
        pb32(video ? (320u << 16) : 0); /* width 320.0 */
        pb32(video ? (240u << 16) : 0); /* height 240.0 */
        box_end(tkhd);

        mdia = box_begin("mdia");
        mdhd = box_begin("mdhd");
        pb32(0);
        pb32(0); pb32(0);
        pb32(video ? 30 : 48000); /* media timescale */
        pb32(video ? 3000 : 3000);
        pb16(0x55c4); pb16(0); /* lang 'und' */
        box_end(mdhd);

        hdlr = box_begin("hdlr");
        pb32(0);
        pb32(0);
        pb4(video ? "vide" : "soun");
        pb32(0); pb32(0); pb32(0);
        pb8(0); /* name */
        box_end(hdlr);

        minf = box_begin("minf");
        stbl = box_begin("stbl");

        stsd = box_begin("stsd");
        pb32(0);
        pb32(1); /* one entry */
        if (video) {
            ent = box_begin("avc1");
            { int k; for (k = 0; k < 6; ++k) pb8(0); }
            pb16(1);
            pb16(0); pb16(0); pb32(0); pb32(0); pb32(0);
            pb16(320); pb16(240);
            pb32(0x00480000); pb32(0x00480000);
            pb32(0);
            pb16(1);
            { int k; for (k = 0; k < 32; ++k) pb8(0); }
            pb16(0x0018);
            pb16(0xffff);
            {
                uint32_t cc = box_begin("avcC");
                pb8(1); pb8(0x42); pb8(0); pb8(0x1e);
                pb8(0xff); pb8(0xe1);
                pb16(4); { int k; for (k = 0; k < 4; ++k) pb8(k + 1); }
                pb8(1); pb16(2);
                pb8(0x11); pb8(0x22);
                box_end(cc);
            }
            box_end(ent);
        } else {
            ent = box_begin("mp4a");
            { int k; for (k = 0; k < 6; ++k) pb8(0); }
            pb16(1);
            pb32(0); pb32(0);
            pb16(2);       /* channels */
            pb16(16);      /* sample size */
            pb16(0); pb16(0);
            pb32(48000u << 16);
            {
                uint32_t es = box_begin("esds");
                pb32(0);
                /* ES_Descriptor 0x03 -> DecoderConfig 0x04 -> DSI 0x05 */
                pb8(0x03); pb8(0x11);
                pb16(1); pb8(0x00);
                pb8(0x04); pb8(0x0d);
                pb8(0x40); pb8(0x15); pb8(0x00); pb8(0x00); pb8(0x00);
                pb8(0x00); pb8(0x00); pb8(0x00); pb8(0x00); pb8(0x00);
                pb8(0x00); pb8(0x00);
                pb8(0x05); pb8(0x02);
                pb8(0x11); pb8(0x90);
                box_end(es);
            }
            box_end(ent);
        }
        box_end(stsd);

        stts = box_begin("stts");
        pb32(0); pb32(1);
        pb32(3);                    /* 3 samples */
        pb32(video ? 1 : 160);      /* delta */
        box_end(stts);

        stsc = box_begin("stsc");
        pb32(0); pb32(1);
        pb32(1); pb32(3); pb32(1);  /* chunk 1 has 3 samples */
        box_end(stsc);

        stsz = box_begin("stsz");
        pb32(0); pb32(0); pb32(3);
        for (i = 0; i < 3; ++i)
            pb32(video ? vsizes[i] : asizes[i]);
        box_end(stsz);

        stco = box_begin("stco");
        pb32(0); pb32(1);
        pb32(0); /* patched after layout is known */
        box_end(stco);

        if (video) {
            stss = box_begin("stss");
            pb32(0); pb32(2);
            pb32(1); pb32(3);
            box_end(stss);
        }

        box_end(stbl);
        box_end(minf);
        box_end(mdia);
        box_end(trak);
    }
    box_end(moov);

    /* append media payloads and fix chunk offsets */
    {
        uint32_t off_v = fxlen;
        pb("VID0000000VID00000000000000000VID0000000000000000000000000000",
           10 + 20 + 30);
        /* payload bytes exact: write precise counts */
        fxlen = off_v;
        for (i = 0; i < 10; ++i) pb8('V');
        for (i = 0; i < 20; ++i) pb8('W');
        for (i = 0; i < 30; ++i) pb8('X');
        {
            uint32_t off_a = fxlen;
            for (i = 0; i < 5; ++i) pb8('a');
            for (i = 0; i < 6; ++i) pb8('b');
            for (i = 0; i < 7; ++i) pb8('c');
            (void)off_a;
        }
        /* stco[video] = first stco box of trak 1, stco[audio] = second.
         * locate by scanning built file for "stco" occurrences. */
        {
            uint32_t at = 0, found = 0;
            while (at + 8 < fxlen && found < 2) {
                if (fx[at + 4] == 's' && fx[at + 5] == 't' &&
                    fx[at + 6] == 'c' && fx[at + 7] == 'o') {
                    patch32(at + 16, found == 0 ? off_v : off_v + 60);
                    found++;
                    at += 8;
                }
                at++;
            }
        }
    }
}

/* ---------------- minimal WebM builder ---------------- */
static void put_id(uint32_t id, int n) {
    int i;
    for (i = n - 1; i >= 0; --i)
        pb8((uint8_t)(id >> (8 * i)));
}
static void put_size(uint32_t v) {
    if (v < 0x7f) {
        pb8((uint8_t)(0x80 | v));
    } else if (v < 0x3fff) {
        pb8((uint8_t)(0x40 | (v >> 8)));
        pb8((uint8_t)v);
    } else if (v < 0x1fffff) {
        pb8((uint8_t)(0x20 | (v >> 16)));
        pb8((uint8_t)(v >> 8));
        pb8((uint8_t)v);
    } else {
        pb8((uint8_t)(0x10 | (v >> 24)));
        pb8((uint8_t)(v >> 16));
        pb8((uint8_t)(v >> 8));
        pb8((uint8_t)v);
    }
}
static uint32_t el_begin(uint32_t id, int n) {
    uint32_t mark;
    put_id(id, n);
    mark = fxlen;
    pb8(0); pb8(0); pb8(0); pb8(0); /* 4-byte size patched later */
    return mark;
}
static void el_end(uint32_t mark) {
    uint32_t sz = fxlen - mark - 4;
    fx[mark] = (uint8_t)(0x10 | (sz >> 24));
    fx[mark + 1] = (uint8_t)(sz >> 16);
    fx[mark + 2] = (uint8_t)(sz >> 8);
    fx[mark + 3] = (uint8_t)sz;
}
static void el_leaf(uint32_t id, int n, const void *data, uint32_t len) {
    put_id(id, n);
    put_size(len);
    pb(data, len);
}
static void el_uint8(uint32_t id, int n, uint8_t v) {
    el_leaf(id, n, &v, 1);
}
static void el_uint16(uint32_t id, int n, uint16_t v) {
    uint8_t b[2] = { (uint8_t)(v >> 8), (uint8_t)v };
    el_leaf(id, n, b, 2);
}
static void el_uint32(uint32_t id, int n, uint32_t v) {
    uint8_t b[4] = { (uint8_t)(v >> 24), (uint8_t)(v >> 16),
                     (uint8_t)(v >> 8), (uint8_t)v };
    el_leaf(id, n, b, 4);
}

static void build_webm(void) {
    uint32_t eb, seg, info, tracks, te, vel, ael, cluster, blk;

    fxlen = 0;
    eb = el_begin(0x1A45DFA3u, 4);
    el_uint32(0x4286u, 2, 1);
    el_end(eb);

    seg = el_begin(0x18538067u, 4);

    info = el_begin(0x1549A966u, 4);
    el_uint32(0x2AD7B1u, 3, 1000000); /* 1 ms ticks */
    el_end(info);

    tracks = el_begin(0x1654AE6Bu, 4);

    te = el_begin(0xAEu, 1);
    el_uint8(0xD7u, 1, 1);
    el_uint8(0x83u, 1, 1); /* video */
    { const char *c = "V_VP9"; el_leaf(0x86u, 1, c, 5); }
    { uint8_t priv[4] = { 1, 2, 3, 4 };
      el_leaf(0x63A2u, 2, priv, 4); }
    vel = el_begin(0xE0u, 1);
    el_uint16(0xB0u, 1, 320);
    el_uint16(0xBAu, 1, 240);
    el_end(vel);
    el_end(te);

    te = el_begin(0xAEu, 1);
    el_uint8(0xD7u, 1, 2);
    el_uint8(0x83u, 1, 2); /* audio */
    { const char *c = "A_OPUS"; el_leaf(0x86u, 1, c, 6); }
    ael = el_begin(0xE1u, 1);
    { /* 48000.0 = 1.46484375 * 2^15 -> exp 1038 (0x40E), mantissa 0x7000... */
      uint8_t rate[8] = { 0x40, 0xE7, 0x70, 0x00, 0x00, 0x00, 0x00, 0x00 };
      el_leaf(0xB5u, 1, rate, 8); }
    el_uint8(0x9Fu, 1, 2);
    el_end(ael);
    el_uint32(0x23E383u, 3, 20000000); /* 20 ms default duration */
    el_end(te);

    el_end(tracks);

    /* cluster 0: tc 0 */
    cluster = el_begin(0x1F43B675u, 4);
    el_uint32(0xE7u, 1, 0);
    /* video key block, Xiph lacing, 3 frames: sizes 3, 4, 5 */
    blk = el_begin(0xA3u, 1);
    pb8(0x81); pb16(0); pb8(0x82); /* track 1, rel 0, key | Xiph lace */
    pb8(2);                        /* 3 frames */
    pb8(3); pb8(4);                /* sizes of first two */
    { int i; for (i = 0; i < 12; ++i) pb8((uint8_t)('A' + i)); }
    el_end(blk);
    /* audio block, no lacing */
    blk = el_begin(0xA3u, 1);
    pb8(0x82); pb16(0); pb8(0x00); /* track 2, rel 0, no flags */
    { int i; for (i = 0; i < 6; ++i) pb8((uint8_t)('a' + i)); }
    el_end(blk);
    el_end(cluster);

    /* cluster 1: tc 100 (100 ms) */
    cluster = el_begin(0x1F43B675u, 4);
    el_uint32(0xE7u, 1, 100);
    /* video non-key block, fixed lacing, 2 frames of 4 bytes */
    blk = el_begin(0xA3u, 1);
    pb8(0x81); pb16(0xfffe); pb8(0x06); /* rel -2 -> 98 ms, fixed lace */
    pb8(1);                              /* 2 frames */
    { int i; for (i = 0; i < 8; ++i) pb8((uint8_t)('0' + i)); }
    el_end(blk);
    /* BlockGroup with ReferenceBlock => non-key */
    {
        uint32_t bg = el_begin(0xA0u, 1);
        blk = el_begin(0xA1u, 1);
        pb8(0x81); pb16(4); pb8(0x00); /* rel 4 -> 104 ms */
        { int i; for (i = 0; i < 5; ++i) pb8((uint8_t)('z' - i)); }
        el_end(blk);
        { uint8_t ref[1] = { 0x00 };
          el_leaf(0xFBu, 1, ref, 1); }
        el_end(bg);
    }
    el_end(cluster);

    el_end(seg);
}

/* ---------------- tests ---------------- */

static void test_mp4_parse(void) {
    struct zdm d;
    int rc;
    const uint8_t *p;
    uint32_t sz;

    build_mp4();
    rc = zdm_open_mp4(&d, fx, fxlen);
    ZD_CHECK_EQ(rc, 0);
    ZD_CHECK_EQ(d.ntracks, 2);
    ZD_CHECK_EQ(d.tracks[0].codec, ZDM_CODEC_H264);
    ZD_CHECK_EQ(d.tracks[0].kind, ZDM_KIND_VIDEO);
    ZD_CHECK_EQ(d.tracks[0].width, 320);
    ZD_CHECK_EQ(d.tracks[0].height, 240);
    ZD_CHECK_EQ(d.tracks[0].timescale, 30);
    ZD_CHECK_EQ(d.tracks[0].nsamples, 3);
    ZD_CHECK(d.tracks[0].private_len > 4);
    ZD_CHECK_EQ(d.tracks[0].codec_private[0], 1); /* avcC */
    ZD_CHECK_EQ(d.tracks[1].codec, ZDM_CODEC_AAC);
    ZD_CHECK_EQ(d.tracks[1].kind, ZDM_KIND_AUDIO);
    ZD_CHECK_EQ(d.tracks[1].sample_rate, 48000);
    ZD_CHECK_EQ(d.tracks[1].channels, 2);
    ZD_CHECK_EQ(d.tracks[1].nsamples, 3);
    ZD_CHECK_EQ(d.tracks[1].private_len, 2);
    ZD_CHECK_EQ(d.tracks[1].codec_private[0], 0x11);

    ZD_CHECK_EQ(d.nsamples, 6);
    /* video: delta 1/30000 -> 33333 us (floor), samples contiguous */
    ZD_CHECK_EQ(d.samples[0].size, 10);
    ZD_CHECK_EQ(d.samples[1].offset, d.samples[0].offset + 10);
    ZD_CHECK_EQ(d.samples[2].offset, d.samples[0].offset + 30);
    ZD_CHECK_EQ(d.samples[3].track, 0 + 1);
    ZD_CHECK_EQ(d.samples[1].size, 20);
    ZD_CHECK_EQ(d.samples[2].size, 30);
    ZD_CHECK_EQ(d.samples[0].dur_us, 33333);
    ZD_CHECK_EQ(d.samples[1].dts_us, 33333);
    ZD_CHECK_EQ(d.samples[2].dts_us, 66666);
    ZD_CHECK_EQ(d.samples[0].keyframe, 1);
    ZD_CHECK_EQ(d.samples[1].keyframe, 0);
    ZD_CHECK_EQ(d.samples[2].keyframe, 1);
    /* audio: delta 160/48000 = 3333 us */
    ZD_CHECK_EQ(d.samples[3].dur_us, 3333);
    ZD_CHECK_EQ(d.samples[3].keyframe, 1);
    ZD_CHECK_EQ(d.samples[4].offset, d.samples[3].offset + 5);
    ZD_CHECK_EQ(d.samples[5].offset, d.samples[3].offset + 11);

    rc = zdm_read(&d, 0, &p, &sz);
    ZD_CHECK_EQ(rc, 0);
    ZD_CHECK_EQ(sz, 10);
    ZD_CHECK_EQ(p[0], 'V');
    rc = zdm_read(&d, 2, &p, &sz);
    ZD_CHECK_EQ(rc, 0);
    ZD_CHECK_EQ(p[0], 'X');
    rc = zdm_read(&d, 5, &p, &sz);
    ZD_CHECK_EQ(rc, 0);
    ZD_CHECK_EQ(p[0], 'c');
    ZD_CHECK_EQ(sz, 7);
    rc = zdm_read(&d, 6, &p, &sz);
    ZD_CHECK_ERR(rc, ZD_EINVAL);
}

static void test_mp4_offsets(void) {
    struct zdm d;
    build_mp4();
    ZD_CHECK_EQ(zdm_open_mp4(&d, fx, fxlen), 0);
    /* chunk offsets must point exactly at payloads */
    {
        uint32_t v0 = d.samples[0].offset;
        uint32_t a0 = d.samples[3].offset;
        ZD_CHECK_EQ(fx[v0], 'V');
        ZD_CHECK_EQ(fx[a0], 'a');
        ZD_CHECK_EQ(a0, v0 + 60);
    }
}

static void test_mp4_errors(void) {
    struct zdm d;
    ZD_CHECK_ERR(zdm_open_mp4(&d, fx, 3), ZD_EINVAL);
    build_mp4();
    /* corrupt: not an ftyp */
    fx[5] = 'X';
    ZD_CHECK_ERR(zdm_open_mp4(&d, fx, fxlen), ZD_EINVAL);
    fx[5] = 't';
    /* truncated file */
    ZD_CHECK_ERR(zdm_open_mp4(&d, fx, fxlen / 2), ZD_EINVAL);
}

static void test_webm_parse(void) {
    struct zdm d;
    int rc;
    const uint8_t *p;
    uint32_t sz;

    build_webm();
    rc = zdm_open_webm(&d, fx, fxlen);
    ZD_CHECK_EQ(rc, 0);
    ZD_CHECK_EQ(d.ntracks, 2);
    ZD_CHECK_EQ(d.tracks[0].codec, ZDM_CODEC_VP9);
    ZD_CHECK_EQ(d.tracks[0].kind, ZDM_KIND_VIDEO);
    ZD_CHECK_EQ(d.tracks[0].width, 320);
    ZD_CHECK_EQ(d.tracks[0].height, 240);
    ZD_CHECK_EQ(d.tracks[0].private_len, 4);
    ZD_CHECK_EQ(d.tracks[1].codec, ZDM_CODEC_OPUS);
    ZD_CHECK_EQ(d.tracks[1].kind, ZDM_KIND_AUDIO);
    ZD_CHECK_EQ(d.tracks[1].sample_rate, 48000);
    ZD_CHECK_EQ(d.tracks[1].channels, 2);
    ZD_CHECK_EQ(d.tracks[1].default_dur_us, 20000);

    /* 3 laced video + 1 audio + 2 fixed-laced video + 1 blockgroup video */
    ZD_CHECK_EQ(d.nsamples, 7);
    /* video Xiph lace: 3 frames sizes 3,4,5 keyframe */
    ZD_CHECK_EQ(d.samples[0].size, 3);
    ZD_CHECK_EQ(d.samples[1].size, 4);
    ZD_CHECK_EQ(d.samples[2].size, 5);
    ZD_CHECK_EQ(d.samples[0].pts_us, 0);
    ZD_CHECK_EQ(d.samples[0].keyframe, 1);
    ZD_CHECK_EQ(d.samples[1].keyframe, 1);
    /* audio */
    ZD_CHECK_EQ(d.samples[3].size, 6);
    ZD_CHECK_EQ(d.samples[3].track, 1);
    /* fixed lace video: cluster 100ms rel -2 -> 98 ms */
    ZD_CHECK_EQ(d.samples[4].pts_us, 98000);
    ZD_CHECK_EQ(d.samples[4].size, 4);
    ZD_CHECK_EQ(d.samples[5].size, 4);
    ZD_CHECK_EQ(d.samples[4].keyframe, 0);
    /* block group w/ ReferenceBlock: 104 ms, non-key */
    ZD_CHECK_EQ(d.samples[6].pts_us, 104000);
    ZD_CHECK_EQ(d.samples[6].keyframe, 0);
    ZD_CHECK_EQ(d.samples[6].size, 5);

    rc = zdm_read(&d, 0, &p, &sz);
    ZD_CHECK_EQ(rc, 0);
    ZD_CHECK_EQ(p[0], 'A');
    rc = zdm_read(&d, 2, &p, &sz);
    ZD_CHECK_EQ(rc, 0);
    ZD_CHECK_EQ(p[0], 'H'); /* A..L, frame 3 starts at H */
}

static void test_webm_errors(void) {
    struct zdm d;
    uint8_t tmp[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
    ZD_CHECK_ERR(zdm_open_webm(&d, tmp, 8), ZD_EINVAL);
    build_webm();
    ZD_CHECK_ERR(zdm_open_webm(&d, fx, fxlen / 2), ZD_EINVAL);
}

static void test_sniff(void) {
    struct zdm d;
    build_mp4();
    ZD_CHECK_EQ(zdm_open(&d, fx, fxlen), 0);
    ZD_CHECK_EQ(d.container, 0);
    build_webm();
    ZD_CHECK_EQ(zdm_open(&d, fx, fxlen), 0);
    ZD_CHECK_EQ(d.container, 1);
}

void zd_test_zdemux_suite(void) {
    test_mp4_parse();
    test_mp4_offsets();
    test_mp4_errors();
    test_webm_parse();
    test_webm_errors();
    test_sniff();
}
