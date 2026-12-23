/* PE header validator.  See pe.h. */
#include <zeroos/compat/pe.h>

static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}
static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t rd64(const uint8_t *p) {
    return (uint64_t)rd32(p)|((uint64_t)rd32(p+4U)<<32);
}
static void wr64(uint8_t *p, uint64_t value) {
    for (uint32_t i=0; i<8U; ++i)
        p[i]=(uint8_t)(value>>(i*8U));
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

int zpe_build_load_plan(const uint8_t *image, uint32_t file_size,
                        struct zpe_load_plan *out_plan) {
    struct zpe_info info;
    uint32_t pe_off, optional_off, section_off, optional_size;
    uint32_t index;
    int rc;

    if (!image || !out_plan)
        return ZPE_BADARG;
    rc=zpe_validate(image,file_size,&info);
    if (rc!=ZPE_OK)
        return rc;

    pe_off=rd32(image+0x3c);
    optional_off=pe_off+24U;
    optional_size=(uint32_t)image[pe_off+20U] |
                  ((uint32_t)image[pe_off+21U]<<8);
    section_off=optional_off+optional_size;

    /* Validation succeeded and no later operation can fail; only now mutate
     * caller output so malformed input leaves the previous plan untouched. */
    for (index=0; index<sizeof(*out_plan); ++index)
        ((uint8_t *)out_plan)[index]=0;
    out_plan->preferred_image_base=(uint64_t)rd32(image+optional_off+24U) |
        ((uint64_t)rd32(image+optional_off+28U)<<32);
    out_plan->image_size=info.image_size;
    out_plan->header_size=info.header_size;
    out_plan->entry_rva=info.entry_rva;
    out_plan->section_count=info.section_count;

    for (index=0; index<info.section_count; ++index) {
        const uint8_t *section=image+section_off+(uint64_t)index*40ULL;
        struct zpe_section_plan *plan=&out_plan->sections[index];
        uint32_t virtual_size=rd32(section+8U);
        uint32_t raw_size=rd32(section+16U);
        plan->virtual_size=virtual_size;
        plan->virtual_address=rd32(section+12U);
        plan->raw_size=raw_size;
        plan->raw_offset=rd32(section+20U);
        plan->mapped_size=virtual_size>raw_size ? virtual_size : raw_size;
        plan->zero_fill_size=plan->mapped_size>raw_size ?
                             plan->mapped_size-raw_size : 0;
        plan->characteristics=rd32(section+36U);
    }
    return ZPE_OK;
}

static int pe_rva_span(const uint8_t *file, uint32_t file_size,
                       const struct zpe_load_plan *plan, uint32_t rva,
                       uint32_t length, uint32_t *file_offset,
                       uint32_t *available) {
    (void)file;
    if (rva<plan->header_size) {
        uint32_t remaining=plan->header_size-rva;
        if (length>remaining || rva>file_size || length>file_size-rva)
            return 0;
        *file_offset=rva;
        *available=remaining;
        return 1;
    }
    for (uint32_t i=0; i<plan->section_count; ++i) {
        const struct zpe_section_plan *section=&plan->sections[i];
        uint64_t end=(uint64_t)rva+length;
        uint64_t section_end=(uint64_t)section->virtual_address+
                             section->raw_size;
        if (rva<section->virtual_address || end>section_end)
            continue;
        {
            uint32_t delta=rva-section->virtual_address;
            uint64_t offset=(uint64_t)section->raw_offset+delta;
            uint32_t remain=section->raw_size-delta;
            if (offset>file_size || length>file_size-offset)
                return 0;
            *file_offset=(uint32_t)offset;
            *available=remain;
            return 1;
        }
    }
    return 0;
}

static int pe_rva_string(const uint8_t *file, uint32_t file_size,
                         const struct zpe_load_plan *plan, uint32_t rva) {
    uint32_t offset, available;
    if (!pe_rva_span(file,file_size,plan,rva,1U,&offset,&available))
        return 0;
    for (uint32_t i=0; i<available; ++i)
        if (file[offset+i]==0U)
            return i!=0U;
    return 0;
}

static int pe_parse_imports(const uint8_t *file, uint32_t file_size,
                            const struct zpe_load_plan *plan,
                            struct zpe_import_record *records,
                            uint32_t record_capacity, uint32_t *count_out) {
    uint32_t pe_off=rd32(file+0x3cU);
    uint32_t optional_off=pe_off+24U;
    uint32_t optional_size=rd16(file+pe_off+20U);
    uint32_t directory_count, import_rva, import_size;
    uint32_t count=0;
    uint32_t module_count=0;
    uint32_t terminated=0;
    if (optional_size<112U)
        return ZPE_BAD_LAYOUT;
    directory_count=rd32(file+optional_off+108U);
    if (directory_count>(optional_size-112U)/8U)
        return ZPE_BAD_LAYOUT;
    if (directory_count<=1U) {
        *count_out=0;
        return ZPE_OK;
    }
    import_rva=rd32(file+optional_off+120U);
    import_size=rd32(file+optional_off+124U);
    if (import_rva==0U && import_size==0U) {
        *count_out=0;
        return ZPE_OK;
    }
    if (import_rva==0U || import_size==0U || import_size%20U!=0U ||
        (uint64_t)import_rva+import_size>plan->image_size)
        return ZPE_BAD_LAYOUT;
    for (uint32_t desc_off=0; desc_off<import_size; desc_off+=20U) {
        uint32_t descriptor_file;
        uint32_t available;
        const uint8_t *descriptor;
        uint32_t original_thunk, name_rva, first_thunk;
        uint32_t lookup_rva;
        if (!pe_rva_span(file,file_size,plan,import_rva+desc_off,20U,
                         &descriptor_file,&available))
            return ZPE_BAD_LAYOUT;
        descriptor=file+descriptor_file;
        original_thunk=rd32(descriptor);
        name_rva=rd32(descriptor+12U);
        first_thunk=rd32(descriptor+16U);
        if (rd32(descriptor)==0U && rd32(descriptor+4U)==0U &&
            rd32(descriptor+8U)==0U && name_rva==0U && first_thunk==0U) {
            terminated=1;
            break;
        }
        if (name_rva==0U || first_thunk==0U ||
            !pe_rva_string(file,file_size,plan,name_rva))
            return ZPE_BAD_LAYOUT;
        if (++module_count>ZPE_MAX_IMPORT_MODULES)
            return ZPE_TOO_MANY_IMPORTS;
        lookup_rva=original_thunk ? original_thunk : first_thunk;
        if (lookup_rva==0U)
            return ZPE_BAD_LAYOUT;
        {
            uint32_t thunk_terminated=0;
            for (uint32_t index=0; index<ZPE_MAX_IMPORT_RECORDS; ++index) {
                uint64_t thunk_rva64=(uint64_t)lookup_rva+
                                     (uint64_t)index*8ULL;
                uint32_t thunk_file, thunk_available;
                uint64_t thunk;
                struct zpe_import_record record;
                uint64_t iat_rva64=(uint64_t)first_thunk+
                                   (uint64_t)index*8ULL;
                if (thunk_rva64>0xffffffffULL || iat_rva64>0xffffffffULL ||
                    iat_rva64+8ULL>plan->image_size ||
                    !pe_rva_span(file,file_size,plan,(uint32_t)thunk_rva64,
                                 8U,&thunk_file,&thunk_available))
                    return ZPE_BAD_LAYOUT;
                thunk=rd64(file+thunk_file);
                if (thunk==0U) {
                    thunk_terminated=1;
                    break;
                }
                record.module_name_rva=name_rva;
                record.name_rva=0;
                record.iat_slot_rva=(uint32_t)iat_rva64;
                record.ordinal=0;
                record.by_ordinal=0;
                record.reserved=0;
                if (thunk&0x8000000000000000ULL) {
                    if (thunk&0x7fffffffffff0000ULL)
                        return ZPE_BAD_LAYOUT;
                    record.by_ordinal=1;
                    record.ordinal=(uint16_t)thunk;
                } else {
                    uint32_t hint_name_rva;
                    uint32_t hint_file, hint_available;
                    if (thunk>0xffffffffULL-2ULL)
                        return ZPE_BAD_LAYOUT;
                    hint_name_rva=(uint32_t)thunk;
                    if (!pe_rva_span(file,file_size,plan,hint_name_rva,2U,
                                     &hint_file,&hint_available) ||
                        !pe_rva_string(file,file_size,plan,hint_name_rva+2U))
                        return ZPE_BAD_LAYOUT;
                    record.name_rva=hint_name_rva;
                }
                if (count>=ZPE_MAX_IMPORT_RECORDS)
                    return ZPE_TOO_MANY_IMPORTS;
                if (records) {
                    if (count>=record_capacity)
                        return ZPE_IMPORT_WORKSPACE;
                    records[count]=record;
                }
                ++count;
            }
            if (!thunk_terminated)
                return ZPE_TOO_MANY_IMPORTS;
        }
    }
    if (!terminated)
        return ZPE_BAD_LAYOUT;
    *count_out=count;
    return ZPE_OK;
}

int zpe_inspect_imports(const uint8_t *file, uint32_t file_size,
                        struct zpe_import_record *records,
                        uint32_t record_capacity, uint32_t *out_count) {
    struct zpe_load_plan plan;
    uint32_t count=0;
    int rc;
    if (!file || !out_count)
        return ZPE_BADARG;
    rc=zpe_build_load_plan(file,file_size,&plan);
    if (rc!=ZPE_OK)
        return rc;
    rc=pe_parse_imports(file,file_size,&plan,0,0,&count);
    if (rc!=ZPE_OK)
        return rc;
    if (count>record_capacity || (count!=0U && !records))
        return ZPE_IMPORT_WORKSPACE;
    if (count!=0U) {
        uint32_t filled=0;
        rc=pe_parse_imports(file,file_size,&plan,records,record_capacity,
                            &filled);
        if (rc!=ZPE_OK || filled!=count)
            return rc==ZPE_OK ? ZPE_BAD_LAYOUT : rc;
    }
    *out_count=count;
    return ZPE_OK;
}

static int mapped_name_length(const uint8_t *image, uint32_t image_size,
                              uint32_t rva, uint32_t limit,
                              uint32_t *length_out) {
    uint32_t available, max_length;
    if (rva>=image_size)
        return 0;
    available=image_size-rva;
    max_length=available<limit ? available : limit;
    for (uint32_t i=0; i<max_length; ++i) {
        if (image[rva+i]==0U) {
            *length_out=i;
            return i!=0U;
        }
    }
    return 0;
}

static int export_name_equal(const uint8_t *image, uint32_t image_size,
                             uint32_t rva, const char *name,
                             uint32_t name_length) {
    uint32_t export_length;
    if (!mapped_name_length(image,image_size,rva,
                            ZPE_MAX_EXPORT_NAME_BYTES+1U,&export_length) ||
        export_length!=name_length)
        return 0;
    for (uint32_t i=0; i<name_length; ++i)
        if (image[rva+i]!=(uint8_t)name[i])
            return 0;
    return 1;
}

int zpe_resolve_export(const uint8_t *image, uint32_t mapped_size,
                       const char *name, uint32_t name_length,
                       uint16_t ordinal, int by_ordinal,
                       uint32_t *out_rva) {
    uint32_t pe_off, optional_off, optional_size, image_size;
    uint32_t directory_count, export_rva, export_size, export_end;
    uint32_t function_count, name_count, ordinal_base;
    uint32_t functions_rva, names_rva, ordinals_rva;
    uint32_t function_index=0xffffffffU;
    uint32_t function_rva;
    const uint8_t *directory;
    if (!image || !out_rva || (by_ordinal!=0 && by_ordinal!=1) ||
        (!by_ordinal && (!name || name_length==0U ||
                         name_length>ZPE_MAX_EXPORT_NAME_BYTES)))
        return ZPE_BADARG;
    if (mapped_size<64U || image[0]!='M' || image[1]!='Z')
        return ZPE_BAD_LAYOUT;
    pe_off=rd32(image+0x3cU);
    if ((uint64_t)pe_off+24ULL>mapped_size || image[pe_off]!='P' ||
        image[pe_off+1U]!='E' || image[pe_off+2U]!=0U ||
        image[pe_off+3U]!=0U || rd16(image+pe_off+4U)!=0x8664U)
        return ZPE_BAD_LAYOUT;
    optional_size=rd16(image+pe_off+20U);
    optional_off=pe_off+24U;
    if ((uint64_t)optional_off+optional_size>mapped_size ||
        optional_size<112U || rd16(image+optional_off)!=0x20bU)
        return ZPE_BAD_LAYOUT;
    image_size=rd32(image+optional_off+56U);
    if (image_size>mapped_size || image_size==0U)
        return ZPE_BAD_LAYOUT;
    directory_count=rd32(image+optional_off+108U);
    if (directory_count>(optional_size-112U)/8U)
        return ZPE_BAD_LAYOUT;
    if (directory_count==0U)
        return ZPE_EXPORT_NOT_FOUND;
    export_rva=rd32(image+optional_off+112U);
    export_size=rd32(image+optional_off+116U);
    if (export_rva==0U && export_size==0U)
        return ZPE_EXPORT_NOT_FOUND;
    if (export_rva==0U || export_size<40U ||
        (uint64_t)export_rva+export_size>image_size)
        return ZPE_BAD_LAYOUT;
    export_end=export_rva+export_size;
    directory=image+export_rva;
    ordinal_base=rd32(directory+16U);
    function_count=rd32(directory+20U);
    name_count=rd32(directory+24U);
    functions_rva=rd32(directory+28U);
    names_rva=rd32(directory+32U);
    ordinals_rva=rd32(directory+36U);
    if (function_count==0U || function_count>ZPE_MAX_EXPORTS ||
        name_count>ZPE_MAX_EXPORTS || functions_rva==0U ||
        (function_count!=0U &&
         (uint64_t)functions_rva+(uint64_t)function_count*4ULL>image_size) ||
        (name_count!=0U && (names_rva==0U || ordinals_rva==0U ||
         (uint64_t)names_rva+(uint64_t)name_count*4ULL>image_size ||
         (uint64_t)ordinals_rva+(uint64_t)name_count*2ULL>image_size)))
        return ZPE_BAD_LAYOUT;
    for (uint32_t i=0; i<function_count; ++i) {
        uint32_t rva=rd32(image+functions_rva+i*4U);
        if (rva!=0U && rva>=image_size)
            return ZPE_BAD_LAYOUT;
        if (by_ordinal && ordinal>=ordinal_base &&
            (uint32_t)ordinal-ordinal_base==i)
            function_index=i;
    }
    for (uint32_t i=0; i<name_count; ++i) {
        uint32_t name_rva=rd32(image+names_rva+i*4U);
        uint16_t ordinal_index=rd16(image+ordinals_rva+i*2U);
        uint32_t length;
        if (ordinal_index>=function_count ||
            !mapped_name_length(image,image_size,name_rva,
                                ZPE_MAX_EXPORT_NAME_BYTES+1U,&length))
            return ZPE_BAD_LAYOUT;
        if (!by_ordinal && export_name_equal(image,image_size,name_rva,name,
                                             name_length))
            function_index=ordinal_index;
    }
    if (function_index==0xffffffffU)
        return ZPE_EXPORT_NOT_FOUND;
    function_rva=rd32(image+functions_rva+function_index*4U);
    if (function_rva==0U)
        return ZPE_EXPORT_NOT_FOUND;
    if (function_rva>=export_rva && function_rva<export_end) {
        uint32_t forwarder_length;
        if (!mapped_name_length(image,export_end,function_rva,
                                export_end-function_rva,&forwarder_length))
            return ZPE_BAD_LAYOUT;
        return ZPE_FORWARDER_UNSUPPORTED;
    }
    *out_rva=function_rva;
    return ZPE_OK;
}

static uint8_t ascii_fold(uint8_t c) {
    return c>='A' && c<='Z' ? (uint8_t)(c+('a'-'A')) : c;
}

static uint32_t cstr_length_bounded(const char *text, uint32_t limit) {
    uint32_t length=0;
    if (!text)
        return 0;
    while (length<limit && text[length])
        ++length;
    return length<limit ? length : 0;
}

static int dll_name_equal(const uint8_t *image, uint32_t rva,
                          uint32_t length, const char *name,
                          uint32_t name_length) {
    if (length!=name_length)
        return 0;
    for (uint32_t i=0; i<length; ++i)
        if (ascii_fold(image[rva+i])!=ascii_fold((uint8_t)name[i]))
            return 0;
    return 1;
}

static int pe_mapped_image_info(const uint8_t *image, uint32_t mapped_size,
                                uint32_t *image_size_out,
                                uint32_t *import_rva_out,
                                uint32_t *import_size_out) {
    uint32_t pe_off, optional_off, optional_size, image_size, dirs;
    if (mapped_size<64U || image[0]!='M' || image[1]!='Z')
        return ZPE_BAD_LAYOUT;
    pe_off=rd32(image+0x3cU);
    if ((uint64_t)pe_off+24ULL>mapped_size || image[pe_off]!='P' ||
        image[pe_off+1U]!='E' || image[pe_off+2U]!=0U ||
        image[pe_off+3U]!=0U || rd16(image+pe_off+4U)!=0x8664U)
        return ZPE_BAD_LAYOUT;
    optional_size=rd16(image+pe_off+20U);
    optional_off=pe_off+24U;
    if ((uint64_t)optional_off+optional_size>mapped_size ||
        optional_size<112U || rd16(image+optional_off)!=0x20bU)
        return ZPE_BAD_LAYOUT;
    image_size=rd32(image+optional_off+56U);
    if (image_size==0U || image_size>mapped_size)
        return ZPE_BAD_LAYOUT;
    dirs=rd32(image+optional_off+108U);
    if (dirs>(optional_size-112U)/8U)
        return ZPE_BAD_LAYOUT;
    *image_size_out=image_size;
    *import_rva_out=0;
    *import_size_out=0;
    if (dirs>1U) {
        *import_rva_out=rd32(image+optional_off+120U);
        *import_size_out=rd32(image+optional_off+124U);
    }
    return ZPE_OK;
}

static int ranges_overlap(const void *left, uint64_t left_size,
                          const void *right, uint64_t right_size) {
    uintptr_t a=(uintptr_t)left;
    uintptr_t b=(uintptr_t)right;
    if (left_size>UINTPTR_MAX-a || right_size>UINTPTR_MAX-b)
        return 1;
    return a<b+right_size && b<a+left_size;
}

int zpe_bind_mapped_imports(uint8_t *main_image, uint32_t mapped_size,
                            const struct zpe_loaded_module *modules,
                            uint32_t module_count,
                            struct zpe_iat_patch *scratch,
                            uint32_t scratch_capacity,
                            uint32_t *out_patch_count) {
    uint32_t module_name_lengths[ZPE_MAX_IMPORT_MODULES];
    uint32_t image_size, import_rva, import_size, patch_count=0;
    uint32_t terminated=0;
    int rc;
    if (!main_image || !out_patch_count ||
        (module_count!=0U && !modules))
        return ZPE_BADARG;
    if (module_count>ZPE_MAX_IMPORT_MODULES)
        return ZPE_TOO_MANY_IMPORTS;
    for (uint32_t i=0; i<module_count; ++i) {
        module_name_lengths[i]=cstr_length_bounded(modules[i].name,261U);
        if (!modules[i].name || module_name_lengths[i]==0U ||
            !modules[i].image || modules[i].image_size==0U ||
            modules[i].load_base==0U ||
            modules[i].image_size>ZPE_MAX_MAPPED_IMAGE_BYTES ||
            modules[i].load_base>UINT64_MAX-modules[i].image_size)
            return ZPE_BADARG;
        for (uint32_t j=0; j<i; ++j) {
            if (module_name_lengths[i]==module_name_lengths[j]) {
                uint32_t equal=1;
                for (uint32_t k=0; k<module_name_lengths[i]; ++k)
                    if (ascii_fold((uint8_t)modules[i].name[k])!=
                        ascii_fold((uint8_t)modules[j].name[k])) {
                        equal=0;
                        break;
                    }
                if (equal)
                    return ZPE_BADARG;
            }
        }
    }
    if (scratch && scratch_capacity!=0U) {
        uint32_t usable=scratch_capacity<ZPE_MAX_IMPORT_RECORDS ?
                        scratch_capacity : ZPE_MAX_IMPORT_RECORDS;
        uint64_t scratch_bytes=(uint64_t)usable*sizeof(*scratch);
        if (ranges_overlap(scratch,scratch_bytes,main_image,mapped_size) ||
            (module_count!=0U &&
             ranges_overlap(scratch,scratch_bytes,modules,
                            (uint64_t)module_count*sizeof(*modules))))
            return ZPE_BADARG;
        for (uint32_t i=0; i<module_count; ++i)
            if (ranges_overlap(scratch,scratch_bytes,modules[i].image,
                               modules[i].image_size) ||
                ranges_overlap(scratch,scratch_bytes,modules[i].name,
                               module_name_lengths[i]+1U))
                return ZPE_BADARG;
    }
    rc=pe_mapped_image_info(main_image,mapped_size,&image_size,&import_rva,
                            &import_size);
    if (rc!=ZPE_OK)
        return rc;
    if (import_rva==0U && import_size==0U) {
        *out_patch_count=0U;
        return ZPE_OK;
    }
    if (import_rva==0U || import_size==0U || import_size%20U!=0U ||
        (uint64_t)import_rva+import_size>image_size)
        return ZPE_BAD_LAYOUT;
    for (uint32_t desc_off=0; desc_off<import_size; desc_off+=20U) {
        const uint8_t *desc=main_image+import_rva+desc_off;
        uint32_t oft=rd32(desc);
        uint32_t dll_rva=rd32(desc+12U);
        uint32_t first_thunk=rd32(desc+16U);
        uint32_t dll_length, module_index=module_count;
        uint32_t lookup;
        if (rd32(desc)==0U && rd32(desc+4U)==0U && rd32(desc+8U)==0U &&
            dll_rva==0U && first_thunk==0U) {
            terminated=1U;
            break;
        }
        if (dll_rva==0U || first_thunk==0U ||
            !mapped_name_length(main_image,image_size,dll_rva,261U,
                                &dll_length))
            return ZPE_BAD_LAYOUT;
        for (uint32_t i=0; i<module_count; ++i)
            if (dll_name_equal(main_image,dll_rva,dll_length,modules[i].name,
                               module_name_lengths[i])) {
                module_index=i;
                break;
            }
        if (module_index==module_count)
            return ZPE_IMPORT_DLL_MISSING;
        lookup=oft ? oft : first_thunk;
        for (uint32_t index=0; index<ZPE_MAX_IMPORT_RECORDS; ++index) {
            uint64_t lookup_rva64=(uint64_t)lookup+(uint64_t)index*8ULL;
            uint64_t iat_rva64=(uint64_t)first_thunk+(uint64_t)index*8ULL;
            uint64_t thunk;
            uint32_t export_rva;
            uint64_t target;
            int by_ordinal;
            uint16_t ordinal=0;
            const char *symbol_name=0;
            uint32_t symbol_name_length=0;
            if (lookup_rva64+8ULL>image_size || iat_rva64+8ULL>image_size ||
                lookup_rva64>0xffffffffULL || iat_rva64>0xffffffffULL ||
                (iat_rva64<(uint64_t)import_rva+import_size &&
                 import_rva<iat_rva64+8ULL))
                return ZPE_BAD_LAYOUT;
            thunk=rd64(main_image+(uint32_t)lookup_rva64);
            if (thunk==0U) {
                if (index==0U)
                    return ZPE_BAD_LAYOUT;
                break;
            }
            by_ordinal=(thunk&0x8000000000000000ULL)!=0U;
            if (by_ordinal) {
                if (thunk&0x7fffffffffff0000ULL)
                    return ZPE_BAD_LAYOUT;
                ordinal=(uint16_t)thunk;
                rc=zpe_resolve_export(modules[module_index].image,
                                      modules[module_index].image_size,
                                      0,0,ordinal,1,&export_rva);
            } else {
                uint32_t hint_rva, name_length;
                if (thunk>0xffffffffULL-2ULL)
                    return ZPE_BAD_LAYOUT;
                hint_rva=(uint32_t)thunk;
                if ((uint64_t)hint_rva+2ULL>=image_size ||
                    !mapped_name_length(main_image,image_size,hint_rva+2U,
                                        ZPE_MAX_EXPORT_NAME_BYTES+1U,
                                        &name_length))
                    return ZPE_BAD_LAYOUT;
                symbol_name=(const char *)(main_image+hint_rva+2U);
                symbol_name_length=name_length;
                rc=zpe_resolve_export(modules[module_index].image,
                                      modules[module_index].image_size,
                                      symbol_name,symbol_name_length,0,0,
                                      &export_rva);
            }
            if (rc!=ZPE_OK)
                return rc;
            if (modules[module_index].load_base>UINT64_MAX-export_rva)
                return ZPE_BAD_LAYOUT;
            target=modules[module_index].load_base+export_rva;
            if (patch_count>=ZPE_MAX_IMPORT_RECORDS)
                return ZPE_TOO_MANY_IMPORTS;
            if (patch_count>=scratch_capacity || !scratch)
                return ZPE_IMPORT_WORKSPACE;
            scratch[patch_count].iat_slot_rva=(uint32_t)iat_rva64;
            scratch[patch_count].target_address=target;
            ++patch_count;
            if (index+1U==ZPE_MAX_IMPORT_RECORDS)
                return ZPE_TOO_MANY_IMPORTS;
        }
    }
    if (!terminated)
        return ZPE_BAD_LAYOUT;
    for (uint32_t i=0; i<patch_count; ++i) {
        uint64_t slot_a=scratch[i].iat_slot_rva;
        for (uint32_t j=0; j<i; ++j) {
            uint64_t slot_b=scratch[j].iat_slot_rva;
            if (slot_a<slot_b+8ULL && slot_b<slot_a+8ULL)
                return ZPE_BAD_LAYOUT;
        }
    }
    for (uint32_t i=0; i<patch_count; ++i) {
        uint32_t slot=scratch[i].iat_slot_rva;
        for (uint32_t byte=0; byte<8U; ++byte)
            main_image[slot+byte]=(uint8_t)(scratch[i].target_address>>
                                            (byte*8U));
    }
    *out_patch_count=patch_count;
    return ZPE_OK;
}

int zpe_map_image(const uint8_t *file, uint32_t file_size,
                  uint8_t *mapped_image, uint32_t mapped_capacity) {
    struct zpe_load_plan plan;
    uintptr_t file_address, mapped_address;
    int rc;
    if (!file || !mapped_image)
        return ZPE_BADARG;
    rc=zpe_build_load_plan(file,file_size,&plan);
    if (rc!=ZPE_OK)
        return rc;
    if (plan.image_size>ZPE_MAX_MAPPED_IMAGE_BYTES)
        return ZPE_IMAGE_TOO_LARGE;
    if (mapped_capacity<plan.image_size)
        return ZPE_BAD_LAYOUT;
    file_address=(uintptr_t)file;
    mapped_address=(uintptr_t)mapped_image;
    if (file_address>UINTPTR_MAX-file_size ||
        mapped_address>UINTPTR_MAX-plan.image_size ||
        (file_address<mapped_address+plan.image_size &&
         mapped_address<file_address+file_size))
        return ZPE_BADARG;

    for (uint32_t i=0; i<plan.image_size; ++i)
        mapped_image[i]=0;
    for (uint32_t i=0; i<plan.header_size; ++i)
        mapped_image[i]=file[i];
    for (uint32_t i=0; i<plan.section_count; ++i) {
        const struct zpe_section_plan *section=&plan.sections[i];
        for (uint32_t j=0; j<section->raw_size; ++j)
            mapped_image[section->virtual_address+j]=
                file[section->raw_offset+j];
    }
    return ZPE_OK;
}

static int reloc_walk(uint8_t *mapped_image, uint32_t mapped_size,
                      uint32_t reloc_rva, uint32_t reloc_size,
                      uint64_t delta, int apply) {
    uint32_t cursor=0;
    if (!mapped_image || reloc_size==0 || reloc_rva>mapped_size ||
        reloc_size>mapped_size-reloc_rva)
        return ZPE_BAD_LAYOUT;
    while (cursor<reloc_size) {
        uint32_t page_rva, block_size;
        uint32_t entry_count;
        const uint8_t *block;
        if (reloc_size-cursor<8U)
            return ZPE_BAD_LAYOUT;
        block=mapped_image+reloc_rva+cursor;
        page_rva=rd32(block);
        block_size=rd32(block+4U);
        if ((page_rva&0xfffU)!=0 || block_size<8U || (block_size&1U)!=0 ||
            block_size>reloc_size-cursor)
            return ZPE_BAD_LAYOUT;
        entry_count=(block_size-8U)/2U;
        for (uint32_t i=0; i<entry_count; ++i) {
            uint16_t item=(uint16_t)(block[8U+i*2U]|
                            ((uint16_t)block[9U+i*2U]<<8));
            uint16_t type=(uint16_t)(item>>12);
            uint64_t target64=(uint64_t)page_rva+(uint32_t)(item&0x0fffU);
            uint32_t target_rva;
            uint64_t reloc_end=(uint64_t)reloc_rva+reloc_size;
            if (type==0U) /* IMAGE_REL_BASED_ABSOLUTE padding */
                continue;
            if (type!=10U) /* IMAGE_REL_BASED_DIR64 */
                return ZPE_UNSUPPORTED_RELOC;
            if (target64>0xffffffffULL || target64+8ULL>mapped_size ||
                (target64<reloc_end && reloc_rva<target64+8ULL))
                return ZPE_BAD_LAYOUT;
            target_rva=(uint32_t)target64;
            if (apply)
                wr64(mapped_image+target_rva,
                     rd64(mapped_image+target_rva)+delta);
        }
        cursor+=block_size;
    }
    return cursor==reloc_size ? ZPE_OK : ZPE_BAD_LAYOUT;
}

int zpe_apply_dir64_relocations(uint8_t *mapped_image,
                                uint32_t mapped_size,
                                uint32_t reloc_rva,
                                uint32_t reloc_size,
                                uint64_t preferred_base,
                                uint64_t actual_base) {
    uint64_t delta=actual_base-preferred_base;
    int rc;
    if (!mapped_image)
        return ZPE_BADARG;
    if (reloc_size==0)
        return actual_base==preferred_base ? ZPE_OK : ZPE_BAD_LAYOUT;
    rc=reloc_walk(mapped_image,mapped_size,reloc_rva,reloc_size,delta,0);
    if (rc!=ZPE_OK)
        return rc;
    return reloc_walk(mapped_image,mapped_size,reloc_rva,reloc_size,delta,1);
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
    case ZPE_UNSUPPORTED_RELOC: return "unsupported PE relocation type";
    case ZPE_IMAGE_TOO_LARGE: return "PE image exceeds loader policy limit";
    case ZPE_TOO_MANY_IMPORTS: return "PE import limit exceeded";
    case ZPE_IMPORT_WORKSPACE: return "PE import workspace too small";
    case ZPE_EXPORT_NOT_FOUND: return "PE export not found";
    case ZPE_FORWARDER_UNSUPPORTED: return "forwarded PE export unsupported";
    case ZPE_IMPORT_DLL_MISSING: return "required PE import DLL not loaded";
    default: return "unknown";
    }
}
