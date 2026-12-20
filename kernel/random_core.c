/*
 * ZEROOS kernel entropy core (pure, host-testable).
 *
 * A ChaCha20-based CSPRNG with fast key erasure. The state is seeded by
 * SHA-256 over a domain-separated encoding of any caller-supplied entropy;
 * every generate request consumes fresh keystream blocks and then rekeys
 * from the next (unreleased) block, so knowing the output does not reveal
 * the next key. The core fails closed until a state has been seeded.
 */
#include "random.h"
#include "crypto.h"
#include "verify_core.h"
#include "kstring.h"

#define ZEROOS_RANDOM_MAX_REQUEST (1024U * 1024U)

static const uint8_t random_key_tag[] = "ZEROOS-RANDOM-KEY-v1\n";
static const uint8_t random_nonce_tag[] = "ZEROOS-RANDOM-NONCE-v1\n";

static void random_wipe(void *buffer, uint64_t length) {
    if (buffer && length)
        memset(buffer, 0, length);
}

static void random_mix(struct zeroos_random_state *state,
                       const uint8_t *entropy, uint64_t entropy_length) {
    struct zeroos_sha256_ctx context;
    uint8_t key_digest[ZEROOS_SHA256_LEN];
    uint8_t nonce_digest[ZEROOS_SHA256_LEN];

    zeroos_sha256_init(&context);
    zeroos_sha256_update(&context, random_key_tag, sizeof(random_key_tag) - 1U);
    zeroos_sha256_update(&context, state->key, ZEROOS_RANDOM_KEY_LEN);
    zeroos_sha256_update(&context, state->nonce, ZEROOS_RANDOM_NONCE_LEN);
    zeroos_sha256_update(&context, entropy, entropy_length);
    zeroos_sha256_final(&context, key_digest);

    zeroos_sha256_init(&context);
    zeroos_sha256_update(&context, random_nonce_tag,
                         sizeof(random_nonce_tag) - 1U);
    zeroos_sha256_update(&context, state->nonce, ZEROOS_RANDOM_NONCE_LEN);
    zeroos_sha256_update(&context, key_digest, sizeof(key_digest));
    zeroos_sha256_update(&context, entropy, entropy_length);
    zeroos_sha256_final(&context, nonce_digest);

    memcpy(state->key, key_digest, ZEROOS_RANDOM_KEY_LEN);
    memcpy(state->nonce, nonce_digest, ZEROOS_RANDOM_NONCE_LEN);
    state->counter = 0;
    random_wipe(&context, sizeof(context));
    random_wipe(key_digest, sizeof(key_digest));
    random_wipe(nonce_digest, sizeof(nonce_digest));
}

int zeroos_random_init_state(struct zeroos_random_state *state,
                             const uint8_t *seed, uint64_t seed_length) {
    if (!state)
        return -1;
    /* Clear first: a rejected seed must leave the state unusable, never a
     * previous valid key. */
    memset(state, 0, sizeof(*state));
    if (!seed || seed_length < ZEROOS_RANDOM_SEED_MIN)
        return -1;
    random_mix(state, seed, seed_length);
    state->generated = 0;
    state->reseeds = 0;
    state->valid = 1;
    return 0;
}

int zeroos_random_reseed(struct zeroos_random_state *state,
                         const uint8_t *entropy, uint64_t entropy_length) {
    if (!state || !state->valid || !entropy || entropy_length == 0)
        return -1;
    random_mix(state, entropy, entropy_length);
    state->reseeds++;
    return 0;
}

int zeroos_random_generate(struct zeroos_random_state *state,
                           void *out, uint64_t length) {
    uint8_t *output = (uint8_t *)out;
    uint64_t offset = 0;

    if (!state || !state->valid || (!output && length != 0) ||
        length > ZEROOS_RANDOM_MAX_REQUEST)
        return -1;
    if (length == 0)
        return 0;
    while (offset < length) {
        uint8_t block[64];
        uint64_t chunk = length - offset;

        if (chunk > sizeof(block))
            chunk = sizeof(block);
        zeroos_chacha20_block(state->key, state->counter, state->nonce, block);
        state->counter++;
        memcpy(output + offset, block, chunk);
        random_wipe(block, sizeof(block));
        offset += chunk;
    }
    /* Fast key erasure: the next unreleased block becomes the new key. The
     * counter restarts at zero because the key itself is new, so the
     * (key, nonce, counter) triple is never reused. */
    {
        uint8_t rekey[64];

        zeroos_chacha20_block(state->key, state->counter, state->nonce, rekey);
        memcpy(state->key, rekey, ZEROOS_RANDOM_KEY_LEN);
        random_wipe(rekey, sizeof(rekey));
    }
    state->counter = 0;
    state->generated += length;
    return 0;
}

/* ---- fast non-cryptographic PRNG (SplitMix64, separate state) ---- */

static const uint8_t fast_seed_tag[] = "ZEROOS-FAST-PRNG-v1\n";

int zeroos_fast_prng_seed(struct zeroos_fast_prng *prng,
                          const uint8_t *seed, uint64_t seed_len) {
    struct zeroos_sha256_ctx context;
    uint8_t digest[ZEROOS_SHA256_LEN];

    if (!prng)
        return -1;
    memset(prng, 0, sizeof(*prng));
    if (!seed || seed_len == 0)
        return -1;
    zeroos_sha256_init(&context);
    zeroos_sha256_update(&context, fast_seed_tag, sizeof(fast_seed_tag) - 1U);
    zeroos_sha256_update(&context, seed, seed_len);
    zeroos_sha256_final(&context, digest);
    memcpy(&prng->state[0], digest, sizeof(uint64_t));
    memcpy(&prng->state[1], digest + sizeof(uint64_t), sizeof(uint64_t));
    prng->state[0] ^= prng->state[1];
    if (prng->state[0] == 0)
        prng->state[0] = 0x9e3779b97f4a7c15ULL;
    prng->draws = 0;
    random_wipe(&context, sizeof(context));
    random_wipe(digest, sizeof(digest));
    return 0;
}

uint64_t zeroos_fast_prng_next(struct zeroos_fast_prng *prng) {
    uint64_t z;

    if (!prng || prng->state[0] == 0)
        return 0;
    z = (prng->state[0] += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    prng->draws++;
    return z ^ (z >> 31);
}

int zeroos_fast_prng_bytes(struct zeroos_fast_prng *prng, void *out,
                           uint64_t length) {
    uint8_t *output = (uint8_t *)out;
    uint64_t offset = 0;

    if (!prng || (!output && length != 0))
        return -1;
    if (prng->state[0] == 0)
        return -1;
    while (offset < length) {
        uint64_t value = zeroos_fast_prng_next(prng);
        uint64_t chunk = length - offset;

        if (chunk > sizeof(value))
            chunk = sizeof(value);
        memcpy(output + offset, &value, chunk);
        offset += chunk;
    }
    return 0;
}

/* ---- pure boot-entropy sample derivation ---- */

static const uint8_t entropy_seed_tag[] = "ZEROOS-BOOT-ENTROPY-v1\n";

_Static_assert(ZEROOS_RANDOM_ENTROPY_SEED_LEN == ZEROOS_SHA256_LEN,
               "entropy seed length must equal the SHA-256 digest length");

uint32_t zeroos_entropy_source_mask(const struct zeroos_entropy_samples *s) {
    uint32_t mask = 0;

    if (!s)
        return 0;
    if (s->rdrand_draws > 0)
        mask |= 1U << 0;
    if (s->tsc != 0)
        mask |= 1U << 1;
    if (s->ticks != 0)
        mask |= 1U << 2;
    if (s->wall != 0)
        mask |= 1U << 3;
    if (s->stack != 0)
        mask |= 1U << 4;
    if (s->cpu_identity != 0)
        mask |= 1U << 5;
    return mask;
}

int zeroos_entropy_build_seed(const struct zeroos_entropy_samples *samples,
                              uint8_t seed[ZEROOS_RANDOM_ENTROPY_SEED_LEN],
                              uint32_t *source_mask_out) {
    struct zeroos_sha256_ctx context;
    uint32_t mask;

    if (!samples || !seed)
        return -1;
    mask = zeroos_entropy_source_mask(samples);
    if (zeroos_random_source_gate(mask) != 0)
        return -1;
    zeroos_sha256_init(&context);
    zeroos_sha256_update(&context, entropy_seed_tag,
                         sizeof(entropy_seed_tag) - 1U);
    zeroos_sha256_update(&context, (const uint8_t *)&samples->tsc,
                         sizeof(samples->tsc));
    zeroos_sha256_update(&context, (const uint8_t *)&samples->ticks,
                         sizeof(samples->ticks));
    zeroos_sha256_update(&context, (const uint8_t *)&samples->wall,
                         sizeof(samples->wall));
    zeroos_sha256_update(&context, (const uint8_t *)&samples->stack,
                         sizeof(samples->stack));
    zeroos_sha256_update(&context, (const uint8_t *)&samples->cpu_identity,
                         sizeof(samples->cpu_identity));
    zeroos_sha256_update(&context,
                         (const uint8_t *)&samples->rdrand_draws,
                         sizeof(samples->rdrand_draws));
    for (uint32_t i = 0; i < 4U; ++i)
        zeroos_sha256_update(&context, (const uint8_t *)&samples->rdrand[i],
                             sizeof(samples->rdrand[i]));
    zeroos_sha256_final(&context, seed);
    if (source_mask_out)
        *source_mask_out = mask;
    random_wipe(&context, sizeof(context));
    return 0;
}

int zeroos_random_source_gate(uint32_t source_mask) {
    uint32_t bits = 0;

    for (uint32_t i = 0; i < 32U; ++i)
        bits += (source_mask >> i) & 1U;
    return bits >= ZEROOS_RANDOM_MIN_SOURCES ? 0 : -1;
}

int zeroos_random_self_test(void) {
    static const uint8_t seed_a[16] = {
        0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
        0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff
    };
    uint8_t seed_b[16];
    struct zeroos_random_state state_a, state_b, state_c;
    uint8_t first_a[32], first_b[32], second_a[32];
    uint8_t direct[64], reseeded[16], plain[16];
    uint64_t i;

    for (i = 0; i < sizeof(seed_b); ++i)
        seed_b[i] = seed_a[i];
    seed_b[7] ^= 0x5aU;

    /* Fail closed before a seed is accepted. */
    if (zeroos_random_init_state(0, seed_a, sizeof(seed_a)) != -1)
        return -1;
    if (zeroos_random_init_state(&state_a, 0, sizeof(seed_a)) != -1)
        return -1;
    if (zeroos_random_init_state(&state_a, seed_a,
                                 ZEROOS_RANDOM_SEED_MIN - 1U) != -1)
        return -1;
    if (zeroos_random_generate(&state_a, first_a, sizeof(first_a)) != -1)
        return -1;
    if (zeroos_random_init_state(&state_a, seed_a, sizeof(seed_a)) != 0)
        return -1;
    if (!state_a.valid)
        return -1;
    if (zeroos_random_generate(&state_a, 0, 4) != -1)
        return -1;
    if (zeroos_random_generate(&state_a, first_a, 0) != 0)
        return -1;
    if (zeroos_random_reseed(&state_a, 0, 8) != -1)
        return -1;
    if (zeroos_random_reseed(&state_a, seed_b, 0) != -1)
        return -1;

    /* Same seed, same first output: the generator is deterministic. */
    if (zeroos_random_init_state(&state_a, seed_a, sizeof(seed_a)) != 0 ||
        zeroos_random_init_state(&state_b, seed_a, sizeof(seed_a)) != 0 ||
        zeroos_random_generate(&state_a, first_a, sizeof(first_a)) != 0 ||
        zeroos_random_generate(&state_b, first_b, sizeof(first_b)) != 0)
        return -1;
    if (memcmp(first_a, first_b, sizeof(first_a)) != 0)
        return -1;
    for (i = 0; i < sizeof(first_a); ++i) {
        if (first_a[i] != 0)
            break;
    }
    if (i == sizeof(first_a))
        return -1; /* all-zero output is never acceptable */

    /* Different seed, different output. */
    if (zeroos_random_init_state(&state_c, seed_b, sizeof(seed_b)) != 0 ||
        zeroos_random_generate(&state_c, second_a, sizeof(second_a)) != 0)
        return -1;
    if (memcmp(first_a, second_a, sizeof(first_a)) == 0)
        return -1;

    /* Fast key erasure: after a request the key and nonce are replaced, and
     * the next request continues under the new key, never the old stream. */
    if (zeroos_random_init_state(&state_a, seed_a, sizeof(seed_a)) != 0 ||
        zeroos_random_generate(&state_a, first_a, sizeof(first_a)) != 0 ||
        zeroos_random_generate(&state_a, second_a, sizeof(second_a)) != 0)
        return -1;
    if (zeroos_random_init_state(&state_c, seed_a, sizeof(seed_a)) != 0 ||
        zeroos_random_generate(&state_c, direct, sizeof(direct)) != 0)
        return -1;
    if (memcmp(first_a, direct, sizeof(first_a)) != 0)
        return -1;
    if (memcmp(second_a, direct + sizeof(first_a), sizeof(second_a)) == 0)
        return -1;
    if (state_a.generated != sizeof(first_a) * 2U)
        return -1;
    if (state_a.reseeds != 0)
        return -1;
    if (state_c.counter != 0)
        return -1;

    /* Reseeding changes the stream and is accounted for. */
    if (zeroos_random_init_state(&state_b, seed_a, sizeof(seed_a)) != 0 ||
        zeroos_random_generate(&state_b, plain, sizeof(plain)) != 0)
        return -1;
    if (memcmp(plain, first_a, sizeof(plain)) != 0)
        return -1;
    if (zeroos_random_reseed(&state_b, seed_b, sizeof(seed_b)) != 0 ||
        zeroos_random_reseed(&state_b, seed_b, sizeof(seed_b)) != 0)
        return -1;
    if (state_b.reseeds != 2)
        return -1;
    if (zeroos_random_generate(&state_b, reseeded, sizeof(reseeded)) != 0)
        return -1;
    if (memcmp(reseeded, first_a, sizeof(reseeded)) == 0)
        return -1;

    random_wipe(&state_a, sizeof(state_a));
    random_wipe(&state_b, sizeof(state_b));
    random_wipe(&state_c, sizeof(state_c));
    random_wipe(first_a, sizeof(first_a));
    random_wipe(first_b, sizeof(first_b));
    random_wipe(second_a, sizeof(second_a));
    random_wipe(direct, sizeof(direct));
    random_wipe(reseeded, sizeof(reseeded));
    random_wipe(plain, sizeof(plain));
    return 0;
}
