/* TLS 1.2 client engine.  See ztls12.h for scope and usage. */

#include <zeroos/desktop/ztls12.h>
#include <zeroos/desktop/zx25519.h>
#include <zeroos/desktop/zaes_gcm.h>
#include <zeroos/desktop/zrsa.h>
#include <zeroos/desktop/zecdsa.h>
#include <zeroos/desktop/ztls13.h>

#define HS_CLIENT_HELLO 1
#define HS_SERVER_HELLO 2
#define HS_CERTIFICATE 11
#define HS_SERVER_KEY_EXCHANGE 12
#define HS_SERVER_HELLO_DONE 14
#define HS_CLIENT_KEY_EXCHANGE 16
#define HS_FINISHED 20

#define SUITE_ECDSA_AES128_GCM 0xC02B
#define SUITE_RSA_AES128_GCM 0xC02F
#define EXT_EMS 0x0017
#define EXT_RENEG 0xFF01
#define GROUP_X25519 0x001d
#define SIG_RSA_PKCS1_SHA256 0x0401
#define SIG_RSA_PSS_SHA256 0x0804
#define SIG_ECDSA_SHA256 0x0403

static void put16(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}
static uint32_t get16(const uint8_t *p) { return ((uint32_t)p[0] << 8) | p[1]; }
static uint32_t get24(const uint8_t *p) { return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2]; }
static void put24(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 16);
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)v;
}

static void wipe(void *p, size_t n) {
    volatile uint8_t *v = (volatile uint8_t *)p;
    while (n--)
        *v++ = 0;
}

static int fail(struct ztls12_conn *c, int err) {
    c->state = ZTLS12_FAILED;
    wipe(c->x_priv, sizeof(c->x_priv));
    wipe(c->master, sizeof(c->master));
    return err;
}

/* TLS 1.2 PRF = P_SHA256(secret, label + seed) (RFC 5246 section 5). */
static void prf(const uint8_t *secret, size_t secret_len, const char *label, const uint8_t *seed,
                size_t seed_len, uint8_t *out, size_t out_len) {
    uint8_t s[96], a[32], tmp[32];
    size_t lab = zd_str_length(label), n = 0, done = 0;
    zd_memcpy(s, label, lab);
    n = lab;
    zd_memcpy(s + n, seed, seed_len);
    n += seed_len;
    zhmac_sha256(secret, secret_len, s, n, a);
    while (done < out_len) {
        uint8_t in[32 + 96];
        size_t take = out_len - done < 32 ? out_len - done : 32;
        zd_memcpy(in, a, 32);
        zd_memcpy(in + 32, s, n);
        zhmac_sha256(secret, secret_len, in, 32 + n, tmp);
        zd_memcpy(out + done, tmp, take);
        done += take;
        zhmac_sha256(secret, secret_len, a, 32, a);
    }
    wipe(tmp, sizeof(tmp));
}

static void transcript_add(struct ztls12_conn *c, const uint8_t *msg, uint32_t len) {
    zsha256_update(&c->transcript, msg, len);
}

static void transcript_hash(const struct zsha256 *t, uint8_t out[32]) {
    struct zsha256 copy = *t;
    zsha256_final(&copy, out);
}

int ztls12_client_init(struct ztls12_conn *c, const char *host, const uint8_t *ca_pool,
                       uint32_t ca_len, uint32_t now_unix, const uint8_t entropy[64]) {
    size_t hl;
    if (!c || !host || !ca_pool || !entropy)
        return -ZD_EINVAL;
    hl = zd_str_length(host);
    if (hl == 0 || hl > ZTLS12_HOST_MAX || host[hl - 1] == '.')
        return -ZD_EINVAL;
    zd_memset(c, 0, sizeof(*c));
    zd_memcpy(c->host, host, hl);
    c->host[hl] = '\0';
    c->ca_pool = ca_pool;
    c->ca_len = ca_len;
    c->now = now_unix;
    zd_memcpy(c->cr, entropy, 32);
    zd_memcpy(c->x_priv, entropy + 32, 32);
    if (zx25519_base(c->x_pub, c->x_priv) != 0)
        return -ZD_EINVAL;
    c->state = ZTLS12_INIT;
    return 0;
}

int ztls12_client_hello(struct ztls12_conn *c, uint8_t *out, uint32_t cap) {
    uint8_t *p, *body, *ext_len_at, *exts;
    uint32_t hl = (uint32_t)zd_str_length(c->host), body_len;
    if (!c || !out)
        return -ZD_EINVAL;
    if (c->state != ZTLS12_INIT)
        return -ZD_ESTATE;
    if (cap < ZTLS12_CH_MAX)
        return -ZD_EOVERFLOW;
    out[0] = 22;
    out[1] = 3;
    out[2] = 1;
    body = out + 9;
    p = body;
    p[0] = 3;
    p[1] = 3;
    zd_memcpy(p + 2, c->cr, 32);
    p += 34;
    *p++ = 0; /* session id: none */
    put16(p, 6); p += 2;
    put16(p, SUITE_ECDSA_AES128_GCM); p += 2;
    put16(p, SUITE_RSA_AES128_GCM); p += 2;
    put16(p, 0x00ff); p += 2; /* TLS_EMPTY_RENEGOTIATION_INFO_SCSV */
    *p++ = 1; /* compression: null */
    *p++ = 0;
    ext_len_at = p;
    p += 2;
    exts = p;
    /* server_name */
    put16(p, 0); p += 2;
    put16(p, hl + 5); p += 2;
    put16(p, hl + 3); p += 2;
    *p++ = 0;
    put16(p, hl); p += 2;
    zd_memcpy(p, c->host, hl); p += hl;
    /* supported_groups: x25519 */
    put16(p, 10); p += 2; put16(p, 4); p += 2; put16(p, 2); p += 2; put16(p, GROUP_X25519); p += 2;
    /* ec_point_formats: uncompressed */
    put16(p, 11); p += 2; put16(p, 2); p += 2; *p++ = 1; *p++ = 0;
    /* signature_algorithms */
    put16(p, 13); p += 2; put16(p, 8); p += 2; put16(p, 6); p += 2;
    put16(p, SIG_ECDSA_SHA256); p += 2;
    put16(p, SIG_RSA_PSS_SHA256); p += 2;
    put16(p, SIG_RSA_PKCS1_SHA256); p += 2;
    /* extended_master_secret: required by this client */
    put16(p, EXT_EMS); p += 2; put16(p, 0); p += 2;
    put16(ext_len_at, (uint32_t)(p - exts));
    body_len = (uint32_t)(p - body);
    out[3] = (uint8_t)((4 + body_len) >> 8);
    out[4] = (uint8_t)(4 + body_len);
    out[5] = HS_CLIENT_HELLO;
    put24(out + 6, body_len);
    zsha256_init(&c->transcript);
    transcript_add(c, out + 5, 4 + body_len);
    c->state = ZTLS12_WAIT_SH;
    return (int)(5 + 4 + body_len);
}

/* AEAD open of one TLS 1.2 record (RFC 5246 6.2.3.3, GCM).  rec is the whole
 * record; the explicit nonce must equal the expected sequence number. */
static int open_rec(const struct zaes_key *key, const uint8_t iv4[4], uint64_t seq, const uint8_t *rec,
                    uint32_t len, uint8_t *pt, uint32_t *pt_len) {
    uint8_t nonce[12], aad[13];
    uint32_t blen, plen, i;
    const uint8_t *body;
    if (len < 5 || ztls13_record_len(rec, len) != (int)len)
        return -ZD_EINVAL;
    blen = get16(rec + 3);
    if (blen < 24)
        return -ZD_EINVAL;
    body = rec + 5;
    plen = blen - 24;
    for (i = 0; i < 8; ++i) {
        if (body[i] != (uint8_t)(seq >> (8 * (7 - i))))
            return -ZD_EINVAL; /* explicit nonce out of step: replay or reorder */
    }
    zd_memcpy(nonce, iv4, 4);
    zd_memcpy(nonce + 4, body, 8);
    for (i = 0; i < 8; ++i)
        aad[i] = (uint8_t)(seq >> (8 * (7 - i)));
    aad[8] = rec[0];
    aad[9] = 3;
    aad[10] = 3;
    put16(aad + 11, plen);
    if (zgcm_open(key, nonce, 12, aad, 13, body + 8, plen, body + 8 + plen, pt) != 0)
        return -ZD_EPERM;
    *pt_len = plen;
    return 0;
}

/* Seals one record with explicit nonce = seq (RFC 5246 6.2.3.3). */
static int seal_rec(const struct zaes_key *key, const uint8_t iv4[4], uint64_t seq, uint8_t type,
                    const uint8_t *pt, uint32_t plen, uint8_t *out) {
    uint8_t nonce[12], aad[13];
    uint32_t i;
    out[0] = type;
    out[1] = 3;
    out[2] = 3;
    put16(out + 3, 8 + plen + 16);
    for (i = 0; i < 8; ++i)
        out[5 + i] = (uint8_t)(seq >> (8 * (7 - i)));
    zd_memcpy(nonce, iv4, 4);
    zd_memcpy(nonce + 4, out + 5, 8);
    zd_memcpy(aad, out + 5, 8);
    aad[8] = type;
    aad[9] = 3;
    aad[10] = 3;
    put16(aad + 11, plen);
    if (zgcm_seal(key, nonce, 12, aad, 13, pt, plen, out + 13, out + 13 + plen) != 0)
        return -ZD_EINVAL;
    return (int)(13 + plen + 16);
}

/* Derives the master secret and key block once the premaster is known.
 * Called when ServerHelloDone arrives; the transcript ends with CKE. */
static int derive_keys(struct ztls12_conn *c, const uint8_t th_cke[32]) {
    uint8_t kb[40], pre[32];
    if (zx25519(pre, c->x_priv, c->srv_x) != 0)
        return -ZD_EINVAL;
    prf(pre, 32, "extended master secret", th_cke, 32, c->master, 48);
    /* key expansion seed is server_random + client_random (RFC 5246 6.3) */
    {
        uint8_t seed[64];
        zd_memcpy(seed, c->sr, 32);
        zd_memcpy(seed + 32, c->cr, 32);
        prf(c->master, 48, "key expansion", seed, 64, kb, 40);
    }
    if (zaes_set_key(&c->c_key, kb, 16) != 0 || zaes_set_key(&c->s_key, kb + 16, 16) != 0)
        return -ZD_EINVAL;
    zd_memcpy(c->c_iv, kb + 32, 4);
    zd_memcpy(c->s_iv, kb + 36, 4);
    wipe(kb, sizeof(kb));
    wipe(pre, sizeof(pre));
    return 0;
}

static int handle_server_hello(struct ztls12_conn *c, const uint8_t *b, uint32_t n) {
    uint32_t off, ext_len, got_ems = 0;
    if (n < 38 || b[0] != 3 || b[1] != 3)
        return -ZD_EINVAL;
    zd_memcpy(c->sr, b + 2, 32);
    if (b[34] != 0)
        return -ZD_EINVAL; /* we offered no session id */
    off = 35;
    c->suite = (uint16_t)get16(b + off);
    if (c->suite != SUITE_ECDSA_AES128_GCM && c->suite != SUITE_RSA_AES128_GCM)
        return -ZD_EINVAL;
    off += 2;
    if (b[off] != 0)
        return -ZD_EINVAL; /* compression must be null */
    off += 1;
    if (n - off < 2)
        return -ZD_EINVAL;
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
        if (et == EXT_EMS) {
            if (el != 0)
                return -ZD_EINVAL;
            got_ems = 1;
        } else if (et == EXT_RENEG) {
            /* only the empty renegotiation_info is acceptable on a first handshake */
            if (el != 1 || b[off] != 0)
                return -ZD_EINVAL;
        }
        off += el;
    }
    if (!got_ems)
        return -ZD_EINVAL; /* Extended Master Secret is required */
    return 0;
}

static int handle_certificate(struct ztls12_conn *c, const uint8_t *b, uint32_t n) {
    uint32_t list_len, off = 0, cnt = 0, base;
    if (n < 3)
        return -ZD_EINVAL;
    list_len = get24(b);
    if (list_len != n - 3 || list_len == 0 || list_len > ZTLS12_CERT_MAX)
        return -ZD_EINVAL;
    zd_memcpy(c->certbuf, b + 3, list_len);
    c->cert_len = list_len;
    while (off < list_len) {
        uint32_t cl;
        if (list_len - off < 3)
            return -ZD_EINVAL;
        cl = get24(c->certbuf + off);
        off += 3;
        if (cl == 0 || cl > list_len - off || cnt >= ZX509_MAX_CHAIN)
            return -ZD_EINVAL;
        base = off;
        off += cl;
        if (zx509_parse(&c->chain[cnt], c->certbuf + base, cl) != 0)
            return -ZD_EINVAL;
        ++cnt;
    }
    if (cnt == 0)
        return -ZD_EINVAL;
    c->chain_n = cnt;
    /* the leaf key type must match the suite: ECDSA suite <-> EC leaf */
    if (c->chain[0].key_is_ec != (c->suite == SUITE_ECDSA_AES128_GCM))
        return -ZD_EINVAL;
    return 0;
}

static int handle_server_key_exchange(struct ztls12_conn *c, const uint8_t *b, uint32_t n) {
    uint8_t digest[32];
    struct zsha256 d;
    uint32_t sig_len, alg;
    const uint8_t *params = b;
    int r;
    if (n < 4 + 32 + 4)
        return -ZD_EINVAL;
    if (b[0] != 3 || get16(b + 1) != GROUP_X25519 || b[3] != 32)
        return -ZD_EINVAL;
    zd_memcpy(c->srv_x, b + 4, 32);
    alg = get16(b + 36);
    sig_len = get16(b + 38);
    if (sig_len != n - 40)
        return -ZD_EINVAL;
    /* chain first: the key that signs must be trusted */
    r = zx509_verify_chain(c->chain, c->chain_n, c->ca_pool, c->ca_len, c->now, c->host);
    if (r != 0)
        return -ZD_EPERM;
    zsha256_init(&d);
    zsha256_update(&d, c->cr, 32);
    zsha256_update(&d, c->sr, 32);
    zsha256_update(&d, params, 36);
    zsha256_final(&d, digest);
    if (c->chain[0].key_is_ec) {
        if (c->chain[0].ec_bits != 256)
            return -ZD_EINVAL; /* TLS 1.2 suites here are ECDSA-P256 only */
        if (alg != SIG_ECDSA_SHA256)
            return -ZD_EINVAL;
        if (zecdsa_p256_verify_der(c->chain[0].ec_x, c->chain[0].ec_y, digest, b + 40, sig_len) != 0)
            return -ZD_EPERM;
    } else if (alg == SIG_RSA_PKCS1_SHA256) {
        if (zrsa_verify_pkcs1_sha256(&c->chain[0].pub, b + 40, sig_len, digest) != 0)
            return -ZD_EPERM;
    } else if (alg == SIG_RSA_PSS_SHA256) {
        if (zrsa_verify_pss_sha256(&c->chain[0].pub, b + 40, sig_len, digest, 32) != 0)
            return -ZD_EPERM;
    } else {
        return -ZD_EINVAL;
    }
    return 0;
}

/* Builds CKE + CCS + Finished after ServerHelloDone.  Writes the three
 * records to out and returns their total length. */
static int build_client_flight(struct ztls12_conn *c, uint8_t *out) {
    uint8_t cke[37], fin_msg[16], th[32], verify[12], fin_rec[13 + 16 + 16];
    int n, r;
    uint32_t off = 0;
    /* ClientKeyExchange: 1-byte length + x25519 public key */
    cke[0] = HS_CLIENT_KEY_EXCHANGE;
    put24(cke + 1, 33);
    cke[4] = 32;
    zd_memcpy(cke + 5, c->x_pub, 32);
    transcript_add(c, cke, 37);
    transcript_hash(&c->transcript, th);
    r = derive_keys(c, th);
    if (r != 0)
        return r;
    /* record: CKE (plaintext) */
    out[0] = 22;
    out[1] = 3;
    out[2] = 3;
    put16(out + 3, 37);
    zd_memcpy(out + 5, cke, 37);
    off = 42;
    /* record: ChangeCipherSpec */
    out[off] = 20;
    out[off + 1] = 3;
    out[off + 2] = 3;
    put16(out + off + 3, 1);
    out[off + 5] = 1;
    off += 6;
    /* client Finished = PRF(master, "client finished", H(transcript through CKE)) */
    prf(c->master, 48, "client finished", th, 32, verify, 12);
    fin_msg[0] = HS_FINISHED;
    put24(fin_msg + 1, 12);
    zd_memcpy(fin_msg + 4, verify, 12);
    transcript_add(c, fin_msg, 16);
    transcript_hash(&c->transcript, c->th_cfin);
    n = seal_rec(&c->c_key, c->c_iv, c->c_seq, 22, fin_msg, 16, fin_rec);
    if (n < 0)
        return n;
    zd_memcpy(out + off, fin_rec, (uint32_t)n);
    c->c_seq++;
    off += (uint32_t)n;
    wipe(verify, sizeof(verify));
    return (int)off;
}

static int dispatch(struct ztls12_conn *c, uint32_t total, uint8_t *out, uint32_t cap, uint32_t *out_len) {
    uint8_t type = c->hsbuf[0];
    uint32_t n = total - 4;
    const uint8_t *b = c->hsbuf + 4;
    int r;
    (void)cap;
    *out_len = 0;
    switch (type) {
    case HS_SERVER_HELLO:
        if (c->state != ZTLS12_WAIT_SH)
            return -ZD_EINVAL;
        transcript_add(c, c->hsbuf, total);
        r = handle_server_hello(c, b, n);
        if (r == 0)
            c->state = ZTLS12_WAIT_CERT;
        return r;
    case HS_CERTIFICATE:
        if (c->state != ZTLS12_WAIT_CERT)
            return -ZD_EINVAL;
        r = handle_certificate(c, b, n);
        if (r == 0) {
            transcript_add(c, c->hsbuf, total);
            c->state = ZTLS12_WAIT_SKE;
        }
        return r;
    case HS_SERVER_KEY_EXCHANGE:
        if (c->state != ZTLS12_WAIT_SKE)
            return -ZD_EINVAL;
        r = handle_server_key_exchange(c, b, n);
        if (r == 0) {
            transcript_add(c, c->hsbuf, total);
            c->state = ZTLS12_WAIT_SHD;
        }
        return r;
    case HS_SERVER_HELLO_DONE: {
        int w;
        if (c->state != ZTLS12_WAIT_SHD || n != 0)
            return -ZD_EINVAL;
        transcript_add(c, c->hsbuf, total);
        w = build_client_flight(c, out);
        if (w < 0)
            return w;
        *out_len = (uint32_t)w;
        c->state = ZTLS12_WAIT_CCS;
        return 0;
    }
    case HS_FINISHED: {
        uint8_t expect[12];
        uint32_t i, diff = 0;
        if (c->state != ZTLS12_WAIT_FIN || n != 12)
            return -ZD_EINVAL;
        /* server Finished covers the transcript through client Finished */
        prf(c->master, 48, "server finished", c->th_cfin, 32, expect, 12);
        for (i = 0; i < 12; ++i)
            diff |= (uint32_t)(expect[i] ^ b[i]);
        if (diff != 0)
            return -ZD_EPERM;
        transcript_add(c, c->hsbuf, total);
        c->state = ZTLS12_CONNECTED;
        wipe(c->master, sizeof(c->master));
        wipe(c->x_priv, sizeof(c->x_priv));
        return 0;
    }
    default:
        return -ZD_EINVAL;
    }
}

int ztls12_handshake_record(struct ztls12_conn *c, const uint8_t *rec, uint32_t len, uint8_t *out, uint32_t cap) {
    uint8_t ct;
    uint32_t blen, out_len = 0;
    int r;
    if (!c || !rec || !out)
        return -ZD_EINVAL;
    if (c->state == ZTLS12_CONNECTED || c->state == ZTLS12_FAILED || c->state == ZTLS12_INIT)
        return -ZD_ESTATE;
    if (cap < ZTLS12_FLIGHT_MAX)
        return -ZD_EOVERFLOW;
    if (len < 5 || ztls13_record_len(rec, len) != (int)len)
        return fail(c, -ZD_EINVAL);
    ct = rec[0];
    blen = get16(rec + 3);
    if (ct == 20) {
        if (c->state != ZTLS12_WAIT_CCS || blen != 1 || rec[5] != 1)
            return fail(c, -ZD_EINVAL);
        c->state = ZTLS12_WAIT_FIN;
        return 0;
    }
    if (ct == 21)
        return fail(c, -ZD_EPERM);
    if (ct != 22)
        return fail(c, -ZD_EINVAL);
    if (c->state == ZTLS12_WAIT_CCS)
        return fail(c, -ZD_EINVAL); /* nothing from the server may follow its ServerHelloDone before its CCS */
    if (c->state == ZTLS12_WAIT_FIN) {
        uint32_t pt_len = 0;
        if (blen < 24 || blen - 24 > ZTLS12_HS_MAX - c->hs_len)
            return fail(c, -ZD_EOVERFLOW);
        r = open_rec(&c->s_key, c->s_iv, c->s_seq, rec, len, c->hsbuf + c->hs_len, &pt_len);
        if (r != 0)
            return fail(c, r);
        c->s_seq++;
        c->hs_len += pt_len;
    } else {
        if (blen > ZTLS12_HS_MAX - c->hs_len)
            return fail(c, -ZD_EOVERFLOW);
        zd_memcpy(c->hsbuf + c->hs_len, rec + 5, blen);
        c->hs_len += blen;
    }
    while (c->hs_len >= 4) {
        uint32_t mlen = get24(c->hsbuf + 1), total;
        if (mlen > ZTLS12_HS_MAX - 4)
            return fail(c, -ZD_EOVERFLOW);
        total = 4 + mlen;
        if (c->hs_len < total)
            break;
        r = dispatch(c, total, out, cap, &out_len);
        if (r < 0)
            return fail(c, r);
        zd_memmove(c->hsbuf, c->hsbuf + total, c->hs_len - total);
        c->hs_len -= total;
        if (out_len > 0 && c->hs_len != 0)
            return fail(c, -ZD_EINVAL); /* ServerHelloDone must end its flight */
    }
    if (c->state == ZTLS12_CONNECTED && c->hs_len != 0)
        return fail(c, -ZD_EINVAL);
    return (int)out_len;
}

int ztls12_write(struct ztls12_conn *c, const uint8_t *pt, uint32_t len, uint8_t *out, uint32_t cap) {
    uint32_t total;
    int n;
    if (!c || (!pt && len) || !out)
        return -ZD_EINVAL;
    if (c->state != ZTLS12_CONNECTED)
        return -ZD_ESTATE;
    if (len > ZTLS12_MAX_PLAIN)
        return -ZD_EINVAL;
    total = 5 + 8 + len + 16;
    if (cap < total)
        return -ZD_EOVERFLOW;
    n = seal_rec(&c->c_key, c->c_iv, c->c_seq, 23, pt, len, out);
    if (n < 0)
        return n;
    c->c_seq++;
    return n;
}

int ztls12_read(struct ztls12_conn *c, const uint8_t *rec, uint32_t len, uint8_t *pt, uint32_t cap, uint8_t *type) {
    uint32_t pt_len = 0, blen;
    int r;
    if (!c || !rec || !pt || !type)
        return -ZD_EINVAL;
    if (c->state != ZTLS12_CONNECTED)
        return -ZD_ESTATE;
    if (len < 5 || ztls13_record_len(rec, len) != (int)len)
        return -ZD_EINVAL;
    blen = get16(rec + 3);
    if (blen < 24)
        return -ZD_EINVAL;
    if (cap < blen - 24)
        return -ZD_EOVERFLOW;
    r = open_rec(&c->s_key, c->s_iv, c->s_seq, rec, len, pt, &pt_len);
    if (r != 0)
        return r;
    c->s_seq++;
    *type = rec[0];
    return (int)pt_len;
}

int ztls12_state(const struct ztls12_conn *c) { return c ? c->state : ZTLS12_FAILED; }
