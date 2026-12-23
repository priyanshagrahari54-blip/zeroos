/* TLS 1.3 client engine.  See ztls13.h for scope and usage. */

#include <zeroos/desktop/ztls13.h>
#include <zeroos/desktop/zx25519.h>
#include <zeroos/desktop/zaes_gcm.h>
#include <zeroos/desktop/zrsa.h>
#include <zeroos/desktop/zecdsa.h>

#define HS_CLIENT_HELLO 1
#define HS_SERVER_HELLO 2
#define HS_ENCRYPTED_EXTENSIONS 8
#define HS_CERTIFICATE 11
#define HS_CERT_VERIFY 15
#define HS_FINISHED 20

#define SIG_RSA_PSS_RSAE_SHA256 0x0804
#define SIG_RSA_PSS_RSAE_SHA384 0x0805
#define SIG_ECDSA_SECP256R1_SHA256 0x0403
#define SIG_ECDSA_SECP384R1_SHA384 0x0503
#define GROUP_X25519 0x001d
#define SUITE_AES128_GCM_SHA256 0x1301
#define EXT_SERVER_NAME 0
#define EXT_SUPPORTED_GROUPS 10
#define EXT_SIGNATURE_ALGORITHMS 13
#define EXT_SUPPORTED_VERSIONS 43
#define EXT_KEY_SHARE 51

/* RFC 8446 section 4.1.3: the fixed HelloRetryRequest random. */
static const uint8_t HRR_RANDOM[32] = {
    0xcf, 0x21, 0xad, 0x74, 0xe5, 0x9a, 0x61, 0x11, 0xbe, 0x1d, 0x8c, 0x02, 0x1e, 0x65, 0xb8, 0x91,
    0xc2, 0xa2, 0x11, 0x16, 0x7a, 0xbb, 0x8c, 0x5e, 0x07, 0x9e, 0x09, 0xe2, 0xc8, 0xa8, 0x33, 0x9c};

static const uint8_t ZERO32[32];

static void put16(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void put24(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 16);
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)v;
}

static uint32_t get16(const uint8_t *p) { return ((uint32_t)p[0] << 8) | p[1]; }
static uint32_t get24(const uint8_t *p) { return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2]; }

/* HKDF-Expand-Label (RFC 8446 section 7.1). */
static int expand_label(uint8_t *out, size_t out_len, const uint8_t secret[32],
                        const char *label, const uint8_t *ctx, size_t ctx_len) {
    uint8_t info[2 + 1 + 6 + 12 + 1 + ZSHA256_DIGEST];
    size_t lab = zd_str_length(label), n = 0, i;
    if (lab > 12 || ctx_len > ZSHA256_DIGEST)
        return -ZD_EINVAL;
    put16(info, (uint32_t)out_len);
    info[2] = (uint8_t)(6 + lab);
    zd_memcpy(info + 3, "tls13 ", 6);
    for (i = 0; i < lab; ++i)
        info[9 + i] = (uint8_t)label[i];
    n = 9 + lab;
    info[n++] = (uint8_t)ctx_len;
    if (ctx_len)
        zd_memcpy(info + n, ctx, ctx_len);
    n += ctx_len;
    return zhkdf_expand(secret, info, n, out, out_len);
}

static int derive_secret(uint8_t out[32], const uint8_t secret[32], const char *label,
                         const uint8_t th[32]) {
    return expand_label(out, 32, secret, label, th, 32);
}

static uint8_t *transcript_hash(const struct zsha256 *t, uint8_t out[32]) {
    struct zsha256 copy = *t;
    zsha256_final(&copy, out);
    return out;
}

static void add_transcript(struct ztls13_conn *c, const uint8_t *msg, uint32_t len) {
    zsha256_update(&c->transcript, msg, len);
}

static void wipe(void *p, size_t n) {
    volatile uint8_t *v = (volatile uint8_t *)p;
    while (n--)
        *v++ = 0;
}

static int fail(struct ztls13_conn *c, int err) {
    c->state = ZTLS13_FAILED;
    wipe(c->x_priv, sizeof(c->x_priv));
    wipe(c->hs_secret, sizeof(c->hs_secret));
    wipe(c->c_hs_traffic, sizeof(c->c_hs_traffic));
    wipe(c->s_hs_traffic, sizeof(c->s_hs_traffic));
    return err;
}

int ztls13_client_init(struct ztls13_conn *c, const char *host,
                       const uint8_t *ca_pool, uint32_t ca_len,
                       uint32_t now_unix, const uint8_t entropy[64]) {
    size_t hl;
    if (!c || !host || !ca_pool || !entropy)
        return -ZD_EINVAL;
    hl = zd_str_length(host);
    if (hl == 0 || hl > ZTLS13_HOST_MAX || host[hl - 1] == '.')
        return -ZD_EINVAL;
    zd_memset(c, 0, sizeof(*c));
    zd_memcpy(c->host, host, hl);
    c->host[hl] = '\0';
    c->ca_pool = ca_pool;
    c->ca_len = ca_len;
    c->now = now_unix;
    zd_memcpy(c->client_random, entropy, 32);
    zd_memcpy(c->x_priv, entropy + 32, 32);
    if (zx25519_base(c->x_pub, c->x_priv) != 0)
        return -ZD_EINVAL;
    c->state = ZTLS13_INIT;
    return 0;
}

int ztls13_client_hello(struct ztls13_conn *c, uint8_t *out, uint32_t cap) {
    uint8_t *p, *body, *exts, *ext_len_at;
    uint32_t hl = (uint32_t)zd_str_length(c->host), body_len, total;
    if (!c || !out)
        return -ZD_EINVAL;
    if (c->state != ZTLS13_INIT)
        return -ZD_ESTATE;
    if (cap < ZTLS13_CH_MAX)
        return -ZD_EOVERFLOW;

    /* record header (legacy version 0x0301 for the first record) */
    out[0] = ZTLS13_CT_HANDSHAKE;
    out[1] = 3;
    out[2] = 1;
    body = out + 9; /* handshake header is out[5..9) */
    p = body;
    p[0] = 3;
    p[1] = 3;
    zd_memcpy(p + 2, c->client_random, 32);
    p += 34;
    *p++ = 0; /* legacy_session_id */
    put16(p, 2);
    p += 2;
    put16(p, SUITE_AES128_GCM_SHA256);
    p += 2;
    *p++ = 1; /* legacy_compression_methods */
    *p++ = 0;
    ext_len_at = p;
    p += 2;
    exts = p;

    /* server_name */
    put16(p, EXT_SERVER_NAME); p += 2;
    put16(p, hl + 5); p += 2;
    put16(p, hl + 3); p += 2;
    *p++ = 0;
    put16(p, hl); p += 2;
    zd_memcpy(p, c->host, hl); p += hl;
    /* supported_groups: x25519 */
    put16(p, EXT_SUPPORTED_GROUPS); p += 2;
    put16(p, 4); p += 2;
    put16(p, 2); p += 2;
    put16(p, GROUP_X25519); p += 2;
    /* signature_algorithms: rsa_pss_rsae_sha256/384,
     * ecdsa_secp256r1_sha256, ecdsa_secp384r1_sha384 */
    put16(p, EXT_SIGNATURE_ALGORITHMS); p += 2;
    put16(p, 10); p += 2;
    put16(p, 8); p += 2;
    put16(p, SIG_RSA_PSS_RSAE_SHA256); p += 2;
    put16(p, SIG_RSA_PSS_RSAE_SHA384); p += 2;
    put16(p, SIG_ECDSA_SECP256R1_SHA256); p += 2;
    put16(p, SIG_ECDSA_SECP384R1_SHA384); p += 2;
    /* supported_versions: TLS 1.3 only */
    put16(p, EXT_SUPPORTED_VERSIONS); p += 2;
    put16(p, 3); p += 2;
    *p++ = 2;
    put16(p, 0x0304); p += 2;
    /* key_share: one x25519 entry */
    put16(p, EXT_KEY_SHARE); p += 2;
    put16(p, 38); p += 2;
    put16(p, 36); p += 2;
    put16(p, GROUP_X25519); p += 2;
    put16(p, 32); p += 2;
    zd_memcpy(p, c->x_pub, 32); p += 32;

    put16(ext_len_at, (uint32_t)(p - exts));
    body_len = (uint32_t)(p - body);
    /* handshake header */
    out[5] = HS_CLIENT_HELLO;
    put24(out + 6, body_len);
    total = 5 + 4 + body_len;
    put16(out + 3, 4 + body_len);
    zsha256_init(&c->transcript);
    add_transcript(c, out + 5, 4 + body_len);
    c->state = ZTLS13_WAIT_SH;
    return (int)total;
}

int ztls13_record_len(const uint8_t *buf, uint32_t len) {
    uint32_t blen, total;
    if (!buf || len < 5)
        return 0;
    if (buf[1] != 3 || buf[2] > 3)
        return -ZD_EINVAL;
    if (buf[0] != ZTLS13_CT_CCS && buf[0] != ZTLS13_CT_ALERT &&
        buf[0] != ZTLS13_CT_HANDSHAKE && buf[0] != ZTLS13_CT_APPDATA)
        return -ZD_EINVAL;
    blen = get16(buf + 3);
    if (blen == 0 || blen > ZTLS13_MAX_CIPHER)
        return -ZD_EINVAL;
    total = 5 + blen;
    return len >= total ? (int)total : 0;
}

/* AEAD open of one record body with the given key/iv/seq.  Writes the
 * plaintext (padding stripped, inner type removed) to pt and reports the
 * inner content type.  Only called once the record header is validated. */
static int open_record(const struct zaes_key *key, const uint8_t iv[12], uint64_t seq,
                       const uint8_t *rec, uint32_t rec_len, uint8_t *pt, uint32_t *pt_len,
                       uint8_t *inner) {
    uint8_t nonce[12];
    uint32_t blen = rec_len - 5, clen, n;
    const uint8_t *body = rec + 5;
    int r;
    if (blen < 17)
        return -ZD_EINVAL;
    clen = blen - 16;
    zd_memcpy(nonce, iv, 12);
    for (n = 0; n < 8; ++n)
        nonce[11 - n] ^= (uint8_t)(seq >> (8 * n));
    r = zgcm_open(key, nonce, 12, rec, 5, body, clen, body + clen, pt);
    if (r != 0)
        return r;
    n = clen;
    while (n > 0 && pt[n - 1] == 0)
        --n;
    if (n == 0)
        return -ZD_EINVAL;
    *inner = pt[n - 1];
    *pt_len = n - 1;
    return 0;
}

/* Parses the ServerHello body and derives the handshake keys.  The message is
 * already in the transcript (added by the caller). */
static int handle_server_hello(struct ztls13_conn *c, const uint8_t *b, uint32_t n) {
    uint32_t sid_len, ext_len, off, got_ver = 0, got_key = 0;
    uint8_t shared[32], th[32], early[32], derived[32], empty_hash[32];
    const uint8_t *server_pub = NULL;
    if (n < 40)
        return -ZD_EINVAL;
    if (b[0] != 3 || b[1] != 3)
        return -ZD_EINVAL;
    if (zd_memcmp(b + 2, HRR_RANDOM, 32) == 0)
        return -ZD_EINVAL; /* HelloRetryRequest is not supported */
    sid_len = b[34];
    if (sid_len != 0)
        return -ZD_EINVAL; /* we sent an empty session id */
    off = 35;
    if (get16(b + off) != SUITE_AES128_GCM_SHA256)
        return -ZD_EINVAL;
    off += 2;
    if (b[off] != 0)
        return -ZD_EINVAL;
    off += 1;
    ext_len = get16(b + off);
    off += 2;
    if (off + ext_len != n)
        return -ZD_EINVAL;
    while (off < n) {
        uint32_t et, el;
        if (n - off < 4)
            return -ZD_EINVAL;
        et = get16(b + off);
        el = get16(b + off + 2);
        off += 4;
        if (el > n - off)
            return -ZD_EINVAL;
        if (et == EXT_SUPPORTED_VERSIONS) {
            if (el != 2 || get16(b + off) != 0x0304)
                return -ZD_EINVAL;
            got_ver = 1;
        } else if (et == EXT_KEY_SHARE) {
            if (el != 36 || get16(b + off) != GROUP_X25519 || get16(b + off + 2) != 32)
                return -ZD_EINVAL;
            server_pub = b + off + 4;
            got_key = 1;
        }
        off += el;
    }
    if (!got_ver || !got_key)
        return -ZD_EINVAL;

    if (zx25519(shared, c->x_priv, server_pub) != 0)
        return -ZD_EINVAL; /* low-order peer point */

    /* Key schedule, RFC 8446 section 7.1, no PSK. */
    {
        struct zsha256 e;
        zsha256_init(&e);
        zsha256_final(&e, empty_hash);
    }
    zhkdf_extract(NULL, 0, ZERO32, 32, early);
    if (derive_secret(derived, early, "derived", empty_hash) != 0)
        return -ZD_EINVAL;
    zhkdf_extract(derived, 32, shared, 32, c->hs_secret);
    transcript_hash(&c->transcript, th);
    if (derive_secret(c->c_hs_traffic, c->hs_secret, "c hs traffic", th) != 0 ||
        derive_secret(c->s_hs_traffic, c->hs_secret, "s hs traffic", th) != 0)
        return -ZD_EINVAL;
    if (expand_label(c->hs_c_iv, 12, c->c_hs_traffic, "iv", NULL, 0) != 0 ||
        expand_label(c->hs_s_iv, 12, c->s_hs_traffic, "iv", NULL, 0) != 0)
        return -ZD_EINVAL;
    {
        uint8_t k[16];
        if (expand_label(k, 16, c->c_hs_traffic, "key", NULL, 0) != 0 ||
            zaes_set_key(&c->hs_c_key, k, 16) != 0)
            return -ZD_EINVAL;
        if (expand_label(k, 16, c->s_hs_traffic, "key", NULL, 0) != 0 ||
            zaes_set_key(&c->hs_s_key, k, 16) != 0)
            return -ZD_EINVAL;
        wipe(k, sizeof(k));
    }
    wipe(shared, sizeof(shared));
    c->state = ZTLS13_WAIT_EE;
    return 0;
}

/* Derives the application traffic keys once server Finished is verified. */
static int derive_app_keys(struct ztls13_conn *c, const uint8_t sf_th[32]) {
    uint8_t derived[32], master[32], c_ap[32], s_ap[32], k[16], empty_hash[32];
    struct zsha256 e;
    zsha256_init(&e);
    zsha256_final(&e, empty_hash);
    if (derive_secret(derived, c->hs_secret, "derived", empty_hash) != 0)
        return -ZD_EINVAL;
    zhkdf_extract(derived, 32, ZERO32, 32, master);
    if (derive_secret(c_ap, master, "c ap traffic", sf_th) != 0 ||
        derive_secret(s_ap, master, "s ap traffic", sf_th) != 0)
        return -ZD_EINVAL;
    zd_memcpy(c->app_c_secret, c_ap, 32); /* exported for QUIC packet keys */
    zd_memcpy(c->app_s_secret, s_ap, 32);
    if (expand_label(c->app_c_iv, 12, c_ap, "iv", NULL, 0) != 0 ||
        expand_label(c->app_s_iv, 12, s_ap, "iv", NULL, 0) != 0)
        return -ZD_EINVAL;
    if (expand_label(k, 16, c_ap, "key", NULL, 0) != 0 ||
        zaes_set_key(&c->app_c_key, k, 16) != 0)
        return -ZD_EINVAL;
    if (expand_label(k, 16, s_ap, "key", NULL, 0) != 0 ||
        zaes_set_key(&c->app_s_key, k, 16) != 0)
        return -ZD_EINVAL;
    c->app_c_seq = 0;
    c->app_s_seq = 0;
    wipe(k, sizeof(k));
    wipe(master, sizeof(master));
    return 0;
}

/* Parses the Certificate message body, copies the certificate bytes into the
 * connection and parses each certificate in place. */
static int handle_certificate(struct ztls13_conn *c, const uint8_t *b, uint32_t n) {
    uint32_t list_len, off, cnt = 0, base;
    if (n < 4 || b[0] != 0)
        return -ZD_EINVAL; /* certificate_request_context must be empty */
    list_len = get24(b + 1);
    if (list_len != n - 4)
        return -ZD_EINVAL;
    if (list_len == 0 || list_len > ZTLS13_CERT_MAX)
        return -ZD_EINVAL;
    zd_memcpy(c->certbuf, b + 4, list_len);
    c->cert_len = list_len;
    off = 0;
    base = 0;
    while (off < list_len) {
        uint32_t cl, el;
        if (list_len - off < 3)
            return -ZD_EINVAL;
        cl = get24(c->certbuf + off);
        off += 3;
        if (cl == 0 || cl > list_len - off)
            return -ZD_EINVAL;
        if (cnt >= ZX509_MAX_CHAIN)
            return -ZD_EINVAL;
        base = off;
        off += cl;
        if (list_len - off < 2)
            return -ZD_EINVAL;
        el = get16(c->certbuf + off);
        off += 2;
        if (el > list_len - off)
            return -ZD_EINVAL;
        off += el;
        if (zx509_parse(&c->chain[cnt], c->certbuf + base, cl) != 0)
            return -ZD_EINVAL;
        ++cnt;
    }
    if (cnt == 0)
        return -ZD_EINVAL;
    c->chain_n = cnt;
    c->state = ZTLS13_WAIT_CV;
    return 0;
}

/* Verifies CertificateVerify over the transcript through Certificate.  The
 * scheme must match the leaf key type: RSA-PSS (SHA-256/384) for RSA keys,
 * ECDSA P-256/P-384 for EC keys of the matching curve. */
static int handle_cert_verify(struct ztls13_conn *c, const uint8_t *b, uint32_t n) {
    static const char ctx_str[] = "TLS 1.3, server CertificateVerify";
    uint8_t ctx[64 + sizeof(ctx_str) + 1 + ZSHA256_DIGEST];
    uint8_t digest32[32], digest48[48], th[32];
    uint32_t sig_len, i, off = 0, alg;
    int r;
    if (n < 4)
        return -ZD_EINVAL;
    alg = get16(b);
    sig_len = get16(b + 2);
    if (sig_len != n - 4)
        return -ZD_EINVAL;
    /* Chain validation happens here, before the signature is trusted. */
    r = zx509_verify_chain(c->chain, c->chain_n, c->ca_pool, c->ca_len, c->now, c->host);
    if (r != 0)
        return -ZD_EPERM;
    transcript_hash(&c->transcript, th);
    for (i = 0; i < 64; ++i)
        ctx[off++] = 0x20;
    zd_memcpy(ctx + off, ctx_str, sizeof(ctx_str) - 1);
    off += (uint32_t)sizeof(ctx_str) - 1;
    ctx[off++] = 0;
    zd_memcpy(ctx + off, th, 32);
    off += 32;
    if (c->chain[0].key_is_ec) {
        if (alg == SIG_ECDSA_SECP256R1_SHA256) {
            if (c->chain[0].ec_bits != 256)
                return -ZD_EINVAL;
            zsha256_hash(ctx, off, digest32);
            if (zecdsa_p256_verify_der(c->chain[0].ec_x, c->chain[0].ec_y,
                                       digest32, b + 4, sig_len) != 0)
                return -ZD_EPERM;
        } else if (alg == SIG_ECDSA_SECP384R1_SHA384) {
            if (c->chain[0].ec_bits != 384)
                return -ZD_EINVAL;
            zsha384_hash(ctx, off, digest48);
            if (zecdsa_p384_verify_der(c->chain[0].ec_x, c->chain[0].ec_y,
                                       digest48, 48, b + 4, sig_len) != 0)
                return -ZD_EPERM;
        } else {
            return -ZD_EINVAL;
        }
    } else {
        if (alg == SIG_RSA_PSS_RSAE_SHA256) {
            zsha256_hash(ctx, off, digest32);
            if (zrsa_verify_pss_sha256(&c->chain[0].pub, b + 4, sig_len,
                                       digest32, 32) != 0)
                return -ZD_EPERM;
        } else if (alg == SIG_RSA_PSS_RSAE_SHA384) {
            zsha384_hash(ctx, off, digest48);
            if (zrsa_verify_pss(&c->chain[0].pub, b + 4, sig_len, digest48, 48,
                                48) != 0)
                return -ZD_EPERM;
        } else {
            return -ZD_EINVAL;
        }
    }
    c->state = ZTLS13_WAIT_FIN;
    return 0;
}

/* Verifies server Finished, then produces the client Finished.  With
 * raw == 0 the output is a sealed TLS record; with raw == 1 it is the bare
 * handshake message (transport-agnostic ztls_io mode, for QUIC CRYPTO). */
static int handle_server_finished(struct ztls13_conn *c, const uint8_t *b, uint32_t n,
                                  uint8_t *out, uint32_t cap, int raw) {
    uint8_t key[32], expect[32], th[32], sf_th[32], cfin[4 + 32], inner[4 + 32 + 1];
    uint32_t i, diff = 0, rec_len;
    uint8_t aad[5];
    (void)cap;
    if (n != 32)
        return -ZD_EINVAL;
    if (expand_label(key, 32, c->s_hs_traffic, "finished", NULL, 0) != 0)
        return -ZD_EINVAL;
    transcript_hash(&c->transcript, th);
    zhmac_sha256(key, 32, th, 32, expect);
    for (i = 0; i < 32; ++i)
        diff |= (uint32_t)(expect[i] ^ b[i]);
    if (diff != 0)
        return -ZD_EPERM;
    /* transcript through server Finished is what the client finishes over */
    add_transcript(c, b - 4, n + 4);
    transcript_hash(&c->transcript, sf_th);
    if (derive_app_keys(c, sf_th) != 0)
        return -ZD_EINVAL;

    /* client Finished = HMAC(client_finished_key, transcript through server Finished) */
    if (expand_label(key, 32, c->c_hs_traffic, "finished", NULL, 0) != 0)
        return -ZD_EINVAL;
    zhmac_sha256(key, 32, sf_th, 32, cfin + 4);
    cfin[0] = HS_FINISHED;
    put24(cfin + 1, 32);
    if (raw) {
        if (cap < 36)
            return -ZD_EOVERFLOW;
        zd_memcpy(out, cfin, 36);
        c->state = ZTLS13_CONNECTED;
        /* transport-agnostic mode keeps the traffic secrets alive: a QUIC
         * stack derives its packet keys from them after the handshake */
        wipe(c->hs_secret, sizeof(c->hs_secret));
        wipe(c->x_priv, sizeof(c->x_priv));
        wipe(key, sizeof(key));
        return 36;
    }
    zd_memcpy(inner, cfin, 36);
    inner[36] = ZTLS13_CT_HANDSHAKE;
    rec_len = 5 + 37 + 16;
    aad[0] = ZTLS13_CT_APPDATA;
    aad[1] = 3;
    aad[2] = 3;
    put16(aad + 3, 37 + 16);
    {
        uint8_t nonce[12];
        zd_memcpy(nonce, c->hs_c_iv, 12);
        for (i = 0; i < 8; ++i)
            nonce[11 - i] ^= (uint8_t)(c->hs_c_seq >> (8 * i));
        if (zgcm_seal(&c->hs_c_key, nonce, 12, aad, 5, inner, 37, out + 5, out + 5 + 37) != 0)
            return -ZD_EINVAL;
    }
    zd_memcpy(out, aad, 5);
    c->hs_c_seq++;
    c->state = ZTLS13_CONNECTED;
    wipe(c->hs_secret, sizeof(c->hs_secret));
    wipe(c->c_hs_traffic, sizeof(c->c_hs_traffic));
    wipe(c->s_hs_traffic, sizeof(c->s_hs_traffic));
    wipe(c->x_priv, sizeof(c->x_priv));
    wipe(key, sizeof(key));
    return (int)rec_len;
}

/* Dispatches one complete handshake message at c->hsbuf[0..total). */
static int dispatch(struct ztls13_conn *c, uint32_t total, uint8_t *out, uint32_t cap,
                    uint32_t *out_len, int raw) {
    uint8_t type = c->hsbuf[0];
    uint32_t n = total - 4;
    const uint8_t *b = c->hsbuf + 4;
    int r = 0;
    *out_len = 0;
    switch (type) {
    case HS_SERVER_HELLO:
        if (c->state != ZTLS13_WAIT_SH)
            return -ZD_EINVAL;
        add_transcript(c, c->hsbuf, total);
        r = handle_server_hello(c, b, n);
        break;
    case HS_ENCRYPTED_EXTENSIONS:
        if (c->state != ZTLS13_WAIT_EE)
            return -ZD_EINVAL;
        if (n < 2 || get16(b) != n - 2)
            return -ZD_EINVAL;
        add_transcript(c, c->hsbuf, total);
        c->state = ZTLS13_WAIT_CERT;
        break;
    case HS_CERTIFICATE:
        if (c->state != ZTLS13_WAIT_CERT)
            return -ZD_EINVAL;
        r = handle_certificate(c, b, n);
        if (r == 0)
            add_transcript(c, c->hsbuf, total);
        break;
    case HS_CERT_VERIFY:
        if (c->state != ZTLS13_WAIT_CV)
            return -ZD_EINVAL;
        r = handle_cert_verify(c, b, n);
        if (r == 0)
            add_transcript(c, c->hsbuf, total);
        break;
    case HS_FINISHED:
        if (c->state != ZTLS13_WAIT_FIN)
            return -ZD_EINVAL;
        /* verify against the transcript before this message */
        {
            int w = handle_server_finished(c, b, n, out, cap, raw);
            if (w < 0)
                return w;
            *out_len = (uint32_t)w;
        }
        break;
    default:
        return -ZD_EINVAL; /* unsupported or unexpected message */
    }
    return r;
}

int ztls13_handshake_record(struct ztls13_conn *c, const uint8_t *rec, uint32_t len,
                            uint8_t *out, uint32_t cap) {
    uint8_t ct;
    uint32_t blen, out_len = 0;
    int r;
    if (!c || !rec || !out)
        return -ZD_EINVAL;
    if (c->state == ZTLS13_CONNECTED)
        return -ZD_ESTATE;
    if (c->state == ZTLS13_FAILED || c->state == ZTLS13_INIT)
        return -ZD_ESTATE;
    if (cap < ZTLS13_FIN_MAX)
        return -ZD_EOVERFLOW;
    if (len < 5 || ztls13_record_len(rec, len) != (int)len)
        return fail(c, -ZD_EINVAL);
    ct = rec[0];
    blen = get16(rec + 3);

    if (ct == ZTLS13_CT_CCS) {
        /* middlebox-compatibility change_cipher_spec: ignored when exact */
        if (blen != 1 || rec[5] != 1)
            return fail(c, -ZD_EINVAL);
        return 0;
    }
    if (ct == ZTLS13_CT_ALERT)
        return fail(c, -ZD_EPERM);

    if (c->state == ZTLS13_WAIT_SH) {
        /* ServerHello is the only plaintext handshake record */
        if (ct != ZTLS13_CT_HANDSHAKE)
            return fail(c, -ZD_EINVAL);
        if (blen > ZTLS13_HS_MAX - c->hs_len)
            return fail(c, -ZD_EOVERFLOW);
        zd_memcpy(c->hsbuf + c->hs_len, rec + 5, blen);
        c->hs_len += blen;
    } else {
        uint8_t inner;
        uint32_t pt_len = 0;
        if (ct != ZTLS13_CT_APPDATA)
            return fail(c, -ZD_EINVAL);
        if (blen < 17)
            return fail(c, -ZD_EINVAL);
        if (blen - 16 > ZTLS13_HS_MAX - c->hs_len)
            return fail(c, -ZD_EOVERFLOW);
        r = open_record(&c->hs_s_key, c->hs_s_iv, c->hs_s_seq, rec, len,
                        c->hsbuf + c->hs_len, &pt_len, &inner);
        if (r != 0)
            return fail(c, r);
        c->hs_s_seq++;
        if (inner != ZTLS13_CT_HANDSHAKE)
            return fail(c, -ZD_EINVAL);
        c->hs_len += pt_len;
    }

    /* process every complete handshake message in the buffer */
    while (c->hs_len >= 4) {
        uint32_t mlen = get24(c->hsbuf + 1);
        uint32_t total;
        if (mlen > ZTLS13_HS_MAX - 4)
            return fail(c, -ZD_EOVERFLOW);
        total = 4 + mlen;
        if (c->hs_len < total)
            break;
        r = dispatch(c, total, out, cap, &out_len, 0);
        if (r < 0)
            return fail(c, r);
        if (c->hsbuf[0] == HS_SERVER_HELLO) {
            /* ServerHello must not share a record with anything else */
            if (c->hs_len != total)
                return fail(c, -ZD_EINVAL);
        }
        zd_memmove(c->hsbuf, c->hsbuf + total, c->hs_len - total);
        c->hs_len -= total;
    }
    if (c->state == ZTLS13_CONNECTED && c->hs_len != 0)
        return fail(c, -ZD_EINVAL); /* nothing may follow server Finished here */
    return (int)out_len;
}

int ztls13_write(struct ztls13_conn *c, const uint8_t *pt, uint32_t len,
                 uint8_t *out, uint32_t cap) {
    uint8_t nonce[12], aad[5];
    uint32_t i, total;
    if (!c || (!pt && len) || !out)
        return -ZD_EINVAL;
    if (c->state != ZTLS13_CONNECTED)
        return -ZD_ESTATE;
    if (len > ZTLS13_MAX_PLAIN)
        return -ZD_EINVAL;
    total = 5 + len + 1 + 16;
    if (cap < total)
        return -ZD_EOVERFLOW;
    aad[0] = ZTLS13_CT_APPDATA;
    aad[1] = 3;
    aad[2] = 3;
    put16(aad + 3, len + 1 + 16);
    zd_memcpy(out, aad, 5);
    if (len)
        zd_memcpy(out + 5, pt, len);
    out[5 + len] = ZTLS13_CT_APPDATA;
    zd_memcpy(nonce, c->app_c_iv, 12);
    for (i = 0; i < 8; ++i)
        nonce[11 - i] ^= (uint8_t)(c->app_c_seq >> (8 * i));
    if (zgcm_seal(&c->app_c_key, nonce, 12, aad, 5, out + 5, len + 1, out + 5, out + 5 + len + 1) != 0)
        return -ZD_EINVAL;
    c->app_c_seq++;
    return (int)total;
}

int ztls13_read(struct ztls13_conn *c, const uint8_t *rec, uint32_t len,
                uint8_t *pt, uint32_t cap, uint8_t *inner_type) {
    uint32_t pt_len = 0, clen;
    uint8_t inner = 0;
    int r;
    if (!c || !rec || !pt || !inner_type)
        return -ZD_EINVAL;
    if (c->state != ZTLS13_CONNECTED)
        return -ZD_ESTATE;
    if (len < 5 || ztls13_record_len(rec, len) != (int)len || rec[0] != ZTLS13_CT_APPDATA)
        return -ZD_EINVAL;
    clen = get16(rec + 3) - 16;
    if (cap < clen)
        return -ZD_EOVERFLOW;
    r = open_record(&c->app_s_key, c->app_s_iv, c->app_s_seq, rec, len, pt, &pt_len, &inner);
    if (r != 0)
        return r;
    c->app_s_seq++;
    *inner_type = inner;
    return (int)pt_len;
}

int ztls13_state(const struct ztls13_conn *c) { return c ? c->state : ZTLS13_FAILED; }


/* ---- ztls_io: transport-agnostic handshake feed/pull (QUIC CRYPTO) ---- */

int ztls13_client_hello_msg(struct ztls13_conn *c, uint8_t *out, uint32_t cap) {
    int r = ztls13_client_hello(c, out, cap);
    uint32_t i;
    if (r < 0)
        return r;
    /* strip the 5-byte record header: CRYPTO streams carry bare handshake
     * messages.  The transcript already hashes the message bytes. */
    for (i = 0; i + 5 < (uint32_t)r; ++i)
        out[i] = out[i + 5];
    return r - 5;
}

int ztls13_io_feed(struct ztls13_conn *c, const uint8_t *buf, uint32_t len,
                   uint32_t *consumed, uint8_t *out, uint32_t cap,
                   uint32_t *out_len) {
    uint32_t off = 0, produced = 0;
    int r;
    if (!c || (!buf && len) || !consumed || !out || !out_len)
        return -ZD_EINVAL;
    *consumed = 0;
    *out_len = 0;
    if (c->state < ZTLS13_WAIT_SH || c->state > ZTLS13_WAIT_FIN)
        return -ZD_ESTATE;
    if (cap < 36)
        return -ZD_EOVERFLOW;
    while (off < len || c->hs_len >= 4) {
        uint32_t mlen, total, take, space;
        if (c->hs_len < 4 && off >= len)
            break;
        /* stream reassembly into hsbuf (bounded, never wraps) */
        if (c->hs_len < 4 || (c->hs_len >= 4 &&
            c->hs_len < 4 + (uint32_t)get24(c->hsbuf + 1))) {
            space = ZTLS13_HS_MAX - c->hs_len;
            take = len - off;
            if (take > space)
                take = space;
            if (take == 0)
                break; /* need more input; hsbuf full of a huge header */
            zd_memcpy(c->hsbuf + c->hs_len, buf + off, take);
            c->hs_len += take;
            off += take;
            if (c->hs_len >= 4) {
                mlen = (uint32_t)get24(c->hsbuf + 1);
                if (mlen > ZTLS13_HS_MAX - 4)
                    return fail(c, -ZD_EOVERFLOW);
            }
            continue;
        }
        mlen = (uint32_t)get24(c->hsbuf + 1);
        total = 4 + mlen;
        if (total > ZTLS13_HS_MAX)
            return fail(c, -ZD_EOVERFLOW);
        if (c->hs_len < total)
            break;
        {
            uint32_t w = 0;
            r = dispatch(c, total, out + produced, cap - produced, &w, 1);
            if (r < 0)
                return fail(c, r);
            produced += w;
        }
        /* shift the tail of the reassembly buffer down */
        {
            uint32_t i, rest = c->hs_len - total;
            for (i = 0; i < rest; ++i)
                c->hsbuf[i] = c->hsbuf[total + i];
            c->hs_len = rest;
        }
    }
    *consumed = off;
    *out_len = produced;
    return 0;
}
