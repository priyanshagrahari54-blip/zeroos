#ifndef ZEROOS_ZRAMFS_CORE_H
#define ZEROOS_ZRAMFS_CORE_H

#include "types.h"

/*
 * Z-RamFS — Zero-HDD-Write Volatile Compressed Temp/Cache Store.
 *
 * Reuses kernel/zamf_lz4.h directly (zero duplicate compressor!) to hold
 * temporary logs, browser cache, and scratch files entirely in RAM so the
 * Lenovo G560's 5400-RPM HDD sees zero random temp writes.
 * Fixed caller-owned arena (zero heap, zero FP/SIMD).
 */

#define ZRAMFS_MAX_FILES 32U

struct zramfs_entry {
    uint64_t name_hash;
    uint32_t offset;
    uint32_t stored_len;
    uint32_t raw_len;
    uint8_t valid;
    uint8_t compressed;
    uint8_t reserved[2];
};

struct zramfs_store {
    uint8_t *arena;
    uint32_t arena_cap;
    uint32_t used_bytes;
    uint32_t file_count;
    uint32_t raw_bytes_total;
    uint32_t saved_bytes_total;
    struct zramfs_entry files[ZRAMFS_MAX_FILES];
};

int zramfs_init(struct zramfs_store *fs, uint8_t *arena, uint32_t arena_cap);
int zramfs_put(struct zramfs_store *fs, const char *name,
               const uint8_t *data, uint32_t raw_len);
int zramfs_get(const struct zramfs_store *fs, const char *name,
               uint8_t *out, uint32_t out_cap, uint32_t *raw_len_out);
int zramfs_remove(struct zramfs_store *fs, const char *name);

#endif
