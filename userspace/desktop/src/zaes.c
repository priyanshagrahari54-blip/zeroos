/* AES block cipher.  See zaes.h for the contract and the timing caveat. */

#include <zeroos/desktop/zaes.h>

static uint8_t sbox_fwd[256];
static uint8_t sbox_inv[256];
static int sbox_ready;

/* Multiplication in GF(2^8) modulo x^8+x^4+x^3+x+1 (0x11b). */
static uint8_t gmul(uint8_t a, uint8_t b) {
    uint8_t p = 0;
    unsigned i;
    for (i = 0; i < 8; ++i) {
        if (b & 1)
            p ^= a;
        {
            uint8_t hi = a & 0x80;
            a = (uint8_t)(a << 1);
            if (hi)
                a ^= 0x1b;
        }
        b >>= 1;
    }
    return p;
}

static uint8_t rotl8(uint8_t x, unsigned n) {
    return (uint8_t)((x << n) | (x >> (8 - n)));
}

static void sbox_init(void) {
    unsigned x;
    if (sbox_ready)
        return;
    for (x = 0; x < 256; ++x) {
        /* multiplicative inverse by x^254 (0 maps to 0) */
        uint8_t inv = 0, b, s;
        if (x) {
            uint8_t acc = 1, base = (uint8_t)x;
            unsigned e = 254;
            while (e) {
                if (e & 1)
                    acc = gmul(acc, base);
                base = gmul(base, base);
                e >>= 1;
            }
            inv = acc;
        }
        /* FIPS 197 section 5.1.1 affine transformation */
        b = inv;
        s = (uint8_t)(b ^ rotl8(b, 1) ^ rotl8(b, 2) ^ rotl8(b, 3) ^
                      rotl8(b, 4) ^ 0x63);
        sbox_fwd[x] = s;
    }
    for (x = 0; x < 256; ++x)
        sbox_inv[sbox_fwd[x]] = (uint8_t)x;
    sbox_ready = 1;
}

static void add_round_key(uint8_t s[16], const uint8_t *rk) {
    unsigned i;
    for (i = 0; i < 16; ++i)
        s[i] ^= rk[i];
}

static void sub_bytes(uint8_t s[16]) {
    unsigned i;
    for (i = 0; i < 16; ++i)
        s[i] = sbox_fwd[s[i]];
}

static void inv_sub_bytes(uint8_t s[16]) {
    unsigned i;
    for (i = 0; i < 16; ++i)
        s[i] = sbox_inv[s[i]];
}

/* State is column-major: s[r + 4c] is row r, column c. */
static void shift_rows(uint8_t s[16]) {
    uint8_t t[16];
    unsigned r, c;
    for (r = 0; r < 4; ++r)
        for (c = 0; c < 4; ++c)
            t[r + 4 * c] = s[r + 4 * ((c + r) & 3)];
    zd_memcpy(s, t, 16);
}

static void inv_shift_rows(uint8_t s[16]) {
    uint8_t t[16];
    unsigned r, c;
    for (r = 0; r < 4; ++r)
        for (c = 0; c < 4; ++c)
            t[r + 4 * ((c + r) & 3)] = s[r + 4 * c];
    zd_memcpy(s, t, 16);
}

static void mix_columns(uint8_t s[16]) {
    unsigned c;
    for (c = 0; c < 4; ++c) {
        uint8_t *col = s + 4 * c;
        uint8_t a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3];
        col[0] = (uint8_t)(gmul(a0, 2) ^ gmul(a1, 3) ^ a2 ^ a3);
        col[1] = (uint8_t)(a0 ^ gmul(a1, 2) ^ gmul(a2, 3) ^ a3);
        col[2] = (uint8_t)(a0 ^ a1 ^ gmul(a2, 2) ^ gmul(a3, 3));
        col[3] = (uint8_t)(gmul(a0, 3) ^ a1 ^ a2 ^ gmul(a3, 2));
    }
}

static void inv_mix_columns(uint8_t s[16]) {
    unsigned c;
    for (c = 0; c < 4; ++c) {
        uint8_t *col = s + 4 * c;
        uint8_t a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3];
        col[0] = (uint8_t)(gmul(a0, 14) ^ gmul(a1, 11) ^ gmul(a2, 13) ^ gmul(a3, 9));
        col[1] = (uint8_t)(gmul(a0, 9) ^ gmul(a1, 14) ^ gmul(a2, 11) ^ gmul(a3, 13));
        col[2] = (uint8_t)(gmul(a0, 13) ^ gmul(a1, 9) ^ gmul(a2, 14) ^ gmul(a3, 11));
        col[3] = (uint8_t)(gmul(a0, 11) ^ gmul(a1, 13) ^ gmul(a2, 9) ^ gmul(a3, 14));
    }
}

int zaes_set_key(struct zaes_key *key, const uint8_t *raw, size_t key_len) {
    unsigned nk, total, i;
    uint8_t rcon = 1;
    if (!key || !raw)
        return -ZD_EINVAL;
    if (key_len != 16 && key_len != 32)
        return -ZD_EINVAL;
    sbox_init();
    nk = (unsigned)(key_len / 4);
    key->rounds = nk + 6;
    total = 4 * (key->rounds + 1); /* words */
    zd_memcpy(key->rk, raw, key_len);
    /* FIPS 197 section 5.2 key expansion, word-oriented. */
    for (i = nk; i < total; ++i) {
        uint8_t t[4];
        zd_memcpy(t, key->rk + 4 * (i - 1), 4);
        if (i % nk == 0) {
            uint8_t first = t[0];
            t[0] = (uint8_t)(sbox_fwd[t[1]] ^ rcon);
            t[1] = sbox_fwd[t[2]];
            t[2] = sbox_fwd[t[3]];
            t[3] = sbox_fwd[first];
            rcon = gmul(rcon, 2);
        } else if (nk > 6 && i % nk == 4) {
            for (unsigned j = 0; j < 4; ++j)
                t[j] = sbox_fwd[t[j]];
        }
        for (unsigned j = 0; j < 4; ++j)
            key->rk[4 * i + j] = (uint8_t)(key->rk[4 * (i - nk) + j] ^ t[j]);
    }
    return 0;
}

void zaes_encrypt_block(const struct zaes_key *key, const uint8_t in[ZAES_BLOCK],
                        uint8_t out[ZAES_BLOCK]) {
    uint8_t s[16];
    unsigned r;
    zd_memcpy(s, in, 16);
    add_round_key(s, key->rk);
    for (r = 1; r < key->rounds; ++r) {
        sub_bytes(s);
        shift_rows(s);
        mix_columns(s);
        add_round_key(s, key->rk + 16 * r);
    }
    sub_bytes(s);
    shift_rows(s);
    add_round_key(s, key->rk + 16 * key->rounds);
    zd_memcpy(out, s, 16);
    zd_memset(s, 0, sizeof(s));
}

void zaes_decrypt_block(const struct zaes_key *key, const uint8_t in[ZAES_BLOCK],
                        uint8_t out[ZAES_BLOCK]) {
    uint8_t s[16];
    unsigned r;
    zd_memcpy(s, in, 16);
    add_round_key(s, key->rk + 16 * key->rounds);
    for (r = key->rounds - 1; r >= 1; --r) {
        inv_shift_rows(s);
        inv_sub_bytes(s);
        add_round_key(s, key->rk + 16 * r);
        inv_mix_columns(s);
    }
    inv_shift_rows(s);
    inv_sub_bytes(s);
    add_round_key(s, key->rk);
    zd_memcpy(out, s, 16);
    zd_memset(s, 0, sizeof(s));
}
