/*
 * Kernel entropy module: gathers boot entropy and exposes the single kernel
 * CSPRNG state from random_core.c to the syscall and kernel callers.
 */
#include "random.h"
#include "cpu.h"
#include "sync.h"
#include "timer.h"
#include "verify_core.h"
#include "kstring.h"

static struct zeroos_random_state kernel_random;
static struct spinlock random_lock;
static volatile int random_initialized;
static uint32_t random_sources;

/* Kernel fast PRNG state (Section O): seeded from one CSPRNG draw at init,
 * advanced only by fast_random_u64(), never linked to the CSPRNG state. */
static struct zeroos_fast_prng kernel_fast;
static struct spinlock fast_lock;
static volatile int fast_initialized;

static int rdrand64(uint64_t *value) {
    uint64_t result = 0;
    uint8_t ok = 0;
    uint32_t attempt;

    if (!cpu_has(ZEROOS_CPU_FEATURE_RDRAND))
        return -1;
    /* RDRAND can (rarely) fail transiently; bounded retry keeps the boot
     * deterministic even on a broken or emulated source. */
    for (attempt = 0; attempt < 16U; ++attempt) {
        __asm__ volatile ("rdrand %0; setc %1"
                          : "=r"(result), "=qm"(ok) : : "cc");
        if (ok && result != 0) {
            *value = result;
            return 0;
        }
    }
    return -1;
}

static int random_build_seed(uint8_t seed[ZEROOS_SHA256_LEN], uint32_t *sources) {
    struct zeroos_entropy_samples samples;
    const struct cpu_info *info = cpu_info();

    memset(&samples, 0, sizeof(samples));
    samples.tsc = cpu_read_tsc();
    samples.ticks = timer_ticks();
    samples.wall = timer_wallclock_unix_seconds();
    samples.stack = (uint64_t)(uintptr_t)&samples;
    for (uint32_t i = 0; i < 4U; ++i) {
        if (rdrand64(&samples.rdrand[i]) == 0)
            samples.rdrand_draws++;
    }
    samples.cpu_identity = ((uint64_t)info->family << 32) |
                           ((uint64_t)info->model << 16) |
                           (uint64_t)info->stepping;
    samples.cpu_identity ^= info->features;
#ifdef ZEROOS_TEST_ENTROPY_STARVATION
    /* Certification-only fault injection: model a VM that offered exactly
     * one usable source (no RDRAND, zero tick/CMOS/stack entropy). The pure
     * core's gate must still refuse to seed, so random_init() fails closed
     * and the kernel panics instead of exposing a weak generator. */
    memset(&samples, 0, sizeof(samples));
    samples.ticks = 1;
#endif
    /* The pure core makes the fail-closed decision (>= 2 distinct sources)
     * and the SHA-256 seed derivation; this wrapper only gathers samples. */
    if (zeroos_entropy_build_seed(&samples, seed, sources) != 0) {
        memset(&samples, 0, sizeof(samples));
        return -1;
    }
    memset(&samples, 0, sizeof(samples));
    return 0;
}

int random_init(void) {
    uint8_t seed[ZEROOS_SHA256_LEN];
    uint32_t sources = 0;

    spinlock_init_rank(&random_lock,LOCK_RANK_RANDOM);
    memset(&kernel_random, 0, sizeof(kernel_random));
    random_initialized = 0;
    random_sources = 0;
    spinlock_init_rank(&fast_lock,LOCK_RANK_RANDOM);
    memset(&kernel_fast,0,sizeof(kernel_fast));
    fast_initialized = 0;
    if (random_build_seed(seed, &sources) != 0) {
        memset(seed, 0, sizeof(seed));
        return -1;
    }
    if (zeroos_random_init_state(&kernel_random, seed, sizeof(seed)) != 0) {
        memset(seed, 0, sizeof(seed));
        return -1;
    }
    memset(seed, 0, sizeof(seed));
    random_sources = sources;
    random_initialized = 1;
    /* Seed the non-cryptographic fast layer from one 32-byte CSPRNG draw.
     * After this point kernel jitter uses the fast generator and never
     * advances or reveals the cryptographic stream. */
    {
        uint8_t fast_seed[ZEROOS_SHA256_LEN];
        if (random_fill(fast_seed, sizeof(fast_seed)) == 0 &&
            zeroos_fast_prng_seed(&kernel_fast, fast_seed,
                                  sizeof(fast_seed)) == 0)
            fast_initialized = 1;
        memset(fast_seed, 0, sizeof(fast_seed));
    }
    return 0;
}

int random_ready(void) {
    return random_initialized;
}

uint32_t random_source_count(void) {
    uint32_t mask = random_sources;
    uint32_t bits = 0;
    for (uint32_t i = 0; i < 32U; ++i)
        bits += (mask >> i) & 1U;
    return bits;
}

int random_fill(void *buffer, uint64_t length) {
    uint64_t flags;
    int result;

    if (!random_initialized || !kernel_random.valid || !buffer)
        return -1;
    if (length == 0)
        return 0;
    flags = spin_lock_irqsave(&random_lock);
    result = zeroos_random_generate(&kernel_random, buffer, length);
    spin_unlock_irqrestore(&random_lock, flags);
    return result;
}

uint64_t random_u64(void) {
    uint64_t value = 0;
    if (random_fill(&value, sizeof(value)) != 0)
        return 0;
    return value;
}

int random_self_test(void) {
    uint8_t first[32], second[32], before[32], after[32];
    uint64_t sample;

    if (!random_initialized || !kernel_random.valid || random_source_count() < 2U)
        return -1;
    if (random_fill(first, sizeof(first)) != 0 ||
        random_fill(second, sizeof(second)) != 0)
        return -1;
    if (memcmp(first, second, sizeof(first)) == 0)
        return -1;
    for (uint32_t i = 0; i < sizeof(first); ++i) {
        if (first[i] || second[i])
            break;
        if (i == sizeof(first) - 1U)
            return -1;
    }
    /* A 64-bit draw from the same generator must also be non-zero (the
     * probability of a legitimate zero is 2^-64, i.e. a broken source). */
    sample = random_u64();
    if (sample == 0)
        return -1;
    /* Consecutive requests must be distinct full streams. */
    if (random_fill(before, sizeof(before)) != 0 ||
        random_fill(after, sizeof(after)) != 0)
        return -1;
    if (memcmp(before, after, sizeof(before)) == 0)
        return -1;
    return 0;
}

int fast_random_ready(void) {
    return fast_initialized;
}

uint64_t fast_random_u64(void) {
    uint64_t flags;
    uint64_t value;

    if (!fast_initialized)
        return 0;
    flags = spin_lock_irqsave(&fast_lock);
    value = zeroos_fast_prng_next(&kernel_fast);
    spin_unlock_irqrestore(&fast_lock, flags);
    return value;
}
