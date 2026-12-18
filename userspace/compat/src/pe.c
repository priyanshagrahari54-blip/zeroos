/* PE header validator.  See pe.h. */
#include <zeroos/compat/pe.h>

static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}
static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int zpe_validate(const uint8_t *image, uint32_t file_size,
                 struct zpe_info *out_info) {
    uint32_t lfanew, pe_off, opt_off, sect_off, opt_size;
    uint16_t machine, nsec, opt_magic;
    uint32_t entry, img_size, hdr_size;

    if (!image)
        return ZPE_BADARG;
    if (file_size < 64) /* DOS header minimum */
        return ZPE_TRUNCATED;
    if (image[0] != 'M' || image[1] != 'Z')
        return ZPE_BAD_MAGIC;
    lfanew = rd32(image + 0x3c);
    if (lfanew < 64 || lfanew > file_size)
        return ZPE_BAD_LAYOUT;
    pe_off = lfanew;
    if ((uint64_t)pe_off + 4 + 20 + 2 > file_size)
        return ZPE_TRUNCATED;
    if (image[pe_off] != 'P' || image[pe_off + 1] != 'E' ||
        image[pe_off + 2] != 0 || image[pe_off + 3] != 0)
        return ZPE_BAD_MAGIC;

    machine = rd16(image + pe_off + 4);
    if (machine != 0x8664) /* IMAGE_FILE_MACHINE_AMD64 */
        return ZPE_UNSUPPORTED_MACHINE;
    nsec = rd16(image + pe_off + 6);
    opt_size = rd16(image + pe_off + 20);
    opt_off = pe_off + 24;
    if ((uint64_t)opt_off + opt_size > file_size)
        return ZPE_TRUNCATED;
    /* SizeOfImage and SizeOfHeaders occupy bytes 56..63. */
    if (opt_size < 64)
        return ZPE_TRUNCATED;
    opt_magic = rd16(image + opt_off);
    if (opt_magic != 0x20b) /* PE32+ */
        return ZPE_UNSUPPORTED_FORMAT;

    entry = rd32(image + opt_off + 16);
    img_size = rd32(image + opt_off + 56);
    hdr_size = rd32(image + opt_off + 60);
    if (nsec == 0 || nsec > 96) /* PE limit */
        return ZPE_BAD_LAYOUT;
    sect_off = opt_off + opt_size;
    if ((uint64_t)sect_off + (uint64_t)nsec * 40 > file_size)
        return ZPE_TRUNCATED;
    if (hdr_size == 0 || hdr_size > file_size || hdr_size > img_size ||
        hdr_size < sect_off + (uint64_t)nsec * 40)
        return ZPE_BAD_LAYOUT;
    if (img_size == 0)
        return ZPE_BAD_LAYOUT;
    if (entry >= img_size)
        return ZPE_BAD_LAYOUT;
    for (uint32_t i=0; i<nsec; ++i) {
        const uint8_t *section=image+sect_off+(uint64_t)i*40ULL;
        uint32_t virtual_size=rd32(section+8);
        uint32_t virtual_address=rd32(section+12);
        uint32_t raw_size=rd32(section+16);
        uint32_t raw_offset=rd32(section+20);
        uint32_t mapped_size=virtual_size>raw_size ? virtual_size : raw_size;
        uint64_t virtual_end=(uint64_t)virtual_address+mapped_size;
        uint64_t raw_end=(uint64_t)raw_offset+raw_size;
        if (!mapped_size || virtual_address<hdr_size ||
            virtual_address>img_size ||
            mapped_size>img_size-virtual_address)
            return ZPE_BAD_LAYOUT;
        if (raw_size && (raw_offset<hdr_size || raw_offset>file_size ||
                         raw_size>file_size-raw_offset))
            return ZPE_BAD_LAYOUT;
        for (uint32_t j=0; j<i; ++j) {
            const uint8_t *prior=image+sect_off+(uint64_t)j*40ULL;
            uint32_t prior_virtual_size=rd32(prior+8);
            uint32_t prior_virtual_address=rd32(prior+12);
            uint32_t prior_raw_size=rd32(prior+16);
            uint32_t prior_raw_offset=rd32(prior+20);
            uint32_t prior_mapped_size=
                prior_virtual_size>prior_raw_size ?
                prior_virtual_size : prior_raw_size;
            uint64_t prior_virtual_end=
                (uint64_t)prior_virtual_address+prior_mapped_size;
            uint64_t prior_raw_end=
                (uint64_t)prior_raw_offset+prior_raw_size;
            if ((virtual_address<prior_virtual_end &&
                 prior_virtual_address<virtual_end) ||
                (raw_size && prior_raw_size &&
                 raw_offset<prior_raw_end && prior_raw_offset<raw_end))
                return ZPE_BAD_LAYOUT;
        }
    }

    if (out_info) {
        out_info->image_size = img_size;
        out_info->header_size = hdr_size;
        out_info->entry_rva = entry;
        out_info->section_count = nsec;
        out_info->file_size = file_size;
    }
    return ZPE_OK;
}

const char *zpe_result_str(int result) {
    switch (result) {
    case ZPE_OK: return "ok";
    case ZPE_BADARG: return "bad argument";
    case ZPE_TRUNCATED: return "truncated image";
    case ZPE_BAD_MAGIC: return "bad MZ/PE magic";
    case ZPE_UNSUPPORTED_MACHINE: return "machine not x86-64";
    case ZPE_UNSUPPORTED_FORMAT: return "not PE32+";
    case ZPE_BAD_LAYOUT: return "header layout out of range";
    case ZPE_WX_VIOLATION: return "section requests write+execute";
    case ZPE_NOSPACE: return "mapping buffer too small";
    default: return "unknown";
    }
}

/* --- loader stage 2 -------------------------------------------------- */

struct pe_layout {
    uint32_t opt_off;
    uint32_t opt_size;
    uint32_t sect_off;
    uint32_t nsec;
    uint32_t hdr_size;
    uint32_t img_size;
};

/* Re-derive the header layout of an image that has already passed
 * zpe_validate; a defensive failure here is a bug, not user input. */
static int pe_layout(const uint8_t *image, uint32_t file_size,
                     struct pe_layout *l) {
    uint32_t lfanew;

    if (file_size < 64)
        return ZPE_TRUNCATED;
    lfanew = rd32(image + 0x3c);
    if (lfanew < 64 || (uint64_t)lfanew + 24 > file_size)
        return ZPE_TRUNCATED;
    l->opt_off = lfanew + 24;
    l->opt_size = rd16(image + lfanew + 20);
    if (l->opt_size < 64 || (uint64_t)l->opt_off + l->opt_size > file_size)
        return ZPE_TRUNCATED;
    l->sect_off = l->opt_off + l->opt_size;
    l->nsec = rd16(image + lfanew + 6);
    l->hdr_size = rd32(image + l->opt_off + 60);
    l->img_size = rd32(image + l->opt_off + 56);
    if (l->nsec == 0 || l->nsec > 96 ||
        (uint64_t)l->sect_off + (uint64_t)l->nsec * 40 > file_size)
        return ZPE_TRUNCATED;
    return ZPE_OK;
}

/* Translate an RVA + length to a file offset using the section table.
 * Returns ZPE_OK or ZPE_TRUNCATED (RVA outside the file-backed image,
 * or it reaches into a section's zero-fill tail). */
static int pe_rva_to_off(const uint8_t *image, uint32_t file_size,
                         const struct pe_layout *l, uint32_t rva,
                         uint32_t len, uint32_t *off) {
    uint32_t i;

    if (len == 0)
        return ZPE_TRUNCATED;
    if (rva < l->hdr_size) {
        if ((uint64_t)rva + len > file_size)
            return ZPE_TRUNCATED;
        *off = rva;
        return ZPE_OK;
    }
    for (i = 0; i < l->nsec; ++i) {
        const uint8_t *s = image + l->sect_off + (uint64_t)i * 40;
        uint32_t vsz = rd32(s + 8);
        uint32_t va = rd32(s + 12);
        uint32_t rawsz = rd32(s + 16);
        uint32_t rawptr = rd32(s + 20);
        uint32_t mapped = vsz > rawsz ? vsz : rawsz;

        if (rva < va || (uint64_t)rva + len > (uint64_t)va + mapped)
            continue;
        if ((uint64_t)(rva - va) + len > rawsz)
            return ZPE_TRUNCATED; /* zero-fill tail: no file bytes */
        if ((uint64_t)rawptr + (rva - va) + len > file_size)
            return ZPE_TRUNCATED;
        *off = rawptr + (rva - va);
        return ZPE_OK;
    }
    return ZPE_TRUNCATED;
}

uint32_t zpe_section_permissions(uint32_t characteristics) {
    uint32_t p = 0;

    if (characteristics & 0x20000000u) /* IMAGE_SCN_MEM_EXECUTE */
        p |= ZPE_SEC_EXEC;
    if (characteristics & 0x40000000u) /* IMAGE_SCN_MEM_READ */
        p |= ZPE_SEC_READ;
    if (characteristics & 0x80000000u) /* IMAGE_SCN_MEM_WRITE */
        p |= ZPE_SEC_WRITE;
    if (characteristics & 0x00000020u) /* IMAGE_SCN_CNT_CODE */
        p |= ZPE_SEC_CODE;
    return p;
}

int zpe_parse_sections(const uint8_t *image, uint32_t file_size,
                       struct zpe_section *out, uint32_t max,
                       uint32_t *count) {
    struct pe_layout l;
    int rc;
    uint32_t i;

    if (!image || !out || !count)
        return ZPE_BADARG;
    *count = 0;
    rc = zpe_validate(image, file_size, 0);
    if (rc != ZPE_OK)
        return rc;
    rc = pe_layout(image, file_size, &l);
    if (rc != ZPE_OK)
        return rc;
    if (l.nsec > max)
        return ZPE_TRUNCATED; /* never a silent truncation */
    for (i = 0; i < l.nsec; ++i) {
        const uint8_t *s = image + l.sect_off + (uint64_t)i * 40;
        uint32_t k;

        for (k = 0; k < 8 && s[k]; ++k)
            out[i].name[k] = (char)s[k];
        out[i].name[k] = 0;
        for (; k < 8; ++k)
            out[i].name[k] = 0;
        out[i].name[8] = 0;
        out[i].virtual_size = rd32(s + 8);
        out[i].virtual_address = rd32(s + 12);
        out[i].raw_size = rd32(s + 16);
        out[i].raw_offset = rd32(s + 20);
        out[i].characteristics = rd32(s + 36);
        out[i].permissions = zpe_section_permissions(out[i].characteristics);
    }
    *count = l.nsec;
    return ZPE_OK;
}

int zpe_parse_imports(const uint8_t *image, uint32_t file_size,
                      struct zpe_import *out, uint32_t max,
                      uint32_t *count) {
    struct pe_layout l;
    uint32_t dir_rva, dir_size, desc_off, n = 0;
    uint32_t descriptors, i;
    int rc;

    if (!image || !out || !count)
        return ZPE_BADARG;
    *count = 0;
    rc = zpe_validate(image, file_size, 0);
    if (rc != ZPE_OK)
        return rc;
    rc = pe_layout(image, file_size, &l);
    if (rc != ZPE_OK)
        return rc;
    /* PE32+ data directory 1 = import directory (opt + 120/124). */
    if (l.opt_size < 128 || rd32(image + l.opt_off + 108) < 2)
        return ZPE_OK; /* no import directory declared */
    dir_rva = rd32(image + l.opt_off + 120);
    dir_size = rd32(image + l.opt_off + 124);
    if (dir_rva == 0 || dir_size == 0)
        return ZPE_OK;
    if (dir_size < 20)
        return ZPE_TRUNCATED;
    rc = pe_rva_to_off(image, file_size, &l, dir_rva, 20, &desc_off);
    if (rc != ZPE_OK)
        return rc;
    descriptors = dir_size / 20;
    if (descriptors > 64)
        descriptors = 64;

    for (i = 0; i < descriptors; ++i) {
        const uint8_t *d;

        if ((uint64_t)desc_off + (uint64_t)(i + 1) * 20 > file_size)
            return ZPE_TRUNCATED;
        d = image + desc_off + i * 20;
        uint32_t oft, name_rva, ft, thunk_rva, thunk_off, name_off;
        uint32_t entries = 0, k;
        uint8_t empty = 1;

        for (k = 0; k < 20; ++k)
            if (d[k])
                empty = 0;
        if (empty) {
            *count = n; /* well-formed terminator */
            return ZPE_OK;
        }
        if (n >= max)
            return ZPE_TRUNCATED; /* no silent truncation */

        oft = rd32(d + 0);
        name_rva = rd32(d + 12);
        ft = rd32(d + 16);
        if (name_rva == 0 || (oft == 0 && ft == 0))
            return ZPE_TRUNCATED;
        rc = pe_rva_to_off(image, file_size, &l, name_rva, 1, &name_off);
        if (rc != ZPE_OK)
            return rc;
        /* DLL name: bounded NUL-terminated scan inside the file. */
        for (k = 0; k < sizeof(out[n].dll) - 1; ++k) {
            if ((uint64_t)name_off + k >= file_size)
                return ZPE_TRUNCATED;
            out[n].dll[k] = (char)image[name_off + k];
            if (out[n].dll[k] == 0)
                break;
        }
        if (k == 0 || k == sizeof(out[n].dll) - 1)
            return ZPE_TRUNCATED; /* empty, unterminated or too long */
        out[n].first_thunk_rva = ft ? ft : oft;
        out[n].name_count = 0;
        out[n].ordinal_count = 0;

        thunk_rva = oft ? oft : ft;
        rc = pe_rva_to_off(image, file_size, &l, thunk_rva, 8, &thunk_off);
        if (rc != ZPE_OK)
            return rc;
        for (;;) {
            uint64_t entry;
            const uint8_t *t = image + thunk_off + entries * 8;
            uint32_t hn_off;

            if ((uint64_t)thunk_off + (uint64_t)(entries + 1) * 8 > file_size)
                return ZPE_TRUNCATED;
            entry = (uint64_t)rd32(t) | ((uint64_t)rd32(t + 4) << 32);
            if (entry == 0)
                break; /* thunk terminator */
            if (++entries > 1024)
                return ZPE_TRUNCATED; /* runaway thunk array */
            if (entry & 0x8000000000000000ULL) {
                out[n].ordinal_count++;
                continue;
            }
            if (entry > 0x7FFFFFFFULL)
                return ZPE_TRUNCATED;
            rc = pe_rva_to_off(image, file_size, &l,
                               (uint32_t)entry, 2, &hn_off);
            if (rc != ZPE_OK)
                return rc;
            /* Hint/name: 2-byte hint then a bounded symbol name. */
            {
                uint32_t sym = hn_off + 2;
                uint32_t s;

                for (s = 0; s < 256; ++s) {
                    if ((uint64_t)sym + s >= file_size)
                        return ZPE_TRUNCATED;
                    if (image[sym + s] == 0)
                        break;
                }
                if (s == 256)
                    return ZPE_TRUNCATED;
            }
            out[n].name_count++;
        }
        n++;
    }
    return ZPE_TRUNCATED; /* descriptor area exhausted: no terminator */
}

int zpe_map_image(const uint8_t *image, uint32_t file_size,
                  uint8_t *memory, uint32_t memory_cap,
                  struct zpe_info *out_info) {
    struct zpe_info info;
    struct pe_layout l;
    struct zpe_section secs[ZPE_MAX_SECTIONS];
    uint32_t nsec = 0, i;
    int rc;

    if (!image || !memory)
        return ZPE_BADARG;
    rc = zpe_validate(image, file_size, &info);
    if (rc != ZPE_OK)
        return rc;
    rc = pe_layout(image, file_size, &l);
    if (rc != ZPE_OK)
        return rc;
    rc = zpe_parse_sections(image, file_size, secs, ZPE_MAX_SECTIONS,
                            &nsec);
    if (rc != ZPE_OK)
        return rc;

    /* W^X: a section asking for write+execute is a hostile or broken
     * image; the ZEROOS loader refuses to map it, period. */
    for (i = 0; i < nsec; ++i)
        if ((secs[i].permissions & (ZPE_SEC_WRITE | ZPE_SEC_EXEC)) ==
            (ZPE_SEC_WRITE | ZPE_SEC_EXEC))
            return ZPE_WX_VIOLATION;

    if (memory_cap < info.image_size)
        return ZPE_NOSPACE;

    for (i = 0; i < info.image_size; ++i)
        memory[i] = 0;
    for (i = 0; i < info.header_size; ++i)
        memory[i] = image[i];
    for (i = 0; i < nsec; ++i) {
        uint32_t k;

        if (secs[i].raw_size == 0)
            continue;
        for (k = 0; k < secs[i].raw_size; ++k)
            memory[secs[i].virtual_address + k] =
                image[secs[i].raw_offset + k];
    }
    if (out_info)
        *out_info = info;
    return ZPE_OK;
}
