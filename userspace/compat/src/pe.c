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

static uint64_t rd64(const uint8_t *p) {
    uint64_t v = 0;
    uint32_t i;
    for (i = 0; i < 8; ++i)
        v |= (uint64_t)p[i] << (8 * i);
    return v;
}

/* Translate an RVA to a file offset through the section table.
 * Header RVAs (< SizeOfHeaders) map identity.  Section data must be
 * file-backed: an RVA inside the virtual extent but past the raw
 * extent is ZPE_BAD_LAYOUT (it names bytes the file does not hold). */
static int rva_to_off(const uint8_t *image, uint32_t file_size,
                      uint32_t nsec, uint32_t sect_off, uint32_t hdr_size,
                      uint32_t rva, uint32_t *off_out) {
    uint32_t i;
    if (rva < hdr_size) {
        if (rva >= file_size)
            return ZPE_BAD_LAYOUT;
        *off_out = rva;
        return ZPE_OK;
    }
    for (i = 0; i < nsec; ++i) {
        const uint8_t *s = image + sect_off + (uint64_t)i * 40ULL;
        uint32_t vsize = rd32(s + 8);
        uint32_t va = rd32(s + 12);
        uint32_t raw_size = rd32(s + 16);
        uint32_t raw_off = rd32(s + 20);
        uint32_t mapped = vsize > raw_size ? vsize : raw_size;
        if (rva >= va && rva - va < mapped) {
            uint32_t delta = rva - va;
            uint32_t off;
            if (delta >= raw_size)
                return ZPE_BAD_LAYOUT; /* zero-fill tail, not in file */
            off = raw_off + delta;
            if (off >= file_size)
                return ZPE_BAD_LAYOUT;
            *off_out = off;
            return ZPE_OK;
        }
    }
    return ZPE_BAD_LAYOUT;
}

/* Bounded C-string read from the image.  Hitting EOF before a NUL is
 * ZPE_TRUNCATED; a string that does not fit the caller's buffer is
 * ZPE_BAD_LAYOUT (refused, never clipped). */
static int read_cstr(const uint8_t *image, uint32_t file_size,
                     uint32_t off, char *dst, uint32_t cap) {
    uint32_t i = 0;
    if (!cap)
        return ZPE_BAD_LAYOUT;
    while (off + i < file_size) {
        char ch = (char)image[off + i];
        if (!ch) {
            dst[i] = 0;
            return ZPE_OK;
        }
        if (i + 1 >= cap)
            return ZPE_BAD_LAYOUT;
        dst[i++] = ch;
    }
    return ZPE_TRUNCATED;
}

int zpe_parse_imports(const uint8_t *image, uint32_t file_size,
                      struct zpe_import_dll *out, uint32_t out_cap,
                      uint32_t *out_count) {
    struct zpe_info info;
    uint32_t lfanew, opt_off, sect_off, nsec, hdr_size;
    uint32_t imp_rva, imp_size, imp_off, di;
    int rc;

    if (!image || !out_count || (out_cap && !out))
        return ZPE_BADARG;
    *out_count = 0;
    rc = zpe_validate(image, file_size, &info);
    if (rc != ZPE_OK)
        return rc;

    lfanew = rd32(image + 0x3c);
    opt_off = lfanew + 24;
    /* PE32+ data directories start at optional-header offset 112;
     * index 1 is the import table (offset 120).  Need both entries. */
    if (rd16(image + lfanew + 20) < 128)
        return ZPE_TRUNCATED;
    imp_rva = rd32(image + opt_off + 120);
    imp_size = rd32(image + opt_off + 124);
    if (!imp_rva)
        return ZPE_OK; /* no import directory: binds trivially */

    nsec = info.section_count;
    sect_off = opt_off + rd16(image + lfanew + 20);
    hdr_size = info.header_size;
    rc = rva_to_off(image, file_size, nsec, sect_off, hdr_size, imp_rva,
                    &imp_off);
    if (rc != ZPE_OK)
        return rc;

    for (di = 0;; ++di) {
        uint32_t doff, oft, fts, name_rva, si;
        struct zpe_import_dll *d;
        uint32_t thunk_rva, thunk_off;

        if (di >= out_cap)
            return ZPE_NOSPACE; /* more descriptors than storage */
        if (imp_size && (uint64_t)(di + 1) * 20 > imp_size)
            return ZPE_BAD_LAYOUT; /* table smaller than its entries */
        doff = imp_off + di * 20u;
        if ((uint64_t)doff + 20 > file_size)
            return ZPE_TRUNCATED;
        oft = rd32(image + doff);
        fts = rd32(image + doff + 16);
        name_rva = rd32(image + doff + 12);
        if (!oft && !fts && !name_rva &&
            rd32(image + doff + 4) == 0 && rd32(image + doff + 8) == 0)
            break; /* null descriptor terminates the table */

        d = &out[di];
        for (si = 0; si < sizeof(d->name); ++si)
            d->name[si] = 0;
        d->count = 0;
        {
            uint32_t noff;
            rc = rva_to_off(image, file_size, nsec, sect_off, hdr_size,
                            name_rva, &noff);
            if (rc != ZPE_OK)
                return rc;
            rc = read_cstr(image, file_size, noff, d->name,
                           ZPE_IMPORT_NAME);
            if (rc != ZPE_OK)
                return rc;
            if (!d->name[0])
                return ZPE_BAD_LAYOUT;
        }

        thunk_rva = oft ? oft : fts; /* OFT preferred, FT fallback */
        rc = rva_to_off(image, file_size, nsec, sect_off, hdr_size,
                        thunk_rva, &thunk_off);
        if (rc != ZPE_OK)
            return rc;
        for (si = 0;; ++si) {
            uint64_t val;
            struct zpe_import_sym *sym;
            if (si >= ZPE_MAX_IMPORT_SYMS)
                return ZPE_NOSPACE; /* thunk array overflows storage */
            if ((uint64_t)thunk_off + (uint64_t)si * 8 + 8 > file_size)
                return ZPE_TRUNCATED;
            val = rd64(image + thunk_off + si * 8u);
            if (!val)
                break;
            sym = &d->syms[si];
            sym->name[0] = 0;
            sym->ordinal = 0;
            sym->by_ordinal = 0;
            if (val & 0x8000000000000000ULL) {
                sym->by_ordinal = 1;
                sym->ordinal = (uint16_t)(val & 0xffffu);
            } else {
                uint32_t hnoff;
                rc = rva_to_off(image, file_size, nsec, sect_off,
                                hdr_size, (uint32_t)(val & 0x7fffffffu),
                                &hnoff);
                if (rc != ZPE_OK)
                    return rc;
                if ((uint64_t)hnoff + 2 > file_size)
                    return ZPE_TRUNCATED;
                rc = read_cstr(image, file_size, hnoff + 2, sym->name,
                               ZPE_IMPORT_SYM);
                if (rc != ZPE_OK)
                    return rc;
                if (!sym->name[0])
                    return ZPE_BAD_LAYOUT;
            }
            d->count = si + 1;
        }
    }
    *out_count = di;
    return ZPE_OK;
}

int zpe_bind_imports(const struct zpe_import_dll *imports, uint32_t count,
                     int (*resolve)(void *ctx, const char *dll_name),
                     void *ctx, struct zpe_import_report *report) {
    struct zpe_import_report rep;
    uint32_t i;

    if (!report || !resolve || (count && !imports))
        return ZPE_BADARG;
    rep.dlls = count;
    rep.dlls_loaded = 0;
    rep.symbols = 0;
    rep.symbols_bound = 0;
    rep.missing_dlls = 0;
    rep.first_missing = ZPE_NO_MISSING;
    for (i = 0; i < count; ++i) {
        rep.symbols += imports[i].count;
        if (resolve(ctx, imports[i].name)) {
            rep.dlls_loaded++;
            rep.symbols_bound += imports[i].count;
        } else {
            if (rep.first_missing == ZPE_NO_MISSING)
                rep.first_missing = i;
            rep.missing_dlls++;
        }
    }
    *report = rep;
    return rep.missing_dlls ? ZPE_NOTFOUND : ZPE_OK;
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
    case ZPE_NOSPACE: return "import table exceeds bounded storage";
    case ZPE_NOTFOUND: return "an imported DLL is missing";
    default: return "unknown";
    }
}
