/* zhttp3 tests — HTTP/3 framing + QPACK static-only (RFC 9114 / RFC 9220). */

#include "test_harness.h"
#include <zeroos/desktop/zhttp3.h>
#include <zeroos/desktop/zhpack.h>

/* Golden QPACK block: RIC=0 prefix, :method GET (static 17), :path
 * /index.html (name ref 1), :scheme https (static 23), :authority
 * example.com (name ref 0), x-test: 1 (literal name). */
static const uint8_t H3_GOLDEN_QPACK[40] = {
    0x00, 0x00, 0xd1, 0x51, 0x0b, 0x2f, 0x69, 0x6e, 0x64, 0x65,
    0x78, 0x2e, 0x68, 0x74, 0x6d, 0x6c, 0xd7, 0x50, 0x0b, 0x65,
    0x78, 0x61, 0x6d, 0x70, 0x6c, 0x65, 0x2e, 0x63, 0x6f, 0x6d,
    0x20, 0x06, 0x78, 0x2d, 0x74, 0x65, 0x73, 0x74, 0x01, 0x31
};

/* ---- frames ---- */
static void h3_frames(void) {
    static uint8_t b[512];
    struct zhttp3_frame f;
    uint32_t n, used;
    uint64_t x;

    /* DATA round trip incl. zero payload */
    n = zhttp3_frame_write(b, sizeof(b), ZHTTP3_FT_DATA, (const uint8_t *)"hi", 2);
    ZD_CHECK(n == 4);
    ZD_CHECK(b[0] == 0x00 && b[1] == 0x02);
    ZD_CHECK_OK(zhttp3_frame_parse(b, n, &f, &used));
    ZD_CHECK(f.type == ZHTTP3_FT_DATA && f.len == 2 && used == n);
    ZD_CHECK(f.payload[0] == 'h' && f.payload[1] == 'i');

    n = zhttp3_frame_write(b, sizeof(b), ZHTTP3_FT_DATA, NULL, 0);
    ZD_CHECK(n == 2);
    ZD_CHECK_OK(zhttp3_frame_parse(b, n, &f, &used));
    ZD_CHECK(f.len == 0 && used == 2);

    /* HEADERS with the golden block payload */
    n = zhttp3_frame_write(b, sizeof(b), ZHTTP3_FT_HEADERS, H3_GOLDEN_QPACK,
                           sizeof(H3_GOLDEN_QPACK));
    ZD_CHECK(n == 42 && b[0] == 0x01 && b[1] == 40);
    ZD_CHECK_OK(zhttp3_frame_parse(b, n, &f, &used));
    ZD_CHECK(f.type == ZHTTP3_FT_HEADERS && f.len == 40 && used == 42);

    /* 2-byte varint type (GOAWAY/MAX_PUSH_ID style ids) and 2-byte len */
    n = zhttp3_frame_write(b, sizeof(b), 0x1234, (const uint8_t *)"abcd", 4);
    ZD_CHECK(n == 7 && b[0] == 0x52 && b[1] == 0x34);
    ZD_CHECK_OK(zhttp3_frame_parse(b, n, &f, &used));
    ZD_CHECK(f.type == 0x1234 && f.len == 4 && used == 7);

    {
        static const uint8_t payload[70];
        n = zhttp3_frame_write(b, sizeof(b), ZHTTP3_FT_HEADERS, payload, 70);
        ZD_CHECK(n == 73 && b[1] == 0x40 && b[2] == 0x46); /* 2B len 70 */
        ZD_CHECK_OK(zhttp3_frame_parse(b, n, &f, &used));
        ZD_CHECK(f.len == 70 && used == 73);
    }

    (void)x;
}

/* ---- negative battery: frames ---- */
static void h3_frames_neg(void) {
    static uint8_t b[64];
    struct zhttp3_frame f;
    uint32_t used;

    /* empty */
    ZD_CHECK_ERR(zhttp3_frame_parse(b, 0, &f, &used), ZD_EINVAL);
    /* truncated type */
    b[0] = 0x40;
    ZD_CHECK_ERR(zhttp3_frame_parse(b, 1, &f, &used), ZD_EINVAL);
    /* type ok, truncated length */
    b[0] = 0x01;
    ZD_CHECK_ERR(zhttp3_frame_parse(b, 1, &f, &used), ZD_EINVAL);
    /* declared length overruns the buffer */
    b[0] = 0x00;
    b[1] = 0x08; /* len 8, only 2 bytes follow */
    b[2] = 'x';
    b[3] = 'y';
    ZD_CHECK_ERR(zhttp3_frame_parse(b, 4, &f, &used), ZD_EOVERFLOW);
    /* absurd length field (2^62) via 8-byte varint */
    b[1] = 0xc0;
    b[2] = 0x00;
    b[3] = 0x00;
    b[4] = 0x00;
    b[5] = 0x40;
    b[6] = 0x00;
    b[7] = 0x00;
    b[8] = 0x00;
    ZD_CHECK_ERR(zhttp3_frame_parse(b, 9, &f, &used), ZD_EOVERFLOW);
    /* unknown enum type is fine (extensible) — parse only */
    b[0] = 0x2e;
    b[1] = 0x00; /* len 0 */
    ZD_CHECK_OK(zhttp3_frame_parse(b, 2, &f, &used));
    /* short varint sequence at the end of the buffer */
    b[0] = 0x40;
    ZD_CHECK_ERR(zhttp3_frame_parse(b, 1, &f, &used), ZD_EINVAL);
}

/* ---- settings ---- */
static void h3_settings(void) {
    static uint8_t b[64];
    struct zhttp3_settings s;
    uint32_t n;

    n = zhttp3_settings_write0(b, sizeof(b));
    ZD_CHECK(n == 4 && b[0] == 0x01 && b[1] == 0x00 && b[2] == 0x07 &&
             b[3] == 0x00);
    ZD_CHECK_OK(zhttp3_settings_parse(&s, b, n));
    ZD_CHECK(s.qpack_max_table_capacity == 0 &&
             s.qpack_blocked_streams == 0 && s.max_field_section_size == 0);

    /* unknown odd ids ignored */
    {
        static const uint8_t p2[] = { 0x01, 0x00, 0x03, 0x05 };
        ZD_CHECK_OK(zhttp3_settings_parse(&s, p2, sizeof(p2)));
    }
    /* max field size accepted */
    {
        static const uint8_t p3[] = { 0x06, 0x40, 0x10 };
        ZD_CHECK_OK(zhttp3_settings_parse(&s, p3, sizeof(p3)));
        ZD_CHECK(s.max_field_section_size == 16);
    }
    /* non-zero table capacity = static-only violation */
    {
        static const uint8_t p4[] = { 0x01, 0x02 };
        ZD_CHECK_ERR(zhttp3_settings_parse(&s, p4, sizeof(p4)), ZD_EPERM);
    }
    /* non-zero blocked streams */
    {
        static const uint8_t p5[] = { 0x07, 0x01 };
        ZD_CHECK_ERR(zhttp3_settings_parse(&s, p5, sizeof(p5)), ZD_EPERM);
    }
    /* duplicate identifier */
    {
        static const uint8_t p6[] = { 0x01, 0x00, 0x01, 0x00 };
        ZD_CHECK_ERR(zhttp3_settings_parse(&s, p6, sizeof(p6)), ZD_EINVAL);
    }
    /* reserved even setting id = error */
    {
        static const uint8_t p7[] = { 0x02 };
        ZD_CHECK_ERR(zhttp3_settings_parse(&s, p7, sizeof(p7)), ZD_EINVAL);
    }
    /* truncated pair */
    {
        static const uint8_t p8[] = { 0x01 };
        ZD_CHECK_ERR(zhttp3_settings_parse(&s, p8, sizeof(p8)), ZD_EINVAL);
    }
}

/* ---- static table ---- */
static void h3_static(void) {
    struct zhttp3_qpair e;
    uint32_t idx;
    e = zhttp3_qstatic(17);
    ZD_CHECK(e.name_len == 7 && e.value_len == 3);
    ZD_CHECK(e.name[0] == ':' && e.value[0] == 'G');
    e = zhttp3_qstatic(98);
    ZD_CHECK(e.name_len == 15); /* x-frame-options */
    e = zhttp3_qstatic(99);
    ZD_CHECK(e.name == NULL && e.name_len == 0);
    ZD_CHECK_OK(zhttp3_qstatic_find((const uint8_t *)":method", 7,
                                    (const uint8_t *)"GET", 3, &idx));
    ZD_CHECK(idx == 17);
    ZD_CHECK_OK(zhttp3_qstatic_find_name((const uint8_t *)":path", 5, &idx));
    ZD_CHECK(idx == 1);
    ZD_CHECK_ERR(zhttp3_qstatic_find((const uint8_t *)":method", 7,
                                     (const uint8_t *)"TRACE", 5, &idx),
                 ZD_ENOENT);
    /* every entry is findable exactly */
    for (idx = 0; idx < 99; ++idx) {
        uint32_t j = 999;
        e = zhttp3_qstatic(idx);
        ZD_CHECK_OK(zhttp3_qstatic_find(e.name, e.name_len, e.value,
                                        e.value_len, &j));
        ZD_CHECK(j == idx);
    }
}

/* ---- QPACK round trip ---- */
static void h3_qpack_round(void) {
    static uint8_t b[512];
    struct zhttp3_qlist out;
    struct zhttp3_qpair h[5];
    int n;

    h[0].name = (const uint8_t *)":method"; h[0].name_len = 7;
    h[0].value = (const uint8_t *)"GET"; h[0].value_len = 3;
    h[1].name = (const uint8_t *)":path"; h[1].name_len = 5;
    h[1].value = (const uint8_t *)"/index.html"; h[1].value_len = 11;
    h[2].name = (const uint8_t *)":scheme"; h[2].name_len = 7;
    h[2].value = (const uint8_t *)"https"; h[2].value_len = 5;
    h[3].name = (const uint8_t *)":authority"; h[3].name_len = 10;
    h[3].value = (const uint8_t *)"example.com"; h[3].value_len = 11;
    h[4].name = (const uint8_t *)"x-test"; h[4].name_len = 6;
    h[4].value = (const uint8_t *)"1"; h[4].value_len = 1;

    n = zhttp3_qpack_encode(b, sizeof(b), h, 5);
    ZD_CHECK(n == (int)sizeof(H3_GOLDEN_QPACK));
    ZD_CHECK(zd_memcmp(b, H3_GOLDEN_QPACK, sizeof(H3_GOLDEN_QPACK)) == 0);

    n = zhttp3_qpack_decode(&out, H3_GOLDEN_QPACK, sizeof(H3_GOLDEN_QPACK));
    ZD_CHECK(n == 5);
    ZD_CHECK(out.count == 5);
    ZD_CHECK(out.hdrs[0].name_len == 7 && out.hdrs[0].value_len == 3);
    ZD_CHECK(zd_memcmp(out.hdrs[0].value, "GET", 3) == 0);
    ZD_CHECK(out.hdrs[1].value_len == 11 &&
             zd_memcmp(out.hdrs[1].value, "/index.html", 11) == 0);
    ZD_CHECK(out.hdrs[2].value_len == 5 &&
             zd_memcmp(out.hdrs[2].value, "https", 5) == 0);
    ZD_CHECK(out.hdrs[3].value_len == 11 &&
             zd_memcmp(out.hdrs[3].value, "example.com", 11) == 0);
    ZD_CHECK(out.hdrs[4].name_len == 6 &&
             zd_memcmp(out.hdrs[4].name, "x-test", 6) == 0);

    /* re-encode the decoded list: stable wire */
    {
        struct zhttp3_qpair e2[5];
        uint32_t i;
        for (i = 0; i < 5; ++i)
            e2[i] = out.hdrs[i];
        n = zhttp3_qpack_encode(b, sizeof(b), e2, 5);
        ZD_CHECK(n == (int)sizeof(H3_GOLDEN_QPACK));
        ZD_CHECK(zd_memcmp(b, H3_GOLDEN_QPACK, sizeof(H3_GOLDEN_QPACK)) == 0);
    }

    /* static-only indexed block: :method GET + :status 200 */
    {
        static const uint8_t ib[4] = { 0x00, 0x00, 0xd1, 0xd9 }; /* 17, 25 */
        n = zhttp3_qpack_decode(&out, ib, sizeof(ib));
        ZD_CHECK(n == 2 && out.hdrs[1].value_len == 3);
        ZD_CHECK(zd_memcmp(out.hdrs[1].value, "200", 3) == 0);
    }

    /* all-static-table exact encode collapses to indexed form */
    {
        struct zhttp3_qpair one;
        one.name = (const uint8_t *)":status"; one.name_len = 7;
        one.value = (const uint8_t *)"404"; one.value_len = 3;
        n = zhttp3_qpack_encode(b, sizeof(b), &one, 1);
        ZD_CHECK(n == 3 && b[2] == 0xdb); /* 0xc0|27 */
    }
}

/* ---- QPACK negative battery ---- */
static void h3_qpack_neg(void) {
    struct zhttp3_qlist out;
    static uint8_t b[64];

    /* empty */
    ZD_CHECK_ERR(zhttp3_qpack_decode(&out, b, 0), ZD_EINVAL);
    /* just the prefix = zero headers */
    {
        static const uint8_t p[2] = { 0x00, 0x00 };
        ZD_CHECK(zhttp3_qpack_decode(&out, p, 2) == 0);
    }
    /* truncated prefix */
    {
        static const uint8_t p[1] = { 0x00 };
        ZD_CHECK_ERR(zhttp3_qpack_decode(&out, p, 1), ZD_EINVAL);
    }
    /* non-zero Required Insert Count = must-block = policy violation */
    {
        static const uint8_t p[3] = { 0x03, 0x00, 0xc0 };
        ZD_CHECK_ERR(zhttp3_qpack_decode(&out, p, 3), ZD_EPERM);
    }
    /* non-zero delta base */
    {
        static const uint8_t p[3] = { 0x00, 0x01, 0xc0 };
        ZD_CHECK_ERR(zhttp3_qpack_decode(&out, p, 3), ZD_EPERM);
    }
    /* dynamic indexed reference (T=0) */
    {
        static const uint8_t p[3] = { 0x00, 0x00, 0x80 };
        ZD_CHECK_ERR(zhttp3_qpack_decode(&out, p, 3), ZD_EPERM);
    }
    /* dynamic literal name reference (T=0) */
    {
        static const uint8_t p[5] = { 0x00, 0x00, 0x40, 0x01, 0x31 };
        ZD_CHECK_ERR(zhttp3_qpack_decode(&out, p, 5), ZD_EPERM);
    }
    /* post-base indexed / literal prefixes */
    {
        static const uint8_t p1[3] = { 0x00, 0x00, 0x10 };
        static const uint8_t p2[3] = { 0x00, 0x00, 0x00 };
        ZD_CHECK_ERR(zhttp3_qpack_decode(&out, p1, 3), ZD_EPERM);
        ZD_CHECK_ERR(zhttp3_qpack_decode(&out, p2, 3), ZD_EPERM);
    }
    /* truncated indexed escape */
    {
        static const uint8_t p[3] = { 0x00, 0x00, 0xff };
        ZD_CHECK_ERR(zhttp3_qpack_decode(&out, p, 3), ZD_EINVAL);
    }
    /* static index out of range */
    {
        static const uint8_t p[4] = { 0x00, 0x00, 0xff, 0x22 }; /* 63+34=97? */
        /* 0xff => idx 63 + continuation 0x22 => 63+34 = 97 -> valid; build 99 */
        static const uint8_t q[4] = { 0x00, 0x00, 0xff, 0x24 }; /* 63+36=99 */
        ZD_CHECK(zhttp3_qpack_decode(&out, p, 4) == 1);
        ZD_CHECK_ERR(zhttp3_qpack_decode(&out, q, 4), ZD_EOVERFLOW);
    }
    /* declared string length overruns */
    {
        static const uint8_t p[6] = { 0x00, 0x00, 0x20, 0x0a, 0x61, 0x62 };
        ZD_CHECK_ERR(zhttp3_qpack_decode(&out, p, 6), ZD_EINVAL);
    }
    /* huffman garbage */
    {
        static const uint8_t p[5] = { 0x00, 0x00, 0x20, 0x81, 0xff };
        ZD_CHECK_ERR(zhttp3_qpack_decode(&out, p, 5), ZD_EINVAL);
    }
    /* absurd header count (33 > ZHTTP3_MAX_HEADERS) */
    {
        uint32_t i;
        for (i = 0; i < 40; ++i) {
            b[2 + i] = 0xd1; /* :method GET x40 */
        }
        b[0] = 0x00;
        b[1] = 0x00;
        ZD_CHECK_ERR(zhttp3_qpack_decode(&out, b, 2 + 40), ZD_EOVERFLOW);
    }
    /* name-ref literal with index out of range */
    {
        static const uint8_t p[5] = { 0x00, 0x00, 0x5f, 0x61, 0x01 };
        /* 0x5f: T=1, idx 15+0x61 = 112 -> out of range */
        ZD_CHECK_ERR(zhttp3_qpack_decode(&out, p, 5), ZD_EOVERFLOW);
    }
    /* empty name is legal for literals? name len 0 -> accepted but lenient */
    {
        static const uint8_t p[5] = { 0x00, 0x00, 0x20, 0x00, 0x00 };
        ZD_CHECK(zhttp3_qpack_decode(&out, p, 5) == 1);
    }
}

/* ---- huffman string decode path (via zhpack table) ---- */
static void h3_qpack_huff(void) {
    static uint8_t enc[64], blk[64], dec[64];
    struct zhttp3_qlist out;
    uint32_t hn, off = 0, i;
    int n;

    hn = (uint32_t)zhpack_huff_encode(enc, sizeof(enc),
                                      (const uint8_t *)"example.com", 11);
    ZD_CHECK(hn > 0 && hn < 11);
    /* literal-name block with a huffman VALUE */
    blk[off++] = 0x00;
    blk[off++] = 0x00;
    blk[off++] = 0x20;                       /* literal, literal name */
    blk[off++] = 0x0a;                       /* name len 10 plain */
    for (i = 0; i < 10; ++i)
        blk[off++] = (uint8_t)(":authority"[i]);
    blk[off++] = (uint8_t)(0x80u | hn);      /* huffman value */
    for (i = 0; i < hn; ++i)
        blk[off++] = enc[i];
    n = zhttp3_qpack_decode(&out, blk, off);
    ZD_CHECK(n == 1);
    ZD_CHECK(out.hdrs[0].value_len == 11 &&
             zd_memcmp(out.hdrs[0].value, "example.com", 11) == 0);
    (void)dec;
}

/* ---- unidirectional stream types ---- */
static void h3_uni(void) {
    uint32_t off = 0;
    static const uint8_t c1[1] = { 0x00 };
    static const uint8_t c2[1] = { 0x02 };
    static const uint8_t c3[1] = { 0x03 };
    static const uint8_t c4[2] = { 0x40, 0x01 }; /* push 0x01 2-byte varint */
    ZD_CHECK(zhttp3_uni_type(c1, 1, &off) == ZHTTP3_STREAM_CONTROL &&
             off == 1);
    ZD_CHECK(zhttp3_uni_type(c2, 1, &off) == ZHTTP3_STREAM_QPACK_ENC &&
             off == 1);
    ZD_CHECK(zhttp3_uni_type(c3, 1, &off) == ZHTTP3_STREAM_QPACK_DEC &&
             off == 1);
    ZD_CHECK(zhttp3_uni_type(c4, 2, &off) == ZHTTP3_STREAM_PUSH && off == 2);
    ZD_CHECK_ERR(zhttp3_uni_type(c4, 1, &off), ZD_EINVAL);
}

void zd_test_zhttp3_suite(void) {
    ZD_RUN(h3_frames);
    ZD_RUN(h3_frames_neg);
    ZD_RUN(h3_settings);
    ZD_RUN(h3_static);
    ZD_RUN(h3_qpack_round);
    ZD_RUN(h3_qpack_neg);
    ZD_RUN(h3_qpack_huff);
    ZD_RUN(h3_uni);
}
