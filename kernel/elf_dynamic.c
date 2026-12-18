#include "elf_dynamic.h"

/*
 * ZEROOS dynamic-linking core. See elf_dynamic.h for the contract.
 *
 * All reads go through the bounds-checked little-endian helpers below, so a
 * truncated or forged image cannot make the parser read past its buffer.
 */

#define EHDR_SIZE 64U
#define PHDR_SIZE 56U
#define SHDR_SIZE 64U
#define DYN_SIZE 16U
#define SYM_SIZE 24U
#define RELA_SIZE 24U

static uint16_t ed_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t ed_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t ed_le64(const uint8_t *p) {
    return (uint64_t)ed_le32(p) | ((uint64_t)ed_le32(p + 4) << 32);
}

static int ed_range(uint64_t offset, uint64_t length, uint64_t limit) {
    return offset <= limit && length <= limit - offset;
}

static int ed_add(uint64_t a, uint64_t b, uint64_t *out) {
    if (a > ~0ULL - b)
        return -1;
    *out = a + b;
    return 0;
}

static uint64_t ed_align_down(uint64_t value, uint64_t alignment) {
    return value & ~(alignment - 1ULL);
}

static uint64_t ed_align_up(uint64_t value, uint64_t alignment) {
    if (value > ~0ULL - (alignment - 1ULL))
        return 0;
    return (value + alignment - 1ULL) & ~(alignment - 1ULL);
}

static int ed_streq_n(const char *a, const char *b, uint64_t n) {
    for (uint64_t i = 0; i < n; ++i)
        if (a[i] != b[i])
            return 0;
    return 1;
}

/* ---- ELF header / program header access ------------------------------- */

struct ed_ehdr {
    uint16_t type;
    uint16_t machine;
    uint32_t version;
    uint64_t entry;
    uint64_t phoff;
    uint32_t ehsize;
    uint16_t phentsize;
    uint16_t phnum;
};

struct ed_phdr {
    uint32_t type;
    uint32_t flags;
    uint64_t offset;
    uint64_t vaddr;
    uint64_t filesz;
    uint64_t memsz;
    uint64_t align;
};

static int ed_parse_ehdr(const uint8_t *image, uint64_t size,
                         struct ed_ehdr *out) {
    if (size < EHDR_SIZE)
        return -ZEROOS_DYN_EBADELF;
    if (image[0] != 0x7f || image[1] != 'E' || image[2] != 'L' ||
        image[3] != 'F')
        return -ZEROOS_DYN_EBADELF;
    if (image[4] != 2 || image[5] != 1 || image[6] != 1)
        return -ZEROOS_DYN_EBADELF; /* ELF64, little-endian, version 1 */
    out->type = ed_le16(image + 16);
    out->machine = ed_le16(image + 18);
    out->version = ed_le32(image + 20);
    out->entry = ed_le64(image + 24);
    out->phoff = ed_le64(image + 32);
    out->ehsize = ed_le16(image + 52);
    out->phentsize = ed_le16(image + 54);
    out->phnum = ed_le16(image + 56);
    if (out->machine != 62U || out->version != 1U)
        return -ZEROOS_DYN_EBADELF;
    if (out->type != ZEROOS_ELF_ET_DYN && out->type != ZEROOS_ELF_ET_EXEC)
        return -ZEROOS_DYN_EBADELF;
    if (out->ehsize != EHDR_SIZE || out->phentsize != PHDR_SIZE ||
        out->phnum == 0 || out->phnum > ZEROOS_DYN_MAX_PHDR)
        return -ZEROOS_DYN_EBADELF;
    if (!ed_range(out->phoff, (uint64_t)out->phnum * PHDR_SIZE, size))
        return -ZEROOS_DYN_EBADELF;
    return 0;
}

static void ed_parse_phdr(const uint8_t *p, struct ed_phdr *out) {
    out->type = ed_le32(p);
    out->flags = ed_le32(p + 4);
    out->offset = ed_le64(p + 8);
    out->vaddr = ed_le64(p + 16);
    out->filesz = ed_le64(p + 32);
    out->memsz = ed_le64(p + 40);
    out->align = ed_le64(p + 48);
}

/*
 * Translate a link-time virtual address into a file offset using the
 * PT_LOAD segments. Returns 0 and stores the offset, or -1 when the address
 * is not covered by a segment's file-backed range.
 */
static int ed_vaddr_to_offset(const struct zeroos_dyn_segment *segments,
                              uint32_t segment_count, uint64_t vaddr,
                              uint64_t *offset_out) {
    for (uint32_t i = 0; i < segment_count; ++i) {
        uint64_t begin = segments[i].virtual_address;
        uint64_t end = begin + segments[i].file_size;
        if (end < begin)
            continue;
        if (vaddr >= begin && vaddr < end) {
            uint64_t delta = vaddr - begin;
            if (ed_add(segments[i].offset, delta, offset_out) != 0)
                return -1;
            return 0;
        }
    }
    return -1;
}

/* Read a NUL-terminated string from the strtab at `offset`, bounded by
 * `strsz` and `image_size`. Stores the length (excluding NUL) on success. */
static int ed_read_string(const uint8_t *image, uint64_t image_size,
                          uint64_t strtab, uint64_t strsz, uint64_t offset,
                          char *out, uint32_t capacity, uint32_t *length_out) {
    if (offset >= strsz || offset >= image_size)
        return -ZEROOS_DYN_EBADELF;
    uint64_t limit = strsz;
    if (limit > image_size - strtab)
        limit = image_size - strtab;
    if (offset >= limit)
        return -ZEROOS_DYN_EBADELF;
    uint64_t available = limit - offset;
    uint32_t i = 0;
    for (; i + 1U < capacity; ++i) {
        if (i >= available)
            return -ZEROOS_DYN_EBADELF; /* unterminated within bounds */
        char c = (char)image[strtab + offset + i];
        out[i] = c;
        if (c == '\0') {
            if (length_out)
                *length_out = i;
            return 0;
        }
    }
    return -ZEROOS_DYN_EBADELF; /* name too long for the fixed buffer */
}

/* ---- Parse ------------------------------------------------------------ */

struct ed_ctx {
    const uint8_t *image;
    uint64_t size;
    struct ed_phdr phdrs[ZEROOS_DYN_MAX_PHDR];
    struct zeroos_dyn_segment segments[ZEROOS_DYN_MAX_OBJECTS];
    uint32_t segment_count;
};

/* Iterate the PT_LOAD segments only once the phdrs are decoded. */
static int ed_load_ctx(struct ed_ctx *ctx, struct zeroos_dyn_info *info) {
    uint64_t load_min = ~0ULL;
    uint64_t load_max = 0;
    uint8_t executable = 0;

    for (uint16_t i = 0; i < info->phnum; ++i) {
        const struct ed_phdr *ph = &ctx->phdrs[i];
        if (ph->type != ZEROOS_PT_LOAD)
            continue;
        if (ph->filesz > ph->memsz)
            return -ZEROOS_DYN_EBADELF;
        if (!ed_range(ph->offset, ph->filesz, ctx->size))
            return -ZEROOS_DYN_EBADELF;
        if (ph->memsz == 0)
            continue;
        if (ph->align > 1U &&
            ((ph->align & (ph->align - 1U)) != 0 ||
             ((ph->vaddr - ph->offset) & (ph->align - 1U)) != 0))
            return -ZEROOS_DYN_EBADELF;
        if ((ph->flags & ZEROOS_PF_W) && (ph->flags & ZEROOS_PF_X))
            return -ZEROOS_DYN_EBADELF; /* W^X */
        uint64_t memory_end = 0;
        if (ed_add(ph->vaddr, ph->memsz, &memory_end) != 0)
            return -ZEROOS_DYN_EBADELF;
        uint64_t page_start = ed_align_down(ph->vaddr, ZEROOS_DYN_PAGE_SIZE);
        uint64_t page_end = ed_align_up(memory_end, ZEROOS_DYN_PAGE_SIZE);
        if (page_end == 0 || page_end <= page_start)
            return -ZEROOS_DYN_EBADELF;
        if (ctx->segment_count >= ZEROOS_DYN_MAX_OBJECTS)
            return -ZEROOS_DYN_EBADELF;
        ctx->segments[ctx->segment_count].flags = ph->flags;
        ctx->segments[ctx->segment_count].reserved = 0;
        ctx->segments[ctx->segment_count].offset = ph->offset;
        ctx->segments[ctx->segment_count].virtual_address = ph->vaddr;
        ctx->segments[ctx->segment_count].file_size = ph->filesz;
        ctx->segments[ctx->segment_count].memory_size = ph->memsz;
        ++ctx->segment_count;
        if (page_start < load_min)
            load_min = page_start;
        if (page_end > load_max)
            load_max = page_end;
        if (ph->flags & ZEROOS_PF_X)
            executable = 1;
    }
    if (ctx->segment_count == 0 || !executable || load_min == ~0ULL ||
        load_max <= load_min)
        return -ZEROOS_DYN_EBADELF;
    if (load_max - load_min > (uint64_t)ZEROOS_DYN_MAX_OBJECTS *
                                  ZEROOS_DYN_PAGE_SIZE * 64ULL)
        return -ZEROOS_DYN_EBADELF; /* runaway layout */
    info->load_min = load_min;
    info->load_max = load_max;
    info->segment_count = ctx->segment_count;
    return 0;
}

int zeroos_dyn_parse(const void *image, uint64_t image_size,
                     struct zeroos_dyn_info *info,
                     struct zeroos_dyn_segment *segments,
                     uint32_t segment_capacity,
                     uint32_t *segment_count_out) {
    struct ed_ehdr ehdr;
    struct ed_ctx ctx;
    uint8_t *out_bytes = (uint8_t *)info;
    int rc;

    if (segment_count_out)
        *segment_count_out = 0;
    if (!image || !info)
        return -ZEROOS_DYN_EINVAL;
    for (uint32_t i = 0; i < sizeof(*info); ++i)
        out_bytes[i] = 0;

    rc = ed_parse_ehdr((const uint8_t *)image, image_size, &ehdr);
    if (rc != 0)
        return rc;
    info->is_dyn = ehdr.type == ZEROOS_ELF_ET_DYN ? 1U : 0U;
    info->entry = ehdr.entry;
    info->phoff = ehdr.phoff;
    info->phnum = ehdr.phnum;
    info->phentsize = ehdr.phentsize;

    ctx.image = (const uint8_t *)image;
    ctx.size = image_size;
    ctx.segment_count = 0;
    for (uint16_t i = 0; i < ehdr.phnum; ++i) {
        ed_parse_phdr((const uint8_t *)image + ehdr.phoff +
                          (uint64_t)i * ehdr.phentsize,
                      &ctx.phdrs[i]);
    }
    rc = ed_load_ctx(&ctx, info);
    if (rc != 0)
        return rc;

    /* Locate PT_INTERP / PT_DYNAMIC / PT_GNU_RELRO. */
    int dynamic_seen = 0;
    for (uint16_t i = 0; i < ehdr.phnum; ++i) {
        const struct ed_phdr *ph = &ctx.phdrs[i];
        if (ph->type == ZEROOS_PT_INTERP) {
            if (info->has_interp)
                return -ZEROOS_DYN_EBADELF; /* two interpreters */
            if (ph->filesz == 0 || ph->filesz > ZEROOS_DYN_INTERP_MAX ||
                !ed_range(ph->offset, ph->filesz, image_size))
                return -ZEROOS_DYN_EBADELF;
            info->has_interp = 1;
            info->interp_length = (uint32_t)ph->filesz;
            const uint8_t *src = (const uint8_t *)image + ph->offset;
            uint8_t terminated = 0;
            for (uint32_t j = 0; j < (uint32_t)ph->filesz; ++j) {
                if (j + 1U >= ZEROOS_DYN_INTERP_MAX)
                    break;
                info->interp[j] = (char)src[j];
                if (src[j] == 0) {
                    terminated = 1;
                    break;
                }
            }
            if (!terminated)
                return -ZEROOS_DYN_EBADELF;
            uint64_t want = 0;
            while (ZEROOS_DYN_INTERP_PATH[want])
                ++want;
            info->interp_ok =
                (uint64_t)info->interp_length == want + 1U &&
                ed_streq_n(info->interp, ZEROOS_DYN_INTERP_PATH, want) &&
                info->interp[want] == '\0';
        } else if (ph->type == ZEROOS_PT_DYNAMIC) {
            if (dynamic_seen)
                return -ZEROOS_DYN_EBADELF;
            if (ph->filesz == 0 || (ph->filesz % DYN_SIZE) != 0 ||
                !ed_range(ph->offset, ph->filesz, image_size))
                return -ZEROOS_DYN_EBADELF;
            uint64_t offset = 0;
            if (ed_vaddr_to_offset(ctx.segments, ctx.segment_count,
                                   ph->vaddr, &offset) != 0)
                return -ZEROOS_DYN_EBADELF;
            if (!ed_range(offset, ph->filesz, image_size))
                return -ZEROOS_DYN_EBADELF;
            info->dynamic_offset = offset;
            info->dynamic_size = ph->filesz;
            dynamic_seen = 1;
        } else if (ph->type == ZEROOS_PT_GNU_RELRO) {
            if (ph->filesz != 0 || ph->memsz == 0 ||
                !ed_range(ph->vaddr, ph->memsz, ~0ULL))
                continue;
            uint64_t offset = 0;
            if (ed_vaddr_to_offset(ctx.segments, ctx.segment_count,
                                   ph->vaddr, &offset) != 0)
                continue;
            info->has_relro = 1;
            info->relro_offset = offset;
            info->relro_size = ph->memsz;
        }
    }

    if (dynamic_seen) {
        const uint8_t *dyn = (const uint8_t *)image + info->dynamic_offset;
        uint32_t entries = (uint32_t)(info->dynamic_size / DYN_SIZE);
        uint64_t needed_offsets[ZEROOS_DYN_MAX_NEEDED];
        uint32_t needed_count = 0;
        uint8_t saw_null = 0;
        uint64_t raw_strtab = ~0ULL, raw_symtab = ~0ULL;
        uint64_t raw_hash = ~0ULL, raw_gnu_hash = ~0ULL;
        uint64_t raw_rela = ~0ULL, raw_jmprel = ~0ULL, raw_pltgot = ~0ULL;
        for (uint32_t i = 0; i < entries; ++i) {
            int64_t tag = (int64_t)ed_le64(dyn + (uint64_t)i * DYN_SIZE);
            uint64_t value = ed_le64(dyn + (uint64_t)i * DYN_SIZE + 8);
            if (tag == ZEROOS_DT_NULL) {
                saw_null = 1;
                break;
            }
            switch (tag) {
            case ZEROOS_DT_NEEDED:
                if (needed_count < ZEROOS_DYN_MAX_NEEDED)
                    needed_offsets[needed_count++] = value;
                break;
            case ZEROOS_DT_STRTAB: raw_strtab = value; break;
            case ZEROOS_DT_STRSZ: info->strsz = value; break;
            case ZEROOS_DT_SYMTAB: raw_symtab = value; break;
            case ZEROOS_DT_SYMENT: info->syment = value; break;
            case ZEROOS_DT_HASH: raw_hash = value; info->has_sysv_hash = 1; break;
            case ZEROOS_DT_GNU_HASH: raw_gnu_hash = value; info->has_gnu_hash = 1; break;
            case ZEROOS_DT_RELA: raw_rela = value; info->has_rela = 1; break;
            case ZEROOS_DT_RELASZ: info->relasz = value; break;
            case ZEROOS_DT_RELAENT: info->relaent = value; break;
            case ZEROOS_DT_JMPREL: raw_jmprel = value; info->has_jmprel = 1; break;
            case ZEROOS_DT_PLTRELSZ: info->pltrelsz = value; break;
            case ZEROOS_DT_PLTREL: info->pltrel = value; break;
            case ZEROOS_DT_PLTGOT: raw_pltgot = value; break;
            case ZEROOS_DT_SONAME: info->soname_offset = (uint32_t)value; break;
            default:
                break;
            }
        }
        if (!saw_null)
            return -ZEROOS_DYN_EBADELF;
        info->needed_count = needed_count;
        info->valid = 1;

        /* strtab must be mapped before any string is read. */
        if (info->strsz != 0) {
            uint64_t offset = 0;
            if (raw_strtab != ~0ULL) {
                if (ed_vaddr_to_offset(ctx.segments, ctx.segment_count,
                                       raw_strtab, &offset) != 0 ||
                    !ed_range(offset, info->strsz, image_size))
                    return -ZEROOS_DYN_EBADELF;
                info->strtab_offset = offset;
            }
        }
        if (raw_symtab != ~0ULL) {
            uint64_t offset = 0;
            if (ed_vaddr_to_offset(ctx.segments, ctx.segment_count,
                                   raw_symtab, &offset) != 0 ||
                !ed_range(offset, SYM_SIZE, image_size))
                return -ZEROOS_DYN_EBADELF;
            info->symtab_offset = offset;
        }
        if (info->syment != 0 && info->syment != SYM_SIZE)
            return -ZEROOS_DYN_EBADELF;
        if (info->syment == 0)
            info->syment = SYM_SIZE;
        if (raw_hash != ~0ULL) {
            uint64_t offset = 0;
            if (ed_vaddr_to_offset(ctx.segments, ctx.segment_count,
                                   raw_hash, &offset) != 0 ||
                !ed_range(offset, 8, image_size))
                return -ZEROOS_DYN_EBADELF;
            info->hash_offset = offset;
        }
        if (raw_gnu_hash != ~0ULL) {
            uint64_t offset = 0;
            if (ed_vaddr_to_offset(ctx.segments, ctx.segment_count,
                                   raw_gnu_hash, &offset) != 0 ||
                !ed_range(offset, 16, image_size))
                return -ZEROOS_DYN_EBADELF;
            info->gnu_hash_offset = offset;
        }
        if (raw_rela != ~0ULL) {
            uint64_t offset = 0;
            if (ed_vaddr_to_offset(ctx.segments, ctx.segment_count,
                                   raw_rela, &offset) != 0 ||
                !ed_range(offset, info->relasz, image_size))
                return -ZEROOS_DYN_EBADELF;
            info->rela_offset = offset;
        }
        if (info->relaent != 0 && info->relaent != RELA_SIZE)
            return -ZEROOS_DYN_EBADELF;
        if (info->relaent == 0)
            info->relaent = RELA_SIZE;
        if (raw_jmprel != ~0ULL) {
            uint64_t offset = 0;
            if (ed_vaddr_to_offset(ctx.segments, ctx.segment_count,
                                   raw_jmprel, &offset) != 0 ||
                !ed_range(offset, info->pltrelsz, image_size))
                return -ZEROOS_DYN_EBADELF;
            info->jmprel_offset = offset;
        }
        if (info->has_jmprel && info->pltrel != 0 &&
            info->pltrel != (uint64_t)ZEROOS_DT_RELA)
            return -ZEROOS_DYN_EUNSUP; /* REL (not RELA) PLT is not supported */
        if (raw_pltgot != ~0ULL) {
            uint64_t offset = 0;
            if (ed_vaddr_to_offset(ctx.segments, ctx.segment_count,
                                   raw_pltgot, &offset) == 0)
                info->pltgot_offset = offset;
        }

        /* Decode DT_NEEDED names now that strtab is known. */
        if (needed_count > 0) {
            if (info->strtab_offset == 0 || info->strsz == 0)
                return -ZEROOS_DYN_EBADELF;
            for (uint32_t i = 0; i < needed_count; ++i) {
                struct zeroos_dyn_needed *entry = &info->needed[i];
                entry->strtab_offset = (uint32_t)needed_offsets[i];
                entry->length = 0;
                for (uint32_t j = 0; j < ZEROOS_DYN_MAX_NAME; ++j)
                    entry->name[j] = 0;
                rc = ed_read_string((const uint8_t *)image, image_size,
                                    info->strtab_offset, info->strsz,
                                    needed_offsets[i], entry->name,
                                    ZEROOS_DYN_MAX_NAME, &entry->length);
                if (rc != 0)
                    return rc;
                if (entry->length == 0)
                    return -ZEROOS_DYN_EBADELF;
            }
        }
    }

    if (segment_count_out) {
        if (segments && segment_capacity < ctx.segment_count)
            return -ZEROOS_DYN_EBADELF; /* caller must size the array */
        if (segments) {
            for (uint32_t i = 0; i < ctx.segment_count; ++i)
                segments[i] = ctx.segments[i];
        }
        *segment_count_out = ctx.segment_count;
    } else if (segments && segment_capacity < ctx.segment_count) {
        return -ZEROOS_DYN_EBADELF;
    } else if (segments) {
        for (uint32_t i = 0; i < ctx.segment_count; ++i)
            segments[i] = ctx.segments[i];
    }
    return 0;
}

/* ---- Symbol table / hash tables --------------------------------------- */

static void ed_symbol_fields(const uint8_t *image,
                             const struct zeroos_dyn_info *info,
                             uint32_t index, uint64_t *value_out,
                             uint8_t *bind_out, uint8_t *type_out,
                             uint8_t *defined_out, uint32_t *name_off_out) {
    const uint8_t *sym = image + info->symtab_offset +
                         (uint64_t)index * info->syment;
    uint32_t name = ed_le32(sym);
    uint8_t st_info = sym[4];
    uint16_t shndx = ed_le16(sym + 6);
    uint64_t value = ed_le64(sym + 8);
    if (value_out)
        *value_out = value;
    if (bind_out)
        *bind_out = (uint8_t)(st_info >> 4);
    if (type_out)
        *type_out = (uint8_t)(st_info & 0xfU);
    if (defined_out)
        *defined_out = shndx != ZEROOS_SHN_UNDEF ? 1U : 0U;
    if (name_off_out)
        *name_off_out = name;
}

int zeroos_dyn_symbol(const void *image, const struct zeroos_dyn_info *info,
                      uint32_t index, uint64_t *value_out,
                      uint8_t *bind_out, uint8_t *defined_out,
                      const char **name_out) {
    if (!image || !info || !info->symtab_offset || info->strtab_offset == 0)
        return -ZEROOS_DYN_EINVAL;
    uint64_t at = 0;
    if (ed_add(info->symtab_offset, (uint64_t)index * info->syment, &at) != 0 ||
        !ed_range(at, SYM_SIZE, ~0ULL))
        return -ZEROOS_DYN_EBADELF;
    uint64_t value = 0;
    uint8_t bind = 0, type = 0, defined = 0;
    uint32_t name = 0;
    ed_symbol_fields((const uint8_t *)image, info, index, &value, &bind, &type,
                     &defined, &name);
    if (value_out)
        *value_out = value;
    if (bind_out)
        *bind_out = bind;
    if (defined_out)
        *defined_out = defined;
    if (name_out)
        *name_out = (name < info->strsz) ?
                    (const char *)((const uint8_t *)image +
                                   info->strtab_offset + name) : 0;
    return 0;
}

static int ed_symbol_matches(const uint8_t *image,
                             const struct zeroos_dyn_info *info,
                             uint32_t index, const char *name) {
    if (index == 0)
        return 0;
    uint64_t value = 0;
    uint8_t bind = 0, type = 0, defined = 0;
    uint32_t name_off = 0;
    ed_symbol_fields(image, info, index, &value, &bind, &type, &defined,
                     &name_off);
    (void)type;
    if (!defined)
        return 0;
    if (bind != ZEROOS_STB_GLOBAL && bind != ZEROOS_STB_WEAK)
        return 0;
    if (name_off >= info->strsz)
        return 0;
    const char *symbol_name = (const char *)image + info->strtab_offset +
                              name_off;
    uint64_t available = info->strsz - name_off;
    uint64_t length = 0;
    while (length < available && symbol_name[length])
        ++length;
    if (length >= available)
        return 0; /* unterminated */
    uint64_t want = 0;
    while (name[want])
        ++want;
    return length == want && ed_streq_n(symbol_name, name, want);
}

/* Number of dynamic symbols: from DT_HASH (nchain) when present, otherwise
 * derived from the GNU hash buckets/chains layout. Returns 0 when unknown. */
static uint32_t ed_symbol_count(const uint8_t *image,
                                const struct zeroos_dyn_info *info) {
    if (info->has_sysv_hash && info->hash_offset != 0) {
        if (!ed_range(info->hash_offset, 8, ~0ULL))
            return 0;
        return ed_le32(image + info->hash_offset + 4);
    }
    if (info->has_gnu_hash && info->gnu_hash_offset != 0) {
        uint64_t at = info->gnu_hash_offset;
        if (!ed_range(at, 16, ~0ULL))
            return 0;
        uint32_t nbuckets = ed_le32(image + at);
        uint32_t symoffset = ed_le32(image + at + 4);
        uint32_t bloom_size = ed_le32(image + at + 8);
        uint64_t bloom_bytes = (uint64_t)bloom_size * 8ULL;
        uint64_t buckets_at = at + 16ULL + bloom_bytes;
        uint64_t chains_at = buckets_at + (uint64_t)nbuckets * 4ULL;
        if (nbuckets == 0 || bloom_size == 0)
            return symoffset;
        if (chains_at < buckets_at)
            return 0;
        uint32_t max_index = 0;
        int any = 0;
        for (uint32_t b = 0; b < nbuckets; ++b) {
            uint64_t bucket_at = buckets_at + (uint64_t)b * 4ULL;
            if (!ed_range(bucket_at, 4, ~0ULL))
                return 0;
            uint32_t index = ed_le32(image + bucket_at);
            if (index < symoffset)
                continue;
            for (uint32_t guard = 0; guard < 65536U; ++guard) {
                uint64_t chain_at = chains_at +
                                    (uint64_t)(index - symoffset) * 4ULL;
                if (!ed_range(chain_at, 4, ~0ULL))
                    return 0;
                uint32_t chain = ed_le32(image + chain_at);
                if (!any || index > max_index) {
                    any = 1;
                    max_index = index;
                }
                if (chain & 1U)
                    break;
                ++index;
            }
        }
        return any ? max_index + 1U : symoffset;
    }
    return 0;
}

static uint32_t ed_gnu_hash(const char *name) {
    uint32_t h = 5381U;
    for (const unsigned char *p = (const unsigned char *)name; *p; ++p)
        h = h * 33U + *p;
    return h;
}

static uint32_t ed_sysv_hash(const char *name) {
    uint32_t h = 0;
    for (const unsigned char *p = (const unsigned char *)name; *p; ++p) {
        h = (h << 4) + *p;
        uint32_t g = h & 0xf0000000U;
        if (g)
            h ^= g >> 24;
        h &= ~g;
    }
    return h;
}

int zeroos_dyn_lookup_symbol(const void *image,
                             const struct zeroos_dyn_info *info,
                             const char *name, uint64_t *value_out) {
    if (!image || !info || !name || !info->valid)
        return -ZEROOS_DYN_EINVAL;
    if (info->symtab_offset == 0 || info->strtab_offset == 0 ||
        info->strsz == 0)
        return -ZEROOS_DYN_ENOSYM;
    const uint8_t *bytes = (const uint8_t *)image;
    uint32_t symbol_count = ed_symbol_count(bytes, info);

    if (info->has_sysv_hash && info->hash_offset != 0) {
        uint32_t nbucket = ed_le32(bytes + info->hash_offset);
        uint32_t nchain = ed_le32(bytes + info->hash_offset + 4);
        if (nbucket == 0 || nchain == 0 ||
            !ed_range(info->hash_offset, 8 + (uint64_t)nbucket * 4ULL +
                                             (uint64_t)nchain * 4ULL, ~0ULL))
            return -ZEROOS_DYN_EBADELF;
        uint64_t buckets_at = info->hash_offset + 8ULL;
        uint64_t chains_at = buckets_at + (uint64_t)nbucket * 4ULL;
        uint32_t hash = ed_sysv_hash(name);
        uint32_t index = ed_le32(bytes + buckets_at +
                                 (uint64_t)(hash % nbucket) * 4ULL);
        for (uint32_t guard = 0; guard < nchain && index != 0 &&
                                 index < nchain; ++guard) {
            if (index >= symbol_count)
                return -ZEROOS_DYN_EBADELF;
            if (ed_symbol_matches(bytes, info, index, name)) {
                uint64_t value = 0;
                ed_symbol_fields(bytes, info, index, &value, 0, 0, 0, 0);
                if (value_out)
                    *value_out = value;
                return 0;
            }
            index = ed_le32(bytes + chains_at + (uint64_t)index * 4ULL);
        }
        if (symbol_count == 0)
            return -ZEROOS_DYN_EBADELF;
        return -ZEROOS_DYN_ENOSYM;
    }

    if (info->has_gnu_hash && info->gnu_hash_offset != 0) {
        uint64_t at = info->gnu_hash_offset;
        if (!ed_range(at, 16, ~0ULL))
            return -ZEROOS_DYN_EBADELF;
        uint32_t nbuckets = ed_le32(bytes + at);
        uint32_t symoffset = ed_le32(bytes + at + 4);
        uint32_t bloom_size = ed_le32(bytes + at + 8);
        uint32_t bloom_shift = ed_le32(bytes + at + 12);
        uint64_t bloom_bytes = (uint64_t)bloom_size * 8ULL;
        uint64_t bloom_at = at + 16ULL;
        uint64_t buckets_at = bloom_at + bloom_bytes;
        uint64_t chains_at = buckets_at + (uint64_t)nbuckets * 4ULL;
        if (nbuckets == 0 || bloom_size == 0 ||
            !ed_range(bloom_at, bloom_bytes + (uint64_t)nbuckets * 4ULL, ~0ULL))
            return -ZEROOS_DYN_EBADELF;
        uint32_t hash = ed_gnu_hash(name);
        uint64_t word = ed_le64(bytes + bloom_at +
                                (uint64_t)((hash / 64U) % bloom_size) * 8ULL);
        uint64_t mask = (1ULL << (hash % 64U)) |
                        (1ULL << ((hash >> bloom_shift) % 64U));
        if ((word & mask) != mask)
            return -ZEROOS_DYN_ENOSYM;
        uint32_t index = ed_le32(bytes + buckets_at +
                                 (uint64_t)(hash % nbuckets) * 4ULL);
        if (index < symoffset)
            return -ZEROOS_DYN_ENOSYM;
        for (uint32_t guard = 0; guard < 65536U; ++guard) {
            uint64_t chain_at = chains_at +
                                (uint64_t)(index - symoffset) * 4ULL;
            if (!ed_range(chain_at, 4, ~0ULL))
                return -ZEROOS_DYN_EBADELF;
            uint32_t chain = ed_le32(bytes + chain_at);
            if ((chain | 1U) == (hash | 1U)) {
                if (symbol_count != 0 && index >= symbol_count)
                    return -ZEROOS_DYN_EBADELF;
                if (ed_symbol_matches(bytes, info, index, name)) {
                    uint64_t value = 0;
                    ed_symbol_fields(bytes, info, index, &value, 0, 0, 0, 0);
                    if (value_out)
                        *value_out = value;
                    return 0;
                }
            }
            if (chain & 1U)
                break;
            ++index;
        }
        return -ZEROOS_DYN_ENOSYM;
    }

    return -ZEROOS_DYN_ENOSYM;
}

/* ---- Relocation planning ---------------------------------------------- */

static int ed_reloc_table(const uint8_t *image,
                          const struct zeroos_dyn_info *info,
                          uint64_t table_offset, uint64_t table_size,
                          uint64_t entry_size, uint64_t main_bias,
                          const struct zeroos_dyn_resolver *resolver,
                          struct zeroos_dyn_reloc *out, uint32_t capacity,
                          uint32_t *count_io, int *error_out) {
    uint64_t count = entry_size ? table_size / entry_size : 0;
    if (entry_size != RELA_SIZE || table_size % RELA_SIZE != 0)
        return -ZEROOS_DYN_EBADELF;
    if (!ed_range(table_offset, table_size, ~0ULL))
        return -ZEROOS_DYN_EBADELF;
    for (uint64_t i = 0; i < count; ++i) {
        const uint8_t *rela = image + table_offset + i * RELA_SIZE;
        uint64_t r_offset = ed_le64(rela);
        uint64_t r_info = ed_le64(rela + 8);
        int64_t r_addend = (int64_t)ed_le64(rela + 16);
        uint32_t type = (uint32_t)(r_info & 0xffffffffULL);
        uint32_t sym_index = (uint32_t)(r_info >> 32);
        uint64_t address = 0;

        if (type == ZEROOS_R_X86_64_NONE)
            continue;
        if (type != ZEROOS_R_X86_64_RELATIVE && type != ZEROOS_R_X86_64_64 &&
            type != ZEROOS_R_X86_64_GLOB_DAT &&
            type != ZEROOS_R_X86_64_JUMP_SLOT) {
            *error_out = ZEROOS_DYN_EUNSUP;
            return -ZEROOS_DYN_EUNSUP;
        }
        /* The relocation target must lie inside the image's own load range. */
        if (r_offset < info->load_min || r_offset >= info->load_max) {
            *error_out = ZEROOS_DYN_EBADELF;
            return -ZEROOS_DYN_EBADELF;
        }
        if (ed_add(r_offset, main_bias, &address) != 0) {
            *error_out = ZEROOS_DYN_EBADELF;
            return -ZEROOS_DYN_EBADELF;
        }
        if (*count_io >= capacity) {
            *error_out = ZEROOS_DYN_ENOMEM;
            return -ZEROOS_DYN_ENOMEM;
        }
        struct zeroos_dyn_reloc *slot = &out[*count_io];
        slot->type = type;
        slot->symbol_index = sym_index;
        slot->address = address;

        uint64_t value = 0;
        if (type == ZEROOS_R_X86_64_RELATIVE) {
            value = (uint64_t)r_addend + main_bias;
        } else {
            if (sym_index == 0) {
                /* Symbol 0: the undefined symbol, resolves to 0. */
                value = (uint64_t)r_addend;
            } else {
                uint64_t sym_value = 0;
                uint8_t bind = 0, defined = 0;
                const char *sym_name = 0;
                int rc = zeroos_dyn_symbol(image, info, sym_index, &sym_value,
                                           &bind, &defined, &sym_name);
                if (rc != 0) {
                    *error_out = ZEROOS_DYN_EBADELF;
                    return -ZEROOS_DYN_EBADELF;
                }
                uint64_t resolved = 0;
                int have = 0;
                if (defined && sym_name) {
                    resolved = sym_value + main_bias;
                    have = 1;
                } else if (sym_name && resolver && resolver->lookup) {
                    if (resolver->lookup(resolver->context, sym_name,
                                         &resolved) == 0)
                        have = 1;
                }
                if (!have) {
                    if (bind == ZEROOS_STB_WEAK) {
                        resolved = 0;
                    } else {
                        *error_out = ZEROOS_DYN_ENOSYM;
                        return -ZEROOS_DYN_ENOSYM;
                    }
                }
                value = resolved + (uint64_t)r_addend;
            }
        }
        slot->value = value;
        ++*count_io;
    }
    return 0;
}

int zeroos_dyn_plan_relocs(const void *image, const struct zeroos_dyn_info *info,
                           uint64_t main_bias,
                           const struct zeroos_dyn_resolver *resolver,
                           struct zeroos_dyn_reloc *out, uint32_t capacity,
                           uint32_t *reloc_count_out) {
    uint32_t count = 0;
    int error = 0;

    if (reloc_count_out)
        *reloc_count_out = 0;
    if (!image || !info || !out || capacity == 0 || !info->valid)
        return -ZEROOS_DYN_EINVAL;
    const uint8_t *bytes = (const uint8_t *)image;

    if (info->has_rela && info->relasz != 0) {
        int rc = ed_reloc_table(bytes, info, info->rela_offset, info->relasz,
                                info->relaent, main_bias, resolver, out,
                                capacity, &count, &error);
        if (rc != 0)
            return error ? -error : rc;
    }
    if (info->has_jmprel && info->pltrelsz != 0) {
        int rc = ed_reloc_table(bytes, info, info->jmprel_offset, info->pltrelsz,
                                RELA_SIZE, main_bias, resolver, out, capacity,
                                &count, &error);
        if (rc != 0)
            return error ? -error : rc;
    }
    if (reloc_count_out)
        *reloc_count_out = count;
    return (int)count;
}

/* ---- Layout planning -------------------------------------------------- */

int zeroos_dyn_plan_layout(const uint64_t *spans, const uint64_t *load_min,
                           uint32_t count, uint64_t *biases_out,
                           int *error_out) {
    if (error_out)
        *error_out = 0;
    if (!spans || !load_min || !biases_out || count == 0 ||
        count > ZEROOS_DYN_MAX_OBJECTS) {
        if (error_out)
            *error_out = ZEROOS_DYN_EINVAL;
        return -ZEROOS_DYN_EINVAL;
    }
    uint64_t cursor = ZEROOS_DYN_LOAD_BASE;
    for (uint32_t i = 0; i < count; ++i) {
        if (spans[i] == 0 || load_min[i] > ZEROOS_DYN_LOAD_BASE) {
            if (error_out)
                *error_out = ZEROOS_DYN_EINVAL;
            return -ZEROOS_DYN_EINVAL;
        }
        uint64_t span = ed_align_up(spans[i], ZEROOS_DYN_PAGE_SIZE);
        if (span == 0 || !ed_range(span, 0, ZEROOS_DYN_LIMIT - cursor)) {
            if (error_out)
                *error_out = ZEROOS_DYN_ENOMEM;
            return -ZEROOS_DYN_ENOMEM;
        }
        if (cursor + span > ZEROOS_DYN_LIMIT) {
            if (error_out)
                *error_out = ZEROOS_DYN_ENOMEM;
            return -ZEROOS_DYN_ENOMEM;
        }
        /* bias = runtime base of this object (cursor) - link-time page base */
        biases_out[i] = cursor - load_min[i];
        cursor += span;
    }
    return 0;
}

/* ---- Deterministic self-test ------------------------------------------ */

struct ed_test_image {
    uint8_t bytes[4096];
    uint64_t size;
};

static void ed_put16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xffU);
    p[1] = (uint8_t)((v >> 8) & 0xffU);
}

static void ed_put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xffU);
    p[1] = (uint8_t)((v >> 8) & 0xffU);
    p[2] = (uint8_t)((v >> 16) & 0xffU);
    p[3] = (uint8_t)((v >> 24) & 0xffU);
}

static void ed_put64(uint8_t *p, uint64_t v) {
    ed_put32(p, (uint32_t)v);
    ed_put32(p + 4, (uint32_t)(v >> 32));
}

/*
 * Build a small ET_DYN image with two PT_LOAD segments (R-X at 0x1000,
 * RW at 0x2000), a PT_DYNAMIC in the RW segment, and optionally PT_INTERP.
 * The layout is:
 *   [0x000..0x1000)  headers + interp string + dynstr + dynsym
 *   [0x1000..0x2000) code ("R-X") bytes
 *   [0x2000..)       dynamic table + SysV hash + relocations
 * The caller fills the segment contents through the returned pointers.
 */
struct ed_test_layout {
    uint8_t *bytes;
    uint64_t size;
    uint8_t *dynstr;
    uint8_t *dynsym;
    uint8_t *hash;
    uint8_t *rela;
    uint8_t *jmprel;
    uint8_t *interp;
};

static void ed_test_build(struct ed_test_layout *layout, uint8_t *storage,
                          uint64_t storage_size, uint32_t needed_count,
                          uint32_t rela_count, uint32_t jmprel_count,
                          int with_interp, const char *golden_interp) {
    uint8_t *b = storage;
    for (uint64_t i = 0; i < storage_size; ++i)
        b[i] = 0;
    layout->bytes = b;
    layout->size = storage_size;

    /* ELF header. */
    b[0] = 0x7f; b[1] = 'E'; b[2] = 'L'; b[3] = 'F';
    b[4] = 2; b[5] = 1; b[6] = 1;
    ed_put16(b + 16, ZEROOS_ELF_ET_DYN);
    ed_put16(b + 18, 62U);
    ed_put32(b + 20, 1U);
    ed_put64(b + 24, 0x1000);        /* entry */
    ed_put64(b + 32, 64U);           /* phoff */
    ed_put16(b + 52, EHDR_SIZE);
    ed_put16(b + 54, PHDR_SIZE);
    ed_put16(b + 56, with_interp ? 5U : 4U);

    /* Data region in the first page: interp @0x200, dynstr @0x280,
     * dynsym @0x380 (aligned 0x100), hash @0x680, rela @0x700, jmprel @0x880
     * (all inside [0, 0x1000)). */
    uint64_t ph = 64U;
    /* PT_LOAD R-X: file [0,0x1000) -> vaddr 0x1000 */
    ed_put32(b + ph, ZEROOS_PT_LOAD); ed_put32(b + ph + 4, ZEROOS_PF_R | ZEROOS_PF_X);
    ed_put64(b + ph + 8, 0);
    ed_put64(b + ph + 16, 0x1000);
    ed_put64(b + ph + 32, 0x1000);
    ed_put64(b + ph + 40, 0x1000);
    ed_put64(b + ph + 48, ZEROOS_DYN_PAGE_SIZE);
    ph += PHDR_SIZE;
    /* PT_LOAD RW: file [0x2000,0x3000) -> vaddr 0x2000 */
    ed_put32(b + ph, ZEROOS_PT_LOAD); ed_put32(b + ph + 4, ZEROOS_PF_R | ZEROOS_PF_W);
    ed_put64(b + ph + 8, 0x2000);
    ed_put64(b + ph + 16, 0x2000);
    ed_put64(b + ph + 32, 0x1000);
    ed_put64(b + ph + 40, 0x1000);
    ed_put64(b + ph + 48, ZEROOS_DYN_PAGE_SIZE);
    ph += PHDR_SIZE;
    /* PT_DYNAMIC: in the RW segment; vaddr 0x2200, file 0x2200 (identity) */
    ed_put32(b + ph, ZEROOS_PT_DYNAMIC); ed_put32(b + ph + 4, ZEROOS_PF_R | ZEROOS_PF_W);
    ed_put64(b + ph + 8, 0x2200);
    ed_put64(b + ph + 16, 0x2200);
    ed_put64(b + ph + 32, 16U * 16U);
    ed_put64(b + ph + 40, 16U * 16U);
    ed_put64(b + ph + 48, 8);
    ph += PHDR_SIZE;
    /* PT_GNU_RELRO: vaddr 0x2000 size 0x1000 */
    ed_put32(b + ph, ZEROOS_PT_GNU_RELRO); ed_put32(b + ph + 4, ZEROOS_PF_R);
    ed_put64(b + ph + 8, 0x2000);
    ed_put64(b + ph + 16, 0x2000);
    ed_put64(b + ph + 32, 0);
    ed_put64(b + ph + 40, 0x1000);
    ed_put64(b + ph + 48, ZEROOS_DYN_PAGE_SIZE);
    ph += PHDR_SIZE;
    if (with_interp) {
        /* PT_INTERP at vaddr 0x1100 -> file 0x100 inside the R-X segment,
         * but keep it inside the first segment's file offset (= vaddr). */
        ed_put32(b + ph, ZEROOS_PT_INTERP);
        ed_put32(b + ph + 4, ZEROOS_PF_R);
        ed_put64(b + ph + 8, 0x200);       /* file offset */
        ed_put64(b + ph + 16, 0x1200);     /* vaddr */
        const char *src = golden_interp;
        uint64_t n = 0;
        while (src[n]) {
            b[0x200 + n] = (uint8_t)src[n];
            ++n;
        }
        b[0x200 + n] = 0;
        ed_put64(b + ph + 32, n + 1U);
        ed_put64(b + ph + 40, n + 1U);
        ed_put64(b + ph + 48, 1);
        layout->interp = b + 0x200;
        ph += PHDR_SIZE;
    } else {
        layout->interp = 0;
    }

    /* dynstr at file 0x280 (vaddr 0x1280): "" then symbol names. */
    layout->dynstr = b + 0x280;
    /* dynsym at file 0x380 (vaddr 0x1380), 3 entries (0=undef, 1=global
     * defined "target", 2=undefined "helper"). */
    layout->dynsym = b + 0x380;
    /* Entry 1: target @0x1000 */
    ed_put32(b + 0x380 + 24, 1U);          /* st_name -> "target" */
    b[0x380 + 24 + 4] = 0x12;              /* STB_GLOBAL | STT_FUNC */
    ed_put16(b + 0x380 + 24 + 6, 5U);      /* defined */
    ed_put64(b + 0x380 + 24 + 8, 0x1000);
    /* Entry 2: helper undefined, weak (0x22 -> STB_WEAK|STT_FUNC) */
    ed_put32(b + 0x380 + 48, 8U);          /* st_name -> "helper" */
    b[0x380 + 48 + 4] = 0x22;
    ed_put16(b + 0x380 + 48 + 6, 0U);      /* UND */
    ed_put64(b + 0x380 + 48 + 8, 0);

    /* SysV hash at file 0x680 (vaddr 0x1680): nbucket=1, nchain=3,
     * bucket[0]=1, chain[0]=0, chain[1]=0, chain[2]=0. */
    layout->hash = b + 0x680;
    ed_put32(b + 0x680, 1U);
    ed_put32(b + 0x680 + 4, 3U);
    ed_put32(b + 0x680 + 8, 1U);           /* bucket[0] */
    ed_put32(b + 0x680 + 12, 0U);          /* chain[0] */
    ed_put32(b + 0x680 + 16, 0U);          /* chain[1] */
    ed_put32(b + 0x680 + 20, 0U);          /* chain[2] */

    /* rela at file 0x700 (vaddr 0x1700): RELATIVE at offset 0x2000. */
    layout->rela = b + 0x700;
    for (uint32_t i = 0; i < rela_count && i < 4U; ++i) {
        uint8_t *r = b + 0x700 + (uint64_t)i * RELA_SIZE;
        ed_put64(r, 0x2000);               /* r_offset */
        ed_put64(r + 8, (uint64_t)ZEROOS_R_X86_64_RELATIVE); /* r_info */
        ed_put64(r + 16, 0x3000);          /* addend */
    }
    /* jmprel at file 0x880 (vaddr 0x1880): JUMP_SLOT for symbol 1. */
    layout->jmprel = b + 0x880;
    for (uint32_t i = 0; i < jmprel_count && i < 2U; ++i) {
        uint8_t *r = b + 0x880 + (uint64_t)i * RELA_SIZE;
        ed_put64(r, 0x2018);               /* r_offset */
        ed_put64(r + 8, ((uint64_t)1U << 32) | ZEROOS_R_X86_64_JUMP_SLOT);
        ed_put64(r + 16, 0);
    }

    /* dt_NEEDED name placeholders are written by the caller; dynstr holds
     * names at offsets 1, 8, 16 for up to two needed entries. */
    (void)needed_count;
}

static int ed_test_strcpy(uint8_t *dst, const char *src) {
    uint64_t i = 0;
    while (src[i]) {
        dst[i] = (uint8_t)src[i];
        ++i;
    }
    dst[i] = 0;
    return (int)i + 1;
}

static uint64_t ed_test_fill_dynamic(uint8_t *b, uint32_t needed_count,
                                     uint32_t rela_count, uint32_t jmprel_count) {
    uint8_t *dyn = b + 0x2200;
    uint64_t n = 0;
#define ED_DT(tag, val) do { \
        ed_put64(dyn + n * 16U, (uint64_t)(tag)); \
        ed_put64(dyn + n * 16U + 8, (uint64_t)(val)); \
        ++n; \
    } while (0)
    for (uint32_t i = 0; i < needed_count; ++i)
        ED_DT(ZEROOS_DT_NEEDED, 16U + i * 8U);
    ED_DT(ZEROOS_DT_STRTAB, 0x1280);       /* vaddr of file 0x280 */
    ED_DT(ZEROOS_DT_STRSZ, 0x60);
    ED_DT(ZEROOS_DT_SYMTAB, 0x1380);       /* vaddr of file 0x380 */
    ED_DT(ZEROOS_DT_SYMENT, SYM_SIZE);
    ED_DT(ZEROOS_DT_HASH, 0x1680);
    if (rela_count) {
        ED_DT(ZEROOS_DT_RELA, 0x1700);
        ED_DT(ZEROOS_DT_RELASZ, (uint64_t)rela_count * RELA_SIZE);
        ED_DT(ZEROOS_DT_RELAENT, RELA_SIZE);
    }
    if (jmprel_count) {
        ED_DT(ZEROOS_DT_JMPREL, 0x1880);
        ED_DT(ZEROOS_DT_PLTRELSZ, (uint64_t)jmprel_count * RELA_SIZE);
        ED_DT(ZEROOS_DT_PLTREL, ZEROOS_DT_RELA);
    }
    ED_DT(ZEROOS_DT_NULL, 0);
#undef ED_DT
    return n;
}

static int ed_test_resolver_lookup(void *context, const char *name,
                                   uint64_t *value_out) {
    (void)context;
    /* Only "helper" resolves, at 0x5000; "target" is local. */
    const char *want = "helper";
    uint64_t i = 0;
    while (name[i] && name[i] == want[i])
        ++i;
    if (name[i] == '\0' && want[i] == '\0') {
        *value_out = 0x5000;
        return 0;
    }
    return -ZEROOS_DYN_ENOSYM;
}

int zeroos_elf_dynamic_self_test(void) {
    static uint8_t storage[0x3000];
    struct ed_test_layout layout;
    struct zeroos_dyn_info info;
    struct zeroos_dyn_segment segments[ZEROOS_DYN_MAX_OBJECTS];
    uint32_t segment_count = 0;
    uint64_t value = 0;

    /* 1. Parse a PIE with interp, one needed, one rela, one jmprel. */
    ed_test_build(&layout, storage, sizeof(storage), 1U, 1U, 1U, 1,
                  ZEROOS_DYN_INTERP_PATH);
    /* dynstr: "" @0, "target" @1, "helper" @8, "libz.so.1" @16 */
    ed_test_strcpy(layout.dynstr + 1, "target");
    ed_test_strcpy(layout.dynstr + 8, "helper");
    ed_test_strcpy(layout.dynstr + 16, "libz.so.1");
    ed_test_fill_dynamic(storage, 1U, 1U, 1U);
    if (zeroos_dyn_parse(storage, sizeof(storage), &info, segments,
                         ZEROOS_DYN_MAX_OBJECTS, &segment_count) != 0)
        return -1;
    if (!info.valid || !info.is_dyn || !info.has_interp || !info.interp_ok ||
        info.needed_count != 1U || info.entry != 0x1000 ||
        info.segment_count != 2U || segment_count != 2U ||
        info.load_min != 0x1000 || info.load_max != 0x3000 ||
        info.has_sysv_hash != 1U || info.has_rela != 1U ||
        info.has_jmprel != 1U || info.strtab_offset != 0x280 ||
        info.symtab_offset != 0x380 || info.hash_offset != 0x680)
        return -1;
    /* Needed name decoded from dynstr. */
    const char *want = "libz.so.1";
    for (uint32_t i = 0; i < 9U; ++i)
        if (info.needed[0].name[i] != want[i])
            return -1;

    /* 2. Symbol lookup through the SysV hash finds the defined symbol. */
    if (zeroos_dyn_lookup_symbol(storage, &info, "target", &value) != 0 ||
        value != 0x1000)
        return -1;
    if (zeroos_dyn_lookup_symbol(storage, &info, "helper", &value) == 0)
        return -1; /* undefined symbols never match */
    if (zeroos_dyn_lookup_symbol(storage, &info, "absent", &value) == 0)
        return -1;

    /* 3. Relocation plan: RELATIVE + JUMP_SLOT, bias applied. */
    struct zeroos_dyn_reloc relocs[4];
    uint32_t reloc_count = 0;
    struct zeroos_dyn_resolver resolver = { 0, ed_test_resolver_lookup };
    int n = zeroos_dyn_plan_relocs(storage, &info, 0x700000000000ULL,
                                   &resolver, relocs, 4U, &reloc_count);
    if (n != 2 || reloc_count != 2U)
        return -1;
    if (relocs[0].type != ZEROOS_R_X86_64_RELATIVE ||
        relocs[0].address != 0x700000000000ULL + 0x2000 ||
        relocs[0].value != 0x700000000000ULL + 0x3000)
        return -1;
    if (relocs[1].type != ZEROOS_R_X86_64_JUMP_SLOT ||
        relocs[1].address != 0x700000000000ULL + 0x2018 ||
        relocs[1].value != 0x1000 + 0x700000000000ULL)
        return -1;

    /* 4. Wrong interpreter path parses but is flagged not ok. */
    ed_test_build(&layout, storage, sizeof(storage), 0U, 0U, 0U, 1,
                  "/lib/ld-linux.so.2");
    ed_test_strcpy(layout.dynstr + 1, "target");
    ed_test_strcpy(layout.dynstr + 8, "helper");
    ed_test_fill_dynamic(storage, 0U, 0U, 0U);
    if (zeroos_dyn_parse(storage, sizeof(storage), &info, 0,
                         0, 0) != 0 || !info.has_interp || info.interp_ok)
        return -1;

    /* 5. Malformed images fail closed. */
    ed_test_build(&layout, storage, sizeof(storage), 0U, 0U, 0U, 0, 0);
    ed_test_strcpy(layout.dynstr + 1, "target");
    ed_test_strcpy(layout.dynstr + 8, "helper");
    ed_test_fill_dynamic(storage, 0U, 0U, 0U);
    if (zeroos_dyn_parse(storage, 32U, &info, 0, 0, 0) == 0)
        return -1; /* truncated header */
    uint8_t saved = storage[0];
    storage[0] = 0;
    if (zeroos_dyn_parse(storage, sizeof(storage), &info, 0, 0, 0) == 0)
        return -1; /* bad magic */
    storage[0] = saved;
    ed_put16(storage + 16, 1U); /* ET_REL */
    if (zeroos_dyn_parse(storage, sizeof(storage), &info, 0, 0, 0) == 0)
        return -1;
    ed_put16(storage + 16, ZEROOS_ELF_ET_DYN);
    ed_put16(storage + 56, 0); /* phnum 0 */
    if (zeroos_dyn_parse(storage, sizeof(storage), &info, 0, 0, 0) == 0)
        return -1;
    ed_put16(storage + 56, 4U);
    ed_put64(storage + 64 + 8 + 0, 0x2000); /* LOAD offset... */
    /* Make filesz exceed memsz: invalid. */
    ed_put64(storage + 64 + 32, 0x2000);
    ed_put64(storage + 64 + 40, 0x1000);
    if (zeroos_dyn_parse(storage, sizeof(storage), &info, 0, 0, 0) == 0)
        return -1;

    /* 6. Layout: two objects placed on page boundaries below the limit. */
    uint64_t spans[2] = { 0x2000, 0x1800 };
    uint64_t mins[2] = { 0x1000, 0x1000 };
    uint64_t biases[2] = { 0, 0 };
    int error = 0;
    if (zeroos_dyn_plan_layout(spans, mins, 2U, biases, &error) != 0 ||
        error != 0)
        return -1;
    if (biases[0] != ZEROOS_DYN_LOAD_BASE - 0x1000 ||
        biases[1] != (ZEROOS_DYN_LOAD_BASE + 0x2000) - 0x1000)
        return -1;
    /* Overflow past ZEROOS_DYN_LIMIT is refused. */
    uint64_t huge[1] = { ZEROOS_DYN_LIMIT };
    if (zeroos_dyn_plan_layout(huge, mins, 1U, biases, &error) == 0 ||
        error != ZEROOS_DYN_ENOMEM)
        return -1;

    return 0;
}
