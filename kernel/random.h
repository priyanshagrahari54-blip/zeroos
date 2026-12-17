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

#endif
