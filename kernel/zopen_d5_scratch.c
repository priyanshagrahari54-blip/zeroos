#include "zopen_d5_scratch.h"

/* ---- 1. Real FIPS 180-4 SHA-256 ---- */

static const uint32_t K256[64] = {
    0x428a2f98U,0x71374491U,0xb5c0fbcfU,0xe9b5dba5U,0x3956c25bU,0x59f111f1U,0x923f82a4U,0xab1c5ed5U,
    0xd807aa98U,0x12835b01U,0x243185beU,0x550c7dc3U,0x72be5d74U,0x80deb1feU,0x9bdc06a7U,0xc19bf174U,
    0xe49b69c1U,0xefbe4786U,0x0fc19dc6U,0x240ca1ccU,0x2de92c6fU,0x4a7484aaU,0x5cb0a9dcU,0x76f988daU,
    0x983e5152U,0xa831c66dU,0xb00327c8U,0xbf597fc7U,0xc6e00bf3U,0xd5a79147U,0x06ca6351U,0x14292967U,
    0x27b70a85U,0x2e1b2138U,0x4d2c6dfcU,0x53380d13U,0x650a7354U,0x766a0abbU,0x81c2c92eU,0x92722c85U,
    0xa2bfe8a1U,0xa81a664bU,0xc24b8b70U,0xc76c51a3U,0xd192e819U,0xd6990624U,0xf40e3585U,0x106aa070U,
    0x19a4c116U,0x1e376c08U,0x2748774cU,0x34b0bcb5U,0x391c0cb3U,0x4ed8aa4aU,0x5b9cca4fU,0x682e6ff3U,
    0x748f82eeU,0x78a5636fU,0x84c87814U,0x8cc70208U,0x90befffaU,0xa4506cebU,0xbef9a3f7U,0xc67178f2U
};

static uint32_t rotr32(uint32_t x, uint32_t n) { return (x >> n) | (x << (32U - n)); }

static void sha256_compress(uint32_t h[8], const uint8_t blk[64])
{
    uint32_t w[64], a, b, c, d, e, f, g, hh, t1, t2, i;
    for (i = 0U; i < 16U; ++i) {
        w[i] = ((uint32_t)blk[i * 4U] << 24) | ((uint32_t)blk[i * 4U + 1U] << 16) |
               ((uint32_t)blk[i * 4U + 2U] << 8) | (uint32_t)blk[i * 4U + 3U];
    }
    for (i = 16U; i < 64U; ++i) {
        uint32_t s0 = rotr32(w[i - 15U], 7U) ^ rotr32(w[i - 15U], 18U) ^ (w[i - 15U] >> 3);
        uint32_t s1 = rotr32(w[i - 2U], 17U) ^ rotr32(w[i - 2U], 19U) ^ (w[i - 2U] >> 10);
        w[i] = w[i - 16U] + s0 + w[i - 7U] + s1;
    }
    a = h[0]; b = h[1]; c = h[2]; d = h[3];
    e = h[4]; f = h[5]; g = h[6]; hh = h[7];
    for (i = 0U; i < 64U; ++i) {
        uint32_t S1 = rotr32(e, 6U) ^ rotr32(e, 11U) ^ rotr32(e, 25U);
        uint32_t ch = (e & f) ^ ((~e) & g);
        t1 = hh + S1 + ch + K256[i] + w[i];
        uint32_t S0 = rotr32(a, 2U) ^ rotr32(a, 13U) ^ rotr32(a, 22U);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        t2 = S0 + maj;
        hh = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

void zsha256_hash(const uint8_t *data, uint32_t len, uint8_t out_digest[32])
{
    uint32_t h[8] = {
        0x6a09e667U,0xbb67ae85U,0x3c6ef372U,0xa54ff53aU,
        0x510e527fU,0x9b05688cU,0x1f83d9abU,0x5be0cd19U
    };
    uint8_t blk[64];
    uint32_t pos = 0U, rem, i;
    uint64_t bitlen = (uint64_t)len * 8ULL;
    if (!out_digest || (!data && len > 0U)) return;

    while (len - pos >= 64U) {
        sha256_compress(h, data + pos);
        pos += 64U;
    }
    rem = len - pos;
    for (i = 0U; i < 64U; ++i) blk[i] = 0U;
    for (i = 0U; i < rem; ++i) blk[i] = data[pos + i];
    blk[rem] = 0x80U;
    if (rem >= 56U) {
        sha256_compress(h, blk);
        for (i = 0U; i < 64U; ++i) blk[i] = 0U;
    }
    for (i = 0U; i < 8U; ++i) {
        blk[56U + i] = (uint8_t)((bitlen >> (56U - i * 8U)) & 0xFFU);
    }
    sha256_compress(h, blk);
    for (i = 0U; i < 8U; ++i) {
        out_digest[i * 4U]      = (uint8_t)((h[i] >> 24) & 0xFFU);
        out_digest[i * 4U + 1U] = (uint8_t)((h[i] >> 16) & 0xFFU);
        out_digest[i * 4U + 2U] = (uint8_t)((h[i] >> 8) & 0xFFU);
        out_digest[i * 4U + 3U] = (uint8_t)(h[i] & 0xFFU);
    }
}

int zsha256_equal_ct(const uint8_t a[32], const uint8_t b[32])
{
    uint8_t diff = 0U;
    if (!a || !b) return 0;
    for (uint32_t i = 0U; i < 32U; ++i) diff |= (uint8_t)(a[i] ^ b[i]);
    return (diff == 0U) ? 1 : 0;
}

/* ---- 2. Open 4:1 IMA-ADPCM Stereo Codec ---- */

static const int8_t IMA_IDX_TBL[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };
static const int16_t IMA_STEP_TBL[89] = {
    7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,45,50,55,60,66,73,80,88,97,107,
    118,130,143,157,173,190,209,230,253,279,307,337,371,408,449,494,544,598,658,724,796,
    876,963,1060,1166,1282,1411,1552,1707,1878,2066,2272,2499,2749,3024,3327,3660,4026,
    4428,4871,5358,5894,6484,7132,7845,8630,9493,10442,11487,12635,13899,15289,16818,
    18500,20350,22385,24623,27086,29794,32767
};

void zima_init(struct zima_state *st)
{
    if (!st) return;
    st->pred = 0; st->step_idx = 0;
    st->pad[0] = 0U; st->pad[1] = 0U; st->pad[2] = 0U;
}

uint8_t zima_encode_sample(struct zima_state *st, int16_t pcm)
{
    if (!st) return 0U;
    if (st->step_idx < 0)  st->step_idx = 0;
    if (st->step_idx > 88) st->step_idx = 88;
    int32_t step = IMA_STEP_TBL[(int)st->step_idx];
    int32_t diff = (int32_t)pcm - st->pred;
    uint8_t nib = 0U;
    int32_t dq = step >> 3;
    if (diff < 0) { nib = 8U; diff = -diff; }
    if (diff >= step)       { nib |= 4U; diff -= step;       dq += step; }
    if (diff >= (step >> 1)) { nib |= 2U; diff -= (step >> 1); dq += (step >> 1); }
    if (diff >= (step >> 2)) { nib |= 1U; dq += (step >> 2); }
    st->pred += (nib & 8U) ? -dq : dq;
    if (st->pred > 32767)  st->pred = 32767;
    if (st->pred < -32768) st->pred = -32768;
    st->step_idx = (int8_t)(st->step_idx + IMA_IDX_TBL[nib & 7U]);
    if (st->step_idx < 0)  st->step_idx = 0;
    if (st->step_idx > 88) st->step_idx = 88;
    return nib;
}

int16_t zima_decode_sample(struct zima_state *st, uint8_t nibble)
{
    if (!st) return 0;
    if (st->step_idx < 0)  st->step_idx = 0;
    if (st->step_idx > 88) st->step_idx = 88;
    uint8_t nib = (uint8_t)(nibble & 0x0FU);
    int32_t step = IMA_STEP_TBL[(int)st->step_idx];
    int32_t dq = step >> 3;
    if (nib & 4U) dq += step;
    if (nib & 2U) dq += (step >> 1);
    if (nib & 1U) dq += (step >> 2);
    st->pred += (nib & 8U) ? -dq : dq;
    if (st->pred > 32767)  st->pred = 32767;
    if (st->pred < -32768) st->pred = -32768;
    st->step_idx = (int8_t)(st->step_idx + IMA_IDX_TBL[nib & 7U]);
    if (st->step_idx < 0)  st->step_idx = 0;
    if (st->step_idx > 88) st->step_idx = 88;
    return (int16_t)st->pred;
}

/* ---- 3. Open 3D Binaural ITD Delay-Line + Head-Shadow LPF ---- */

static int16_t clamp16(int32_t x)
{
    if (x > 32767)  return 32767;
    if (x < -32768) return -32768;
    return (int16_t)x;
}

void zhrtf_init(struct zhrtf_ctx *ctx)
{
    uint32_t i;
    if (!ctx) return;
    for (i = 0U; i < ZHRTF_DELAY_MAX; ++i) { ctx->delay_l[i] = 0; ctx->delay_r[i] = 0; }
    ctx->wr_idx = 0U; ctx->pad = 0U; ctx->lpf_l = 0; ctx->lpf_r = 0;
}

void zhrtf_process_stereo(struct zhrtf_ctx *ctx, int16_t *pcm_lr,
                          uint32_t frames, int8_t azimuth_deg,
                          uint8_t room_q8)
{
    int32_t az = (int32_t)azimuth_deg;
    uint32_t itd_l, itd_r, i;
    if (!ctx || !pcm_lr) return;
    if (az < -90) az = -90;
    if (az > 90)  az = 90;
    itd_l = (az > 0) ? (uint32_t)((az * 20) / 90) : 0U;
    itd_r = (az < 0) ? (uint32_t)(((-az) * 20) / 90) : 0U;

    for (i = 0U; i < frames; ++i) {
        uint8_t wi = ctx->wr_idx;
        int16_t in_l = pcm_lr[i * 2U];
        int16_t in_r = pcm_lr[i * 2U + 1U];
        ctx->delay_l[wi] = in_l;
        ctx->delay_r[wi] = in_r;
        int32_t dl = (int32_t)ctx->delay_l[(wi - itd_l) & (ZHRTF_DELAY_MAX - 1U)];
        int32_t dr = (int32_t)ctx->delay_r[(wi - itd_r) & (ZHRTF_DELAY_MAX - 1U)];
        /* 1-pole head-shadow low-pass filter on far ear + subtle room tap. */
        ctx->lpf_l = (int16_t)((ctx->lpf_l * 3 + dl) >> 2);
        ctx->lpf_r = (int16_t)((ctx->lpf_r * 3 + dr) >> 2);
        int32_t ref = (int32_t)ctx->delay_l[(wi - 28U) & (ZHRTF_DELAY_MAX - 1U)] +
                      (int32_t)ctx->delay_r[(wi - 28U) & (ZHRTF_DELAY_MAX - 1U)];
        int32_t rv = (ref * (int32_t)room_q8) >> 10;
        pcm_lr[i * 2U]      = clamp16(((az > 0) ? ctx->lpf_l : dl) + rv);
        pcm_lr[i * 2U + 1U] = clamp16(((az < 0) ? ctx->lpf_r : dr) + rv);
        ctx->wr_idx = (uint8_t)((wi + 1U) & (ZHRTF_DELAY_MAX - 1U));
    }
}

/* ---- 4. Open 802.11n Minstrel-Style Rate Control + Beacon IE Scanner ---- */

/* Nominal 802.11n 20 MHz SGI PHY Mbps (MCS 0..7) */
static const uint16_t MCS_MBPS[Z80211_MCS_COUNT] = { 7, 14, 21, 28, 43, 57, 65, 72 };

void z80211_rc_init(struct z80211_rc *rc)
{
    uint32_t i;
    if (!rc) return;
    for (i = 0U; i < Z80211_MCS_COUNT; ++i) {
        rc->prob_q8[i] = 192U; /* 75% initial optimism */
        rc->attempts[i] = 0U;
    }
    rc->best_mcs = 4U;
    rc->probe_mcs = 5U;
    rc->pad = 0U;
}

void z80211_rc_report(struct z80211_rc *rc, uint8_t mcs, int success)
{
    uint32_t i, best_tp = 0U;
    uint8_t best = 0U;
    if (!rc || mcs >= Z80211_MCS_COUNT) return;
    rc->attempts[mcs]++;
    /* EWMA: 75% old + 25% new */
    rc->prob_q8[mcs] = (uint16_t)((rc->prob_q8[mcs] * 3U + (success ? 256U : 0U)) >> 2);
    for (i = 0U; i < Z80211_MCS_COUNT; ++i) {
        uint32_t tp = (uint32_t)MCS_MBPS[i] * (uint32_t)rc->prob_q8[i];
        if (tp > best_tp) { best_tp = tp; best = (uint8_t)i; }
    }
    rc->best_mcs = best;
    rc->probe_mcs = (best + 1U < Z80211_MCS_COUNT) ? (uint8_t)(best + 1U) : best;
}

int z80211_parse_beacon_ies(const uint8_t *ies, uint32_t len,
                            struct z80211_beacon_info *out)
{
    uint32_t pos = 0U;
    if (!ies || !out) return -1;
    out->ssid[0] = '\0'; out->ssid_len = 0U;
    out->channel = 0U; out->has_rsn_wpa2 = 0U; out->has_ht_80211n = 0U;
    while (len - pos >= 2U) {
        uint8_t id = ies[pos];
        uint8_t elen = ies[pos + 1U];
        pos += 2U;
        if (elen > len - pos) return -1;
        if (id == 0U && elen <= 32U) {
            for (uint32_t i = 0U; i < elen; ++i) out->ssid[i] = (char)ies[pos + i];
            out->ssid[elen] = '\0';
            out->ssid_len = elen;
        } else if (id == 3U && elen == 1U) {
            out->channel = ies[pos];
        } else if (id == 48U) {
            out->has_rsn_wpa2 = 1U;
        } else if (id == 45U) {
            out->has_ht_80211n = 1U;
        }
        pos += elen;
    }
    return 0;
}

/* ---- 5. Mini Stack-Based Portable App VM ---- */

int zsvm_exec(const struct zsvm_insn *prog, uint32_t count,
              uint32_t max_fuel, int32_t *out_val)
{
    int32_t stk[16];
    uint32_t sp = 0U, pc = 0U, fuel = 0U;
    if (!prog || !out_val || count == 0U) return -1;
    while (pc < count) {
        const struct zsvm_insn *in = &prog[pc++];
        if (fuel >= max_fuel) return -1;
        fuel++;
        switch (in->op) {
        case ZSVM_PUSH:
            if (sp >= 16U) return -1;
            stk[sp++] = in->arg;
            break;
        case ZSVM_ADD:
            if (sp < 2U) return -1;
            stk[sp - 2U] = (int32_t)((uint32_t)stk[sp - 2U] + (uint32_t)stk[sp - 1U]); sp--;
            break;
        case ZSVM_SUB:
            if (sp < 2U) return -1;
            stk[sp - 2U] = (int32_t)((uint32_t)stk[sp - 2U] - (uint32_t)stk[sp - 1U]); sp--;
            break;
        case ZSVM_MUL:
            if (sp < 2U) return -1;
            stk[sp - 2U] = (int32_t)((uint32_t)stk[sp - 2U] * (uint32_t)stk[sp - 1U]); sp--;
            break;
        case ZSVM_DUP:
            if (sp == 0U || sp >= 16U) return -1;
            stk[sp] = stk[sp - 1U]; sp++;
            break;
        case ZSVM_RET:
            if (sp == 0U) return -1;
            *out_val = stk[sp - 1U];
            return 0;
        default:
            return -1;
        }
    }
    return -1;
}
