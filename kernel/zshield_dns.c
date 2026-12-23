#include "zshield_dns.h"
#include "net_g560_core.h"

void zshield_dns_init(struct zshield_dns_filter *f, int enabled) {
    if (!f)
        return;
    for (uint32_t i = 0U; i < ZSHIELD_BLOCK_SLOTS; ++i)
        f->block_hashes[i] = 0ULL;
    for (uint32_t i = 0U; i < ZSHIELD_ALLOW_SLOTS; ++i)
        f->allow_hashes[i] = 0ULL;
    f->enabled = enabled ? 1U : 0U;
    f->reserved[0] = f->reserved[1] = f->reserved[2] = 0U;
    f->block_count = 0U;
    f->allow_count = 0U;
    f->blocked_hits = 0ULL;
    f->allowed_hits = 0ULL;
    f->passed_hits = 0ULL;
}

static int hash_insert(uint64_t *table, uint32_t slots, uint64_t h,
                       uint32_t *count) {
    if (h == 0ULL)
        return -1;
    uint32_t start = (uint32_t)(h & (slots - 1U));
    for (uint32_t i = 0U; i < slots; ++i) {
        uint32_t idx = (start + i) & (slots - 1U);
        if (table[idx] == h)
            return 0; /* already present */
        if (table[idx] == 0ULL) {
            table[idx] = h;
            (*count)++;
            return 0;
        }
    }
    return -1; /* table full */
}

static int hash_contains(const uint64_t *table, uint32_t slots, uint64_t h) {
    if (h == 0ULL)
        return 0;
    uint32_t start = (uint32_t)(h & (slots - 1U));
    for (uint32_t i = 0U; i < slots; ++i) {
        uint32_t idx = (start + i) & (slots - 1U);
        if (table[idx] == h)
            return 1;
        if (table[idx] == 0ULL)
            return 0;
    }
    return 0;
}

int zshield_dns_add_block(struct zshield_dns_filter *f, const char *domain) {
    if (!f || !domain || domain[0] == '\0')
        return -1;
    return hash_insert(f->block_hashes, ZSHIELD_BLOCK_SLOTS,
                       zpulsenet_hash_name(domain), &f->block_count);
}

int zshield_dns_add_allow(struct zshield_dns_filter *f, const char *domain) {
    if (!f || !domain || domain[0] == '\0')
        return -1;
    return hash_insert(f->allow_hashes, ZSHIELD_ALLOW_SLOTS,
                       zpulsenet_hash_name(domain), &f->allow_count);
}

enum zshield_verdict zshield_dns_check(struct zshield_dns_filter *f,
                                       const char *domain) {
    if (!f || !domain || domain[0] == '\0')
        return ZSHIELD_PASS;
    if (!f->enabled) {
        f->passed_hits++;
        return ZSHIELD_PASS;
    }
    uint64_t h = zpulsenet_hash_name(domain);
    if (hash_contains(f->allow_hashes, ZSHIELD_ALLOW_SLOTS, h)) {
        f->allowed_hits++;
        return ZSHIELD_ALLOW;
    }
    if (hash_contains(f->block_hashes, ZSHIELD_BLOCK_SLOTS, h)) {
        f->blocked_hits++;
        return ZSHIELD_BLOCK;
    }
    f->passed_hits++;
    return ZSHIELD_PASS;
}
