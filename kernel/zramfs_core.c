#include "zramfs_core.h"
#include "net_g560_core.h"
#include "zamf_lz4.h"

int zramfs_init(struct zramfs_store *fs, uint8_t *arena, uint32_t arena_cap) {
    if (!fs || !arena || arena_cap == 0U)
        return -1;
    fs->arena = arena;
    fs->arena_cap = arena_cap;
    fs->used_bytes = 0U;
    fs->file_count = 0U;
    fs->raw_bytes_total = 0U;
    fs->saved_bytes_total = 0U;
    for (uint32_t i = 0U; i < ZRAMFS_MAX_FILES; ++i) {
        fs->files[i].name_hash = 0ULL;
        fs->files[i].offset = 0U;
        fs->files[i].stored_len = 0U;
        fs->files[i].raw_len = 0U;
        fs->files[i].valid = 0U;
        fs->files[i].compressed = 0U;
        fs->files[i].reserved[0] = fs->files[i].reserved[1] = 0U;
    }
    return 0;
}

static int find_slot(const struct zramfs_store *fs, uint64_t hash) {
    for (uint32_t i = 0U; i < ZRAMFS_MAX_FILES; ++i) {
        if (fs->files[i].valid && fs->files[i].name_hash == hash)
            return (int)i;
    }
    return -1;
}

int zramfs_put(struct zramfs_store *fs, const char *name,
               const uint8_t *data, uint32_t raw_len) {
    if (!fs || !fs->arena || !name || name[0] == '\0' || (!data && raw_len > 0U))
        return -1;
    if (raw_len > ZAMF_PAGE_SIZE)
        return -1; /* bounded per-entry temp/cache object */

    uint64_t hash = zpulsenet_hash_name(name);
    int existing = find_slot(fs, hash);
    if (existing >= 0)
        (void)zramfs_remove(fs, name);

    int slot = -1;
    for (uint32_t i = 0U; i < ZRAMFS_MAX_FILES; ++i) {
        if (!fs->files[i].valid) {
            slot = (int)i;
            break;
        }
    }
    if (slot < 0)
        return -1;

    uint32_t avail = fs->arena_cap - fs->used_bytes;
    uint32_t offset = fs->used_bytes;
    uint32_t stored = raw_len;
    uint8_t compressed = 0U;

    if (raw_len > 0U && zamf_is_zero_page(data, raw_len)) {
        stored = 0U;
        compressed = 1U;
    } else if (raw_len >= 16U) {
        uint16_t hash_tbl[ZAMF_HASH_SIZE];
        int clen = zamf_compress_block(data, raw_len, fs->arena + offset,
                                       avail, hash_tbl);
        if (clen > 0 && (uint32_t)clen < raw_len) {
            stored = (uint32_t)clen;
            compressed = 1U;
        }
    }

    if (!compressed) {
        if (raw_len > avail)
            return -1;
        for (uint32_t i = 0U; i < raw_len; ++i)
            fs->arena[offset + i] = data[i];
        stored = raw_len;
    }

    fs->files[slot].name_hash = hash;
    fs->files[slot].offset = offset;
    fs->files[slot].stored_len = stored;
    fs->files[slot].raw_len = raw_len;
    fs->files[slot].valid = 1U;
    fs->files[slot].compressed = compressed;
    fs->used_bytes += stored;
    fs->file_count++;
    fs->raw_bytes_total += raw_len;
    if (raw_len > stored)
        fs->saved_bytes_total += (raw_len - stored);
    return 0;
}

int zramfs_get(const struct zramfs_store *fs, const char *name,
               uint8_t *out, uint32_t out_cap, uint32_t *raw_len_out) {
    if (!fs || !fs->arena || !name || name[0] == '\0' || !out)
        return -1;
    int slot = find_slot(fs, zpulsenet_hash_name(name));
    if (slot < 0)
        return -1;
    const struct zramfs_entry *e = &fs->files[slot];
    if (e->raw_len > out_cap)
        return -1;
    if (e->compressed && e->stored_len == 0U) {
        for (uint32_t i = 0U; i < e->raw_len; ++i)
            out[i] = 0U;
    } else if (e->compressed) {
        int dlen = zamf_decompress_block(fs->arena + e->offset, e->stored_len,
                                         out, out_cap);
        if (dlen < 0 || (uint32_t)dlen != e->raw_len)
            return -1;
    } else {
        for (uint32_t i = 0U; i < e->raw_len; ++i)
            out[i] = fs->arena[e->offset + i];
    }
    if (raw_len_out)
        *raw_len_out = e->raw_len;
    return 0;
}

int zramfs_remove(struct zramfs_store *fs, const char *name) {
    if (!fs || !name || name[0] == '\0')
        return -1;
    int slot = find_slot(fs, zpulsenet_hash_name(name));
    if (slot < 0)
        return -1;
    struct zramfs_entry rem = fs->files[slot];
    fs->files[slot].valid = 0U;
    fs->file_count--;
    if (fs->raw_bytes_total >= rem.raw_len)
        fs->raw_bytes_total -= rem.raw_len;
    if (rem.raw_len > rem.stored_len &&
        fs->saved_bytes_total >= (rem.raw_len - rem.stored_len))
        fs->saved_bytes_total -= (rem.raw_len - rem.stored_len);

    /* Compact arena tail down cleanly so removed space is immediately reusable. */
    if (rem.stored_len > 0U) {
        uint32_t tail_start = rem.offset + rem.stored_len;
        uint32_t tail_len = fs->used_bytes - tail_start;
        for (uint32_t i = 0U; i < tail_len; ++i)
            fs->arena[rem.offset + i] = fs->arena[tail_start + i];
        for (uint32_t i = 0U; i < ZRAMFS_MAX_FILES; ++i) {
            if (fs->files[i].valid && fs->files[i].offset >= tail_start)
                fs->files[i].offset -= rem.stored_len;
        }
        fs->used_bytes -= rem.stored_len;
    }
    return 0;
}
