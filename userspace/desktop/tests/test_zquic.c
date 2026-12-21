/* QUIC v1 packet primitives (zquic).  Known-answer tests come from RFC 9000
 * appendix A.1 (varints) and RFC 9001 appendix A (Initial keys, client and
 * server Initial packets).  The client packet is checked byte for byte in both
 * directions; the RFC packet numbers and plaintext lengths are checked too. */

#include <zeroos/desktop/zquic.h>
#include "test_harness.h"

static uint8_t g_pkt[1400];
static uint8_t g_pt[1400];
static uint8_t g_ref[1400];

static int hexval(char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    return -1;
}

/* Decodes an even-length hex string (no spaces) into out; returns the byte
 * count, or -1 on malformed input or overflow. */
static int hex2bin(const char *hex, uint8_t *out, size_t cap) {
    size_t n = zd_str_length(hex), i;
    if (n % 2 != 0 || n / 2 > cap)
        return -1;
    for (i = 0; i < n; i += 2) {
        int hi = hexval(hex[i]), lo = hexval(hex[i + 1]);
        if (hi < 0 || lo < 0)
            return -1;
        out[i / 2] = (uint8_t)((hi << 4) | lo);
    }
    return (int)(n / 2);
}

/* RFC 9001 A.2 client Initial: unprotected header (without packet number) */
static const char CLIENT_HDR[] = "c300000001088394c8f03e5157080000449e";
/* the first 245 bytes of the CRYPTO frame payload; the rest is PADDING (0x00) */
static const char CLIENT_PT_PREFIX[] =
    "060040f1010000ed0303ebf8fa56f12939b9584a3896472ec40bb863cfd3e868"
    "04fe3a47f06a2b69484c00000413011302010000c000000010000e00000b6578"
    "616d706c652e636f6dff01000100000a00080006001d00170018001000070005"
    "04616c706e0005000501000000000033"
    "00260024001d00209370b2c9caa47fbabaf4559fedba753de171fa71f50f1ce1"
    "5d43e994ec74d748002b000302030400"
    "0d0010000e0403050306030203080408050806002d00020101001c0002400100"
    "3900320408ffffffffffffffff05048000ffff07048000ffff08011001048000"
    "75300901100f088394c8f03e51570806048000ffff";
/* RFC 9001 A.2 protected client Initial, 1200 bytes; packet number 2 */
static const char CLIENT_PKT[] =
    "c000000001088394c8f03e5157080000449e7b9aec34d1b1c98dd7689fb8ec11"
    "d242b123dc9bd8bab936b47d92ec356c0bab7df5976d27cd449f63300099f399"
    "1c260ec4c60d17b31f8429157bb35a1282a643a8d2262cad67500cadb8e7378c"
    "8eb7539ec4d4905fed1bee1fc8aafba17c750e2c7ace01e6005f80fcb7df6212"
    "30c83711b39343fa028cea7f7fb5ff89eac2308249a02252155e2347b63d58c5"
    "457afd84d05dfffdb20392844ae812154682e9cf012f9021a6f0be17ddd0c208"
    "4dce25ff9b06cde535d0f920a2db1bf362c23e596d11a4f5a6cf3948838a3aec"
    "4e15daf8500a6ef69ec4e3feb6b1d98e610ac8b7ec3faf6ad760b7bad1db4ba3"
    "485e8a94dc250ae3fdb41ed15fb6a8e5eba0fc3dd60bc8e30c5c4287e53805db"
    "059ae0648db2f64264ed5e39be2e20d82df566da8dd5998ccabdae053060ae6c"
    "7b4378e846d29f37ed7b4ea9ec5d82e7961b7f25a9323851f681d582363aa5f8"
    "9937f5a67258bf63ad6f1a0b1d96dbd4faddfcefc5266ba6611722395c906556"
    "be52afe3f565636ad1b17d508b73d8743eeb524be22b3dcbc2c7468d54119c74"
    "68449a13d8e3b95811a198f3491de3e7fe942b330407abf82a4ed7c1b311663a"
    "c69890f4157015853d91e923037c227a33cdd5ec281ca3f79c44546b9d90ca00"
    "f064c99e3dd97911d39fe9c5d0b23a229a234cb36186c4819e8b9c5927726632"
    "291d6a418211cc2962e20fe47feb3edf330f2c603a9d48c0fcb5699dbfe58964"
    "25c5bac4aee82e57a85aaf4e2513e4f05796b07ba2ee47d80506f8d2c25e50fd"
    "14de71e6c418559302f939b0e1abd576f279c4b2e0feb85c1f28ff18f58891ff"
    "ef132eef2fa09346aee33c28eb130ff28f5b766953334113211996d20011a198"
    "e3fc433f9f2541010ae17c1bf202580f6047472fb36857fe843b19f5984009dd"
    "c324044e847a4f4a0ab34f719595de37252d6235365e9b84392b061085349d73"
    "203a4a13e96f5432ec0fd4a1ee65accdd5e3904df54c1da510b0ff20dcc0c77f"
    "cb2c0e0eb605cb0504db87632cf3d8b4dae6e705769d1de354270123cb11450e"
    "fc60ac47683d7b8d0f811365565fd98c4c8eb936bcab8d069fc33bd801b03ade"
    "a2e1fbc5aa463d08ca19896d2bf59a071b851e6c239052172f296bfb5e724047"
    "90a2181014f3b94a4e97d117b438130368cc39dbb2d198065ae3986547926cd2"
    "162f40a29f0c3c8745c0f50fba3852e566d44575c29d39a03f0cda721984b6f4"
    "40591f355e12d439ff150aab7613499dbd49adabc8676eef023b15b65bfc5ca0"
    "6948109f23f350db82123535eb8a7433bdabcb909271a6ecbcb58b936a88cd4e"
    "8f2e6ff5800175f113253d8fa9ca8885c2f552e657dc603f252e1a8e308f76f0"
    "be79e2fb8f5d5fbbe2e30ecadd220723c8c0aea8078cdfcb3868263ff8f09400"
    "54da48781893a7e49ad5aff4af300cd804a6b6279ab3ff3afb64491c85194aab"
    "760d58a606654f9f4400e8b38591356fbf6425aca26dc85244259ff2b19c41b9"
    "f96f3ca9ec1dde434da7d2d392b905ddf3d1f9af93d1af5950bd493f5aa731b4"
    "056df31bd267b6b90a079831aaf579be0a39013137aac6d404f518cfd4684064"
    "7e78bfe706ca4cf5e9c5453e9f7cfd2b8b4c8d169a44e55c88d4a9a7f9474241"
    "e221af44860018ab0856972e194cd934";
/* RFC 9001 A.3 server Initial: unprotected header, packet number 1 */
static const char SERVER_HDR[] = "c1000000010008f067a5502a4262b5004075";
static const char SERVER_PT[] =
    "02000000000600405a020000560303eefce7f7b37ba1d1632e96677825ddf739"
    "88cfc79825df566dc5430b9a045a1200130100002e00330024001d00209d3c94"
    "0d89690b84d08a60993c144eca684d1081287c834d5311bcf32bb9da1a002b00"
    "020304";
static const char SERVER_PKT[] =
    "cf000000010008f067a5502a4262b5004075c0d95a482cd0991cd25b0aac406a"
    "5816b6394100f37a1c69797554780bb38cc5a99f5ede4cf73c3ec2493a1839b3"
    "dbcba3f6ea46c5b7684df3548e7ddeb9c3bf9c73cc3f3bded74b562bfb19fb84"
    "022f8ef4cdd93795d77d06edbb7aaf2f58891850abbdca3d20398c276456cbc4"
    "2158407dd074ee";

static const char DCID_HEX[] = "8394c8f03e515708";

static void test_varint(void) {
    uint64_t v = 0;
    int n;
    uint8_t b[8];
    /* RFC 9000 appendix A.1 sample encodings */
    n = hex2bin("c2197c5eff14e88c", b, sizeof(b));
    ZD_CHECK(n == 8 && zquic_varint_get(b, 8, &v) == 8 && v == 151288809941952652ull);
    n = hex2bin("9d7f3e7d", b, sizeof(b));
    ZD_CHECK(n == 4 && zquic_varint_get(b, 4, &v) == 4 && v == 494878333ull);
    n = hex2bin("7bbd", b, sizeof(b));
    ZD_CHECK(n == 2 && zquic_varint_get(b, 2, &v) == 2 && v == 15293ull);
    n = hex2bin("25", b, sizeof(b));
    ZD_CHECK(n == 1 && zquic_varint_get(b, 1, &v) == 1 && v == 37ull);
    n = hex2bin("4025", b, sizeof(b));
    ZD_CHECK(n == 2 && zquic_varint_get(b, 2, &v) == 2 && v == 37ull);
    /* truncated input is reported as incomplete, not as an error */
    ZD_CHECK(zquic_varint_get(b, 0, &v) == 0);
    n = hex2bin("c2197c5eff14e88c", b, sizeof(b));
    ZD_CHECK(zquic_varint_get(b, 1, &v) == 0 && zquic_varint_get(b, 7, &v) == 0);
    /* encoding uses the shortest form */
    ZD_CHECK(zquic_varint_size(63) == 1 && zquic_varint_size(64) == 2);
    ZD_CHECK(zquic_varint_size(16383) == 2 && zquic_varint_size(16384) == 4);
    ZD_CHECK(zquic_varint_size((1ull << 30) - 1) == 4 && zquic_varint_size(1ull << 30) == 8);
    ZD_CHECK(zquic_varint_size(ZQUIC_VARINT_MAX) == 8);
    ZD_CHECK(zquic_varint_size(ZQUIC_VARINT_MAX + 1) == -ZD_EINVAL);
    ZD_CHECK(zquic_varint_put(b, sizeof(b), 151288809941952652ull) == 8);
    ZD_CHECK(zd_memcmp(b, "\xc2\x19\x7c\x5e\xff\x14\xe8\x8c", 8) == 0);
    ZD_CHECK(zquic_varint_put(b, 1, 64) == -ZD_EOVERFLOW);
    ZD_CHECK(zquic_varint_put(b, sizeof(b), 37) == 1 && b[0] == 0x25);
    ZD_CHECK(zquic_varint_put(b, sizeof(b), ZQUIC_VARINT_MAX + 1) == -ZD_EINVAL);
}

static void test_initial_keys(void) {
    uint8_t secret[32], want[32];
    struct zquic_keys k;
    int n = hex2bin(DCID_HEX, g_pkt, sizeof(g_pkt));
    ZD_CHECK(n == 8);
    /* RFC 9001 A.1 client_initial_secret */
    ZD_CHECK_OK(zquic_initial_secret(secret, g_pkt, 8, 1));
    ZD_CHECK(hex2bin("c00cf151ca5be075ed0ebfb5c80323c42d6b7db67881289af4008f1f6c357aea", want, 32) == 32);
    ZD_CHECK(zd_memcmp(secret, want, 32) == 0);
    /* RFC 9001 A.1 server_initial_secret */
    ZD_CHECK_OK(zquic_initial_secret(secret, g_pkt, 8, 0));
    ZD_CHECK(hex2bin("3c199828fd139efd216c155ad844cc81fb82fa8d7446fa7d78be803acdda951b", want, 32) == 32);
    ZD_CHECK(zd_memcmp(secret, want, 32) == 0);
    /* argument checks */
    ZD_CHECK_ERR(zquic_initial_secret(secret, g_pkt, 0, 1), ZD_EINVAL);
    ZD_CHECK_ERR(zquic_initial_secret(secret, g_pkt, 21, 1), ZD_EINVAL);
    ZD_CHECK_OK(zquic_initial_secret(secret, g_pkt, 8, 1));
    ZD_CHECK_OK(zquic_keys_from_secret(&k, secret));
    ZD_CHECK_ERR(zquic_keys_from_secret(&k, NULL), ZD_EINVAL);
}

static void test_client_initial(void) {
    uint8_t secret[32], hdr[32], pt[1162];
    struct zquic_keys k;
    int hl, n, plen;
    uint64_t pn = 0;
    size_t pn_off = 0, pkt_len = 0, out_len = 0;
    uint8_t type = 9;
    ZD_CHECK_OK(zquic_initial_secret(secret, (const uint8_t *)"\x83\x94\xc8\xf0\x3e\x51\x57\x08", 8, 1));
    ZD_CHECK_OK(zquic_keys_from_secret(&k, secret));

    hl = hex2bin(CLIENT_HDR, hdr, sizeof(hdr));
    ZD_CHECK(hl == 18);
    /* plaintext: CRYPTO frame prefix followed by PADDING to 1162 bytes */
    plen = hex2bin(CLIENT_PT_PREFIX, pt, sizeof(pt));
    ZD_CHECK(plen == 245);
    zd_memset(pt + plen, 0, 1162 - plen);

    /* protect: must reproduce the RFC packet exactly */
    n = zquic_protect(&k, hdr, hl, 2, 4, pt, 1162, g_pkt, sizeof(g_pkt));
    ZD_CHECK(n == 1200);
    ZD_CHECK(hex2bin(CLIENT_PKT, g_ref, sizeof(g_ref)) == 1200);
    ZD_CHECK(zd_memcmp(g_pkt, g_ref, 1200) == 0);

    /* parse the long header, then unprotect the RFC packet */
    ZD_CHECK(zquic_parse_long(g_ref, 1200, &type, &pn_off, &pkt_len) == 1);
    ZD_CHECK(type == 0 && pn_off == 18 && pkt_len == 1200);
    ZD_CHECK(zquic_parse_long(g_ref, 1199, &type, &pn_off, &pkt_len) == 0);
    ZD_CHECK(hex2bin(CLIENT_PKT, g_pkt, sizeof(g_pkt)) == 1200);
    ZD_CHECK_OK(zquic_unprotect(&k, g_pkt, 1200, pn_off, 0, &pn, g_pt, sizeof(g_pt), &out_len));
    ZD_CHECK(pn == 2 && out_len == 1162);
    ZD_CHECK(zd_memcmp(g_pt, pt, 1162) == 0);

    /* tampering with the ciphertext or the header must fail authentication */
    ZD_CHECK(hex2bin(CLIENT_PKT, g_pkt, sizeof(g_pkt)) == 1200);
    g_pkt[1199] ^= 1;
    ZD_CHECK_ERR(zquic_unprotect(&k, g_pkt, 1200, pn_off, 0, &pn, g_pt, sizeof(g_pt), &out_len), ZD_EPERM);
    ZD_CHECK(hex2bin(CLIENT_PKT, g_pkt, sizeof(g_pkt)) == 1200);
    g_pkt[0] ^= 0x01; /* low bits change the packet number length */
    ZD_CHECK(zquic_unprotect(&k, g_pkt, 1200, pn_off, 0, &pn, g_pt, sizeof(g_pt), &out_len) != 0);
}

static void test_server_initial(void) {
    uint8_t secret[32], hdr[32];
    struct zquic_keys k;
    int hl, n;
    uint64_t pn = 0;
    size_t pn_off = 0, pkt_len = 0, out_len = 0;
    uint8_t type = 9;
    ZD_CHECK_OK(zquic_initial_secret(secret, (const uint8_t *)"\x83\x94\xc8\xf0\x3e\x51\x57\x08", 8, 0));
    ZD_CHECK_OK(zquic_keys_from_secret(&k, secret));
    hl = hex2bin(SERVER_HDR, hdr, sizeof(hdr));
    ZD_CHECK(hl == 18);
    /* the server packet has a 2-byte packet number (pn 1) and 99 plaintext bytes */
    n = hex2bin(SERVER_PT, g_ref, sizeof(g_ref));
    ZD_CHECK(n == 99);
    n = zquic_protect(&k, hdr, hl, 1, 2, g_ref, 99, g_pkt, sizeof(g_pkt));
    ZD_CHECK(n == 135);
    ZD_CHECK(hex2bin(SERVER_PKT, g_ref + 200, sizeof(g_ref) - 200) == 135);
    ZD_CHECK(zd_memcmp(g_pkt, g_ref + 200, 135) == 0);

    ZD_CHECK(hex2bin(SERVER_PKT, g_pkt, sizeof(g_pkt)) == 135);
    ZD_CHECK(zquic_parse_long(g_pkt, 135, &type, &pn_off, &pkt_len) == 1);
    ZD_CHECK(type == 0 && pn_off == 18 && pkt_len == 135);
    ZD_CHECK_OK(zquic_unprotect(&k, g_pkt, 135, pn_off, 0, &pn, g_pt, sizeof(g_pt), &out_len));
    ZD_CHECK(pn == 1 && out_len == 99);
    ZD_CHECK(zd_memcmp(g_pt, g_ref, 99) == 0);
}

static void test_protect_limits(void) {
    static const uint8_t hdr[18] = {0xc3, 0, 0, 0, 1, 8, 1, 2, 3, 4, 5, 6, 7, 8, 0, 0, 0x44, 0x9e};
    uint8_t pt[64];
    struct zquic_keys k;
    uint8_t secret[32];
    size_t cap_small = 40;
    ZD_CHECK_OK(zquic_initial_secret(secret, (const uint8_t *)"\x83\x94\xc8\xf0\x3e\x51\x57\x08", 8, 1));
    ZD_CHECK_OK(zquic_keys_from_secret(&k, secret));
    zd_memset(pt, 0, sizeof(pt));
    /* header protection sample needs 4 bytes of packet number + payload */
    ZD_CHECK_ERR(zquic_protect(&k, hdr, 18, 0, 1, pt, 2, g_pkt, sizeof(g_pkt)), ZD_EINVAL);
    ZD_CHECK(zquic_protect(&k, hdr, 18, 0, 1, pt, 3, g_pkt, sizeof(g_pkt)) == 18 + 1 + 3 + 16);
    ZD_CHECK_ERR(zquic_protect(&k, hdr, 18, 0, 0, pt, 20, g_pkt, sizeof(g_pkt)), ZD_EINVAL);
    ZD_CHECK_ERR(zquic_protect(&k, hdr, 18, 0, 5, pt, 20, g_pkt, sizeof(g_pkt)), ZD_EINVAL);
    ZD_CHECK_ERR(zquic_protect(&k, hdr, 18, 0, 2, pt, 20, g_pkt, cap_small), ZD_EOVERFLOW);
    ZD_CHECK(zquic_protect(&k, hdr, 18, 0, 2, pt, 20, g_pkt, 18 + 2 + 20 + 16) == 56);
    ZD_CHECK_ERR(zquic_protect(&k, NULL, 18, 0, 2, pt, 20, g_pkt, sizeof(g_pkt)), ZD_EINVAL);
}

static void test_packet_number_recovery(void) {
    /* RFC 9000 appendix A.3: the full packet number 0xa82f9b32 sent as 2 bytes
     * is recovered from expected 0xa82f30ea; the nonce must use the full value */
    static const uint8_t hdr[18] = {0xc1, 0, 0, 0, 1, 0, 8, 0xf0, 0x67, 0xa5, 0x50, 0x2a, 0x42, 0x62, 0xb5, 0, 0x40, 0x75};
    uint8_t secret[32], pt[64];
    struct zquic_keys k;
    uint64_t pn = 0;
    size_t out_len = 0;
    int n;
    ZD_CHECK_OK(zquic_initial_secret(secret, (const uint8_t *)"\x83\x94\xc8\xf0\x3e\x51\x57\x08", 8, 0));
    ZD_CHECK_OK(zquic_keys_from_secret(&k, secret));
    zd_memset(pt, 0x41, sizeof(pt));
    n = zquic_protect(&k, hdr, 18, 0xa82f9b32ull, 2, pt, 40, g_pkt, sizeof(g_pkt));
    ZD_CHECK(n == 18 + 2 + 40 + 16);
    ZD_CHECK_OK(zquic_unprotect(&k, g_pkt, (size_t)n, 18, 0xa82f30eaull, &pn, g_pt, sizeof(g_pt), &out_len));
    ZD_CHECK(pn == 0xa82f9b32ull && out_len == 40);
    ZD_CHECK(zd_memcmp(g_pt, pt, 40) == 0);
    /* an expected value far away decodes a different packet number: the AEAD fails */
    n = zquic_protect(&k, hdr, 18, 0xa82f9b32ull, 2, pt, 40, g_pkt, sizeof(g_pkt));
    ZD_CHECK_ERR(zquic_unprotect(&k, g_pkt, (size_t)n, 18, 0x12340000ull, &pn, g_pt, sizeof(g_pt), &out_len), ZD_EPERM);
}

static void test_parse_rejects(void) {
    uint8_t type = 0;
    size_t off = 0, len = 0;
    uint8_t bad[32];
    zd_memset(bad, 0, sizeof(bad));
    /* fixed bit clear */
    bad[0] = 0x80;
    ZD_CHECK_ERR(zquic_parse_long(bad, 20, &type, &off, &len), ZD_EINVAL);
    /* unsupported version */
    bad[0] = 0xc0; bad[4] = 2;
    ZD_CHECK_ERR(zquic_parse_long(bad, 20, &type, &off, &len), ZD_EINVAL);
    /* Retry packets are not supported in this slice */
    bad[0] = 0xf0; bad[4] = 1;
    ZD_CHECK_ERR(zquic_parse_long(bad, 20, &type, &off, &len), ZD_EINVAL);
    /* connection ID longer than 20 bytes */
    bad[0] = 0xc0; bad[4] = 1; bad[5] = 21;
    ZD_CHECK_ERR(zquic_parse_long(bad, 30, &type, &off, &len), ZD_EINVAL);
    /* short input is incomplete, not an error */
    ZD_CHECK(zquic_parse_long(bad, 3, &type, &off, &len) == 0);
}

void zd_test_zquic_suite(void) {
    ZD_RUN(test_varint);
    ZD_RUN(test_initial_keys);
    ZD_RUN(test_client_initial);
    ZD_RUN(test_server_initial);
    ZD_RUN(test_protect_limits);
    ZD_RUN(test_packet_number_recovery);
    ZD_RUN(test_parse_rejects);
}
