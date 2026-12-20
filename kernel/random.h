#ifndef ZEROOS_RANDOM_H
#define ZEROOS_RANDOM_H

#include "types.h"

/*
 * Kernel entropy core: a CSPRNG (ChaCha20 keystream with fast key erasure,
 * rekeyed after every request) seeded from the hardware sources actually
 * available at boot.
 *
 * Contract:
 *  - The kernel state is only "ready" after random_init() has mixed at
 *    least two distinct non-zero entropy sources. random_fill() fails closed
 *    (-1) while the state is not ready, so Ring-3 never observes
 *    cryptographic randomness before readiness.
 *  - Sources are mixed, never trusted individually: RDRAND (when the CPU
 *    advertises it), the TSC, the PIT tick counter, the CMOS wall clock and
 *    stack address entropy all feed one SHA-256 mixing step.
 *  - The state is rekeyed after every generate request, so output bytes
 *    cannot be used to recover previous state.
 *  - Key material is never written to serial logs; local copies are wiped
 *    after use.
 *
 * The explicit-state functions (zeroos_random_init_state,
 * zeroos_random_reseed, zeroos_random_generate) live in random_core.c and
 * are pure and host-testable; random.c wraps a single kernel state under a
 * spinlock and gathers the boot entropy.
 */

#define ZEROOS_RANDOM_KEY_LEN 32U
#define ZEROOS_RANDOM_NONCE_LEN 12U
#define ZEROOS_RANDOM_SEED_MIN 16U

/* Minimum number of distinct non-zero entropy sources a boot must supply
 * before the kernel CSPRNG is allowed to become ready (fail-closed gate). */
#define ZEROOS_RANDOM_MIN_SOURCES 2U
/* Length of the derived boot-entropy seed (matches ZEROOS_SHA256_LEN; pinned
 * by a static assert in kernel/random.c so random.h stays dependency-free). */
#define ZEROOS_RANDOM_ENTROPY_SEED_LEN 32U

/*
 * Fast non-cryptographic PRNG (Section O): a SplitMix64 generator kept in a
 * state that is completely separate from the CSPRNG above. It exists so that
 * kernel-internal jitter (ephemeral-port hints, hash seeds, backoff) never
 * consumes or advances the cryptographic stream, and it is NEVER exposed
 * through ZEROOS_SYS_RANDOM: only zeroos_random_generate() serves Ring-3.
 */
struct zeroos_fast_prng {
    uint64_t state[2];
    uint64_t draws;
};

struct zeroos_random_state {
    uint8_t key[ZEROOS_RANDOM_KEY_LEN];
    uint8_t nonce[ZEROOS_RANDOM_NONCE_LEN];
    uint32_t counter;
    uint64_t generated;
    uint32_t reseeds;
    uint8_t valid;
};

/* Seed a state from arbitrary seed bytes (>= ZEROOS_RANDOM_SEED_MIN).
 * Returns 0 on success, -1 on invalid arguments (fail closed: a NULL or
 * undersized seed never produces a usable state). */
int zeroos_random_init_state(struct zeroos_random_state *state,
                             const uint8_t *seed, uint64_t seed_len);

/* Mix additional entropy into an existing state and rekey it. Returns 0 on
 * success, -1 for invalid arguments or an unusable state. */
int zeroos_random_reseed(struct zeroos_random_state *state,
                         const uint8_t *entropy, uint64_t entropy_len);

/* Fill `out` with `length` pseudo-random bytes. Returns 0 on success, -1
 * when the state is not ready or arguments are invalid. */
int zeroos_random_generate(struct zeroos_random_state *state,
                           void *out, uint64_t length);

/* Deterministic state-machine self-test (host and guest safe); returns 0
 * when the CSPRNG core satisfies its published properties. */
int zeroos_random_self_test(void);

/* ---- fast non-cryptographic PRNG (pure, host-testable) ---- */

/* Seed the fast generator from arbitrary seed bytes (>= 1 byte). The seed is
 * domain-separated from the CSPRNG with its own SHA-256 tag, so the same
 * seed bytes never produce the CSPRNG's keystream. Returns 0 on success,
 * -1 on invalid arguments. */
int zeroos_fast_prng_seed(struct zeroos_fast_prng *prng,
                          const uint8_t *seed, uint64_t seed_len);

/* One 64-bit fast draw. Returns 0 (with the state untouched) when `prng` is
 * NULL or was never seeded. */
uint64_t zeroos_fast_prng_next(struct zeroos_fast_prng *prng);

/* Fill `out` from the fast generator. Returns 0 on success, -1 on invalid
 * arguments or an unseeded state. */
int zeroos_fast_prng_bytes(struct zeroos_fast_prng *prng, void *out,
                           uint64_t length);

/* One boot's worth of raw entropy samples (Section O fail-closed gate). */
struct zeroos_entropy_samples {
    uint64_t rdrand[4];
    uint32_t rdrand_draws;
    uint64_t tsc;
    uint64_t ticks;
    uint64_t wall;
    uint64_t stack;
    uint64_t cpu_identity;
};

/* Bitmask of the distinct non-zero sources present in `samples` (bit 0 =
 * RDRAND draws, 1 = TSC, 2 = PIT ticks, 3 = CMOS wall clock, 4 = stack
 * address, 5 = CPU identity). */
uint32_t zeroos_entropy_source_mask(const struct zeroos_entropy_samples *samples);

/* Derive the CSPRNG seed from `samples`. Returns 0 on success (writing the
 * 32-byte seed and, when non-NULL, the source mask), -1 when fewer than
 * ZEROOS_RANDOM_MIN_SOURCES distinct sources are present: the fail-closed
 * decision behind a boot that cannot produce randomness. */
int zeroos_entropy_build_seed(const struct zeroos_entropy_samples *samples,
                              uint8_t seed[ZEROOS_RANDOM_ENTROPY_SEED_LEN],
                              uint32_t *source_mask_out);

/* Entropy-source readiness gate: returns 0 when `source_mask` holds at least
 * ZEROOS_RANDOM_MIN_SOURCES distinct bits (each bit is one non-zero source),
 * -1 otherwise. Pure, so the fail-closed decision is host-testable. */
int zeroos_random_source_gate(uint32_t source_mask);

/* ---- kernel module state (implemented in random.c) ---- */

/* Gather early-boot entropy and seed the kernel state. Returns 0 when the
 * state is ready, -1 when no usable entropy sources exist (fail closed). */
int random_init(void);

/* True once random_init() succeeded. */
int random_ready(void);

/* Fill a kernel buffer from the kernel state. Returns 0, or -1 when the
 * state is not ready or arguments are invalid. */
int random_fill(void *buffer, uint64_t length);

/* One 64-bit value from the kernel state, 0 when not ready. */
uint64_t random_u64(void);

/* Kernel-level self-test: requires random_init() to have produced a ready
 * state and verifies consecutive outputs differ. Returns 0 on success. */
int random_self_test(void);

/* Number of distinct entropy sources mixed by the last random_init(). */
uint32_t random_source_count(void);

/* ---- kernel fast PRNG module state (implemented in random.c) ---- */

/* Fast non-cryptographic draw for kernel-internal jitter. Never touches the
 * CSPRNG state and is never exposed through ZEROOS_SYS_RANDOM. Returns 0
 * while the fast layer is not seeded (callers must treat 0 as "no hint"). */
uint64_t fast_random_u64(void);

/* True once the fast layer has been seeded from the CSPRNG. */
int fast_random_ready(void);

#endif
