/* CRLite cascade lookup.  Format and hashing are fixed by tools/zcrlite_build.py. */

#include <zeroos/desktop/zcrlite.h>
#include <zeroos/desktop/zsha.h>

#define HDR_LEN 8u

static uint32_t be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static uint64_t be64(const uint8_t *p) {
    uint64_t v = 0;
    uint32_t i;
    for (i = 0; i < 8; ++i)
        v = (v << 8) | p[i];
    return v;
}

/* Walks and validates the whole level table.  When `probe` is set, hashes
 * the key against each level and reports the first level it misses at; the
 * remaining levels are still validated so truncated or padded blobs fail. */
static int walk(const uint8_t *blob, uint32_t len, const uint8_t key[32], int probe, uint32_t *miss_level) {
    uint32_t nlevels, off = HDR_LEN, i;
    int found = -1;
    if (!blob || len < HDR_LEN)
        return -ZD_EINVAL;
    if (blob[0] != 'Z' || blob[1] != 'C' || blob[2] != 'R' || blob[3] != 'L')
        return -ZD_EINVAL;
    if (blob[4] != 1 || blob[6] != 0 || blob[7] != 0)
        return -ZD_EINVAL;
    nlevels = blob[5];
    if (nlevels == 0 || nlevels > ZCRL_MAX_LEVELS)
        return -ZD_EINVAL;
    for (i = 0; i < nlevels; ++i) {
        uint32_t m, k, nbytes, t;
        const uint8_t *bits;
        if (len - off < 8)
            return -ZD_EINVAL;
        m = be32(blob + off);
        k = blob[off + 4];
        if (m < 8 || m > (1u << 24) || (m & 7) != 0 || k == 0 || k > ZCRL_MAX_K)
            return -ZD_EINVAL;
        if (blob[off + 5] || blob[off + 6] || blob[off + 7])
            return -ZD_EINVAL;
        nbytes = m / 8;
        if (len - off - 8 < nbytes)
            return -ZD_EINVAL;
        bits = blob + off + 8;
        off += 8 + nbytes;
        if (!probe || found >= 0)
            continue;
        {
            /* per-level hash: SHA-256(level byte || key) */
            uint8_t digest[32];
            uint8_t lv = (uint8_t)i;
            struct zsha256 h;
            uint64_t h1, h2;
            zsha256_init(&h);
            zsha256_update(&h, &lv, 1);
            zsha256_update(&h, key, 32);
            zsha256_final(&h, digest);
            h1 = be64(digest);
            h2 = be64(digest + 8) | 1u;
            for (t = 0; t < k; ++t) {
                uint64_t p = (h1 + (uint64_t)t * h2) % m;
                if (!((bits[p >> 3] >> (p & 7)) & 1)) {
                    found = (int)i;
                    break;
                }
            }
        }
    }
    if (off != len)
        return -ZD_EINVAL;
    if (!probe)
        return 0;
    if (found < 0)
        return -ZD_EINVAL; /* every level matched: the last level must be empty */
    *miss_level = (uint32_t)found;
    return 0;
}

int zcrlite_check_blob(const uint8_t *blob, uint32_t len) {
    uint8_t zero[32] = {0};
    uint32_t dummy = 0;
    return walk(blob, len, zero, 0, &dummy);
}

int zcrlite_lookup(const uint8_t *blob, uint32_t len, const uint8_t issuer_key_hash[32],
                   const uint8_t *serial, uint32_t serial_len, uint8_t *result) {
    uint8_t key[32];
    struct zsha256 h;
    uint32_t miss = 0;
    int r;
    if (!issuer_key_hash || !serial || !result)
        return -ZD_EINVAL;
    while (serial_len > 1 && serial[0] == 0) {
        serial++;
        serial_len--;
    }
    if (serial_len == 0 || serial_len > ZCRL_MAX_SERIAL)
        return -ZD_EINVAL;
    if (serial_len == 1 && serial[0] == 0)
        return -ZD_EINVAL; /* serials are positive (RFC 5280 4.1.2.2) */
    zsha256_init(&h);
    zsha256_update(&h, issuer_key_hash, 32);
    zsha256_update(&h, serial, serial_len);
    zsha256_final(&h, key);
    r = walk(blob, len, key, 1, &miss);
    if (r != 0)
        return r;
    /* a miss at an even level means the certificate is outside the revoked
     * set; an odd level means it is inside it */
    *result = (uint8_t)((miss & 1) ? ZCRL_REVOKED : ZCRL_VALID);
    return 0;
}
