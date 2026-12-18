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

/* Record that source `bit` produced a non-zero sample. */
static void random_note_source(int *mask, uint32_t bit, uint64_t sample) {
    if (sample == 0)
        return;
    *mask |= (int)bit;
}

static int random_build_seed(uint8_t seed[ZEROOS_SHA256_LEN], uint32_t *sources) {
    static const uint8_t tag[] = "ZEROOS-BOOT-ENTROPY-v1\n";
    struct zeroos_sha256_ctx context;
    uint64_t tsc = cpu_read_tsc();
    uint64_t ticks = timer_ticks();
    uint64_t wall = timer_wallclock_unix_seconds();
    uint64_t stack = (uint64_t)(uintptr_t)&tsc;
    uint64_t rdrand_values[4];
    int draws = 0;
    int source_mask = 0;
    const struct cpu_info *info = cpu_info();
    uint64_t cpu_identity;

    for (uint32_t i = 0; i < 4U; ++i) {
        rdrand_values[i] = 0;
        if (rdrand64(&rdrand_values[i]) == 0)
            ++draws;
    }
    cpu_identity = ((uint64_t)info->family << 32) |
                   ((uint64_t)info->model << 16) |
                   (uint64_t)info->stepping;
    cpu_identity ^= info->features;

    random_note_source(&source_mask, 1U << 0, (uint64_t)draws);
    random_note_source(&source_mask, 1U << 1, tsc);
    random_note_source(&source_mask, 1U << 2, ticks);
    random_note_source(&source_mask, 1U << 3, wall);
    random_note_source(&source_mask, 1U << 4, stack);
    random_note_source(&source_mask, 1U << 5, cpu_identity);

    /* Distinct sources: count set bits. Fewer than two means the platform
     * gave us nothing worth calling entropy, so fail closed. */
    {
        int bits = 0;
        for (int i = 0; i < 6; ++i)
            bits += (source_mask >> i) & 1;
        if (bits < 2)
            return -1;
    }

    zeroos_sha256_init(&context);
    zeroos_sha256_update(&context, tag, sizeof(tag) - 1U);
    zeroos_sha256_update(&context, (const uint8_t *)&tsc, sizeof(tsc));
    zeroos_sha256_update(&context, (const uint8_t *)&ticks, sizeof(ticks));
    zeroos_sha256_update(&context, (const uint8_t *)&wall, sizeof(wall));
    zeroos_sha256_update(&context, (const uint8_t *)&stack, sizeof(stack));
    zeroos_sha256_update(&context, (const uint8_t *)&cpu_identity,
                         sizeof(cpu_identity));
    for (uint32_t i = 0; i < 4U; ++i)
        zeroos_sha256_update(&context, (const uint8_t *)&rdrand_values[i],
                             sizeof(rdrand_values[i]));
    zeroos_sha256_final(&context, seed);

    *sources = (uint32_t)source_mask;
    return 0;
}

int random_init(void) {
    uint8_t seed[ZEROOS_SHA256_LEN];
    uint32_t sources = 0;

    spinlock_init_rank(&random_lock,LOCK_RANK_RANDOM);
    memset(&kernel_random, 0, sizeof(kernel_random));
    random_initialized = 0;
    random_sources = 0;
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
