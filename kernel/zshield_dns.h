#ifndef ZEROOS_ZSHIELD_DNS_H
#define ZEROOS_ZSHIELD_DNS_H

#include "types.h"

/*
 * Z-Shield — Zero-Alloc Compact DNS Ad/Tracker Sinkhole.
 *
 * Reuses zpulsenet_hash_name() (case-insensitive FNV-1a) from net_g560_core.h.
 * Fixed bounded tables (zero heap, zero FP/SIMD):
 *  - 128-slot blocklist (ad/tracker domains -> instant NXDOMAIN/0.0.0.0)
 *  - 32-slot allowlist (always overrides blocklist if user toggles site on)
 */

#define ZSHIELD_BLOCK_SLOTS 128U
#define ZSHIELD_ALLOW_SLOTS  32U

enum zshield_verdict {
    ZSHIELD_PASS = 0,
    ZSHIELD_BLOCK = 1,
    ZSHIELD_ALLOW = 2
};

struct zshield_dns_filter {
    uint64_t block_hashes[ZSHIELD_BLOCK_SLOTS];
    uint64_t allow_hashes[ZSHIELD_ALLOW_SLOTS];
    uint8_t enabled;
    uint8_t reserved[3];
    uint32_t block_count;
    uint32_t allow_count;
    uint64_t blocked_hits;
    uint64_t allowed_hits;
    uint64_t passed_hits;
};

void zshield_dns_init(struct zshield_dns_filter *f, int enabled);
int zshield_dns_add_block(struct zshield_dns_filter *f, const char *domain);
int zshield_dns_add_allow(struct zshield_dns_filter *f, const char *domain);
enum zshield_verdict zshield_dns_check(struct zshield_dns_filter *f,
                                       const char *domain);

#endif
