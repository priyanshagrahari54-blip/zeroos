#include "elf_dynamic.h"
#include "syscall.h"

/* Little-endian scalar readers: the image buffer is a byte array with no
 * alignment guarantee, and this module must compile unchanged into the
 * host tests. */

static uint64_t dyn_read_u64(const uint8_t *bytes) {
    uint64_t value=0;
    for (uint32_t i=0; i<8; ++i)
        value|=(uint64_t)bytes[i]<<(i*8U);
    return value;
}

static int64_t dyn_read_i64(const uint8_t *bytes) {
    return (int64_t)dyn_read_u64(bytes);
}

struct dyn_image {
    const uint8_t *bytes;
    uint64_t size;
    uint64_t phoff;
    uint32_t phnum;
    uint16_t type;
};

static int dyn_image_init(const void *image, uint64_t image_size,
                          struct dyn_image *out) {
    const struct zeroos_elf64_ehdr *header;
    if (!image || !out || image_size<sizeof(*header))
        return -ZEROOS_EINVAL;
    header=(const struct zeroos_elf64_ehdr *)image;
    if (header->ident[0]!=0x7f || header->ident[1]!='E' ||
        header->ident[2]!='L' || header->ident[3]!='F' ||
        header->ident[4]!=2 || header->ident[5]!=1 || header->ident[6]!=1 ||
        (header->type!=ZEROOS_ELF_ET_EXEC &&
         header->type!=ZEROOS_ELF_ET_DYN) ||
        header->machine!=ZEROOS_ELF_EM_X86_64 || header->version!=1U ||
        header->ehsize!=sizeof(*header) ||
        header->phentsize!=sizeof(struct zeroos_elf64_phdr) ||
        header->phnum==0 || header->phnum>ZEROOS_ELF_MAX_PROGRAM_HEADERS)
        return -ZEROOS_EINVAL;
    if (header->phoff>image_size ||
        (uint64_t)header->phnum*header->phentsize>
            image_size-header->phoff)
        return -ZEROOS_EINVAL;
    out->bytes=(const uint8_t *)image;
    out->size=image_size;
    out->phoff=header->phoff;
    out->phnum=header->phnum;
    out->type=header->type;
    return 0;
}

static int dyn_phdr(const struct dyn_image *image, uint32_t index,
                    struct zeroos_elf64_phdr *out) {
    uint64_t offset;
    if (!image || !out || index>=image->phnum)
        return -ZEROOS_EINVAL;
    offset=image->phoff+(uint64_t)index*
        (uint64_t)sizeof(struct zeroos_elf64_phdr);
    if (offset>image->size ||
        sizeof(struct zeroos_elf64_phdr)>image->size-offset)
        return -ZEROOS_EINVAL;
    *out=*(const struct zeroos_elf64_phdr *)(const void *)
        (image->bytes+offset);
    return 0;
}

/* Map a link-time virtual address plus `need` bytes to a file offset,
 * requiring the whole span to be file-backed inside one PT_LOAD. */
static int dyn_vaddr_file(const struct dyn_image *image, uint64_t vaddr,
                          uint64_t need, uint64_t *offset_out) {
    if (!image || !offset_out || need==0)
        return -ZEROOS_EINVAL;
    for (uint32_t i=0; i<image->phnum; ++i) {
        struct zeroos_elf64_phdr program;
        uint64_t delta;
        uint64_t file_offset;
        if (dyn_phdr(image,i,&program)!=0)
            return -ZEROOS_EINVAL;
        if (program.type!=ZEROOS_ELF_PT_LOAD || vaddr<program.virtual_address)
            continue;
        delta=vaddr-program.virtual_address;
        if (delta>program.file_size || need>program.file_size-delta)
            continue;
        if (program.offset>~0ULL-delta)
            continue;
        file_offset=program.offset+delta;
        if (file_offset>image->size || need>image->size-file_offset)
            continue;
        *offset_out=file_offset;
        return 0;
    }
    return -ZEROOS_EINVAL;
}

/* Copy the NUL-terminated string at strtab+index into out. */
static int dyn_string(const struct dyn_image *image, uint64_t strtab,
                      uint64_t strsz, uint64_t index, char *out,
                      uint64_t capacity) {
    uint64_t strtab_offset;
    uint64_t cursor;
    if (!out || capacity<2 || index>=strsz ||
        dyn_vaddr_file(image,strtab,strsz,&strtab_offset)!=0)
        return -ZEROOS_EINVAL;
    cursor=index;
    while (cursor<strsz) {
        uint8_t byte=image->bytes[strtab_offset+cursor];
        if (byte==0) {
            if (cursor-index>=capacity)
                return -ZEROOS_EINVAL;
            for (uint64_t i=0; i<=cursor-index; ++i)
                out[i]=(char)image->bytes[strtab_offset+index+i];
            return 0;
        }
        if (byte<0x20U || byte==0x7fU)
            return -ZEROOS_EINVAL;
        ++cursor;
    }
    return -ZEROOS_EINVAL; /* no NUL inside DT_STRSZ */
}

static int dyn_string_equal(const char *left, const char *right) {
    uint64_t i=0;
    for (;;) {
        if (left[i]!=right[i])
            return 0;
        if (left[i]==0)
            return 1;
        ++i;
    }
}

static int dyn_type_allowed(uint32_t type, uint32_t policy) {
    if (policy==ZEROOS_DYN_POLICY_INTERPRETER)
        return type==ZEROOS_R_X86_64_NONE ||
               type==ZEROOS_R_X86_64_RELATIVE;
    switch (type) {
    case ZEROOS_R_X86_64_NONE:
    case ZEROOS_R_X86_64_64:
    case ZEROOS_R_X86_64_COPY:
    case ZEROOS_R_X86_64_GLOB_DAT:
    case ZEROOS_R_X86_64_JUMP_SLOT:
    case ZEROOS_R_X86_64_RELATIVE:
    case ZEROOS_R_X86_64_32:
    case ZEROOS_R_X86_64_32S:
    case ZEROOS_R_X86_64_DTPMOD64:
    case ZEROOS_R_X86_64_DTPOFF64:
    case ZEROOS_R_X86_64_TPOFF64:
    case ZEROOS_R_X86_64_TLSDESC:
    case ZEROOS_R_X86_64_IRELATIVE:
        return 1;
    default:
        return 0;
    }
}

/* Validate every relocation type in [rela_vaddr, +rela_size) against the
 * policy.  When symbol_reloc is non-null it is raised if a symbol-bearing
 * type (anything but NONE/RELATIVE) appears, so the caller can require the
 * lookup substrate up front. */
static int dyn_walk_reloc_types(const struct dyn_image *image,
                                uint64_t rela_vaddr, uint64_t rela_size,
                                uint32_t policy, uint32_t *symbol_reloc) {
    uint64_t offset;
    uint64_t count=rela_size/sizeof(struct zeroos_elf64_rela);
    if (rela_size==0)
        return 0;
    if (dyn_vaddr_file(image,rela_vaddr,rela_size,&offset)!=0)
        return -ZEROOS_EINVAL;
    for (uint64_t i=0; i<count; ++i) {
        const uint8_t *entry=image->bytes+offset+
            i*sizeof(struct zeroos_elf64_rela);
        uint32_t type=(uint32_t)(dyn_read_u64(entry+8)&0xffffffffULL);
        if (!dyn_type_allowed(type,policy))
            return -ZEROOS_EINVAL;
        if (symbol_reloc &&
            type!=ZEROOS_R_X86_64_NONE &&
            type!=ZEROOS_R_X86_64_RELATIVE &&
            type!=ZEROOS_R_X86_64_IRELATIVE)
            *symbol_reloc=1;
    }
    return 0;
}

int elf_dynamic_interp_path(const void *image, uint64_t image_size,
                            char *path_out, uint64_t path_capacity) {
    struct dyn_image parsed;
    uint32_t interp_count=0;
    uint64_t payload_offset=0;
    uint64_t payload_size=0;

    if (!path_out || path_capacity<2)
        return -ZEROOS_EINVAL;
    if (dyn_image_init(image,image_size,&parsed)!=0)
        return -ZEROOS_EINVAL;
    for (uint32_t i=0; i<parsed.phnum; ++i) {
        struct zeroos_elf64_phdr program;
        if (dyn_phdr(&parsed,i,&program)!=0)
            return -ZEROOS_EINVAL;
        if (program.type!=ZEROOS_ELF_PT_INTERP)
            continue;
        ++interp_count;
        if (program.offset>image_size ||
            program.file_size>image_size-program.offset ||
            program.file_size==0)
            return -ZEROOS_EINVAL;
        payload_offset=program.offset;
        payload_size=program.file_size;
    }
    if (interp_count!=1 || payload_size>path_capacity || payload_size<2)
        return -ZEROOS_EINVAL;

    /* Payload contract: the NUL is exactly the last byte, the path is
     * absolute, and no component is empty, "." or "..". */
    if (parsed.bytes[payload_offset+payload_size-1U]!=0)
        return -ZEROOS_EINVAL;
    for (uint64_t i=0; i+1U<payload_size; ++i) {
        uint8_t byte=parsed.bytes[payload_offset+i];
        if (byte==0)
            return -ZEROOS_EINVAL; /* embedded NUL before the terminator */
        if (byte<0x20U || byte==0x7fU)
            return -ZEROOS_EINVAL;
    }
    if (parsed.bytes[payload_offset]!='/')
        return -ZEROOS_EINVAL;
    for (uint64_t i=0; i+1U<payload_size; ++i) {
        if (parsed.bytes[payload_offset+i]=='/' &&
            parsed.bytes[payload_offset+i+1U]=='/')
            return -ZEROOS_EINVAL;
    }
    {
        uint64_t start=1; /* skip the leading '/' */
        uint64_t length=payload_size-1U; /* exclude the NUL */
        for (uint64_t i=start; i<=length; ++i) {
            if (i==length || parsed.bytes[payload_offset+i]=='/') {
                uint64_t component=i-start;
                if (component==0)
                    return -ZEROOS_EINVAL; /* trailing or double slash */
                if (component==1 &&
                    parsed.bytes[payload_offset+start]=='.')
                    return -ZEROOS_EINVAL;
                if (component==2 &&
                    parsed.bytes[payload_offset+start]=='.' &&
                    parsed.bytes[payload_offset+start+1U]=='.')
                    return -ZEROOS_EINVAL;
                start=i+1U;
            }
        }
    }
    for (uint64_t i=0; i<payload_size; ++i)
        path_out[i]=(char)parsed.bytes[payload_offset+i];
    return 0;
}

int elf_dynamic_parse(const void *image, uint64_t image_size, uint32_t policy,
                      struct zeroos_dyn_info *info) {
    struct dyn_image parsed;
    struct zeroos_elf64_phdr dynamic_segment;
    uint32_t interp_count=0;
    uint32_t phdr_count=0;
    uint32_t dynamic_count=0;
    uint64_t dynamic_offset=0;
    uint64_t dynamic_size=0;
    uint64_t strtab=0, strsz=0, symtab=0, syment=0, hash=0;
    uint64_t gnu_hash=0;
    uint64_t rela=0, relasz=0, relaent=0, jmprel=0, pltrelsz=0, pltrel=0;
    uint64_t soname_index=0;
    uint64_t needed_index[ZEROOS_DYN_MAX_NEEDED];
    uint32_t needed_count=0;
    uint32_t symbol_reloc=0;
    uint32_t seen_strtab=0, seen_strsz=0, seen_symtab=0, seen_syment=0;
    uint32_t seen_hash=0, seen_gnu_hash=0;
    uint32_t seen_rela=0, seen_relasz=0, seen_relaent=0;
    uint32_t seen_jmprel=0, seen_pltrelsz=0, seen_pltrel=0, seen_soname=0;
    uint32_t has_rela=0, has_jmprel=0, terminated=0;
    uint64_t scratch=0;

    if (!info || policy>ZEROOS_DYN_POLICY_LIBRARY)
        return -ZEROOS_EINVAL;
    *info=(struct zeroos_dyn_info){0};
    dynamic_segment=(struct zeroos_elf64_phdr){0};
    if (dyn_image_init(image,image_size,&parsed)!=0)
        return -ZEROOS_EINVAL;

    for (uint32_t i=0; i<parsed.phnum; ++i) {
        struct zeroos_elf64_phdr program;
        if (dyn_phdr(&parsed,i,&program)!=0)
            return -ZEROOS_EINVAL;
        if (program.type==ZEROOS_ELF_PT_INTERP) {
            ++interp_count;
        } else if (program.type==ZEROOS_ELF_PT_PHDR) {
            ++phdr_count;
        } else if (program.type==ZEROOS_ELF_PT_DYNAMIC) {
            ++dynamic_count;
            if (program.offset>image_size ||
                program.file_size>image_size-program.offset ||
                program.file_size==0 ||
                program.file_size%
                    (uint64_t)sizeof(struct zeroos_elf64_dyn)!=0)
                return -ZEROOS_EINVAL;
            dynamic_segment=program;
            dynamic_offset=program.offset;
            dynamic_size=program.file_size;
        }
    }

    if (policy==ZEROOS_DYN_POLICY_MAIN) {
        if (interp_count!=1 || phdr_count!=1 || dynamic_count>1)
            return -ZEROOS_EINVAL;
    } else {
        if (interp_count!=0)
            return -ZEROOS_EINVAL; /* no chained interpreters */
        if (policy==ZEROOS_DYN_POLICY_INTERPRETER) {
            if (parsed.type!=ZEROOS_ELF_ET_DYN || dynamic_count>1)
                return -ZEROOS_EINVAL;
        } else {
            if (parsed.type!=ZEROOS_ELF_ET_DYN || dynamic_count!=1)
                return -ZEROOS_EINVAL;
        }
    }
    if (dynamic_count==0) {
        if (policy==ZEROOS_DYN_POLICY_LIBRARY)
            return -ZEROOS_EINVAL;
        return 0; /* main/interpreter without PT_DYNAMIC: nothing to do */
    }
    info->has_dynamic=1;

    for (uint64_t offset=0; offset<dynamic_size;
         offset+=sizeof(struct zeroos_elf64_dyn)) {
        const uint8_t *entry=parsed.bytes+dynamic_offset+offset;
        int64_t tag=dyn_read_i64(entry);
        uint64_t value=dyn_read_u64(entry+8);
        uint32_t *seen=0;

        if (tag==0) { /* DT_NULL terminates the table by contract */
            terminated=1;
            break;
        }
        switch (tag) {
        case 1: /* DT_NEEDED: index resolved after DT_STRTAB is known */
            if (needed_count>=ZEROOS_DYN_MAX_NEEDED)
                return -ZEROOS_EINVAL;
            needed_index[needed_count++]=value;
            break;
        case 2: seen=&seen_pltrelsz; if (*seen) return -ZEROOS_EINVAL;
            *seen=1; pltrelsz=value; break;
        case 4: seen=&seen_hash; if (*seen) return -ZEROOS_EINVAL;
            *seen=1; hash=value; break;
        case 5: seen=&seen_strtab; if (*seen) return -ZEROOS_EINVAL;
            *seen=1; strtab=value; break;
        case 6: seen=&seen_symtab; if (*seen) return -ZEROOS_EINVAL;
            *seen=1; symtab=value; break;
        case 7: seen=&seen_rela; if (*seen) return -ZEROOS_EINVAL;
            *seen=1; rela=value; has_rela=1; break;
        case 8: seen=&seen_relasz; if (*seen) return -ZEROOS_EINVAL;
            *seen=1; relasz=value; break;
        case 9: seen=&seen_relaent; if (*seen) return -ZEROOS_EINVAL;
            *seen=1; relaent=value; break;
        case 10: seen=&seen_strsz; if (*seen) return -ZEROOS_EINVAL;
            *seen=1; strsz=value; break;
        case 11: seen=&seen_syment; if (*seen) return -ZEROOS_EINVAL;
            *seen=1; syment=value; break;
        case 14: /* DT_SONAME */
            seen=&seen_soname; if (*seen) return -ZEROOS_EINVAL;
            *seen=1; soname_index=value; info->has_soname=1; break;
        case 17: return -ZEROOS_EINVAL; /* DT_REL unsupported on x86-64 */
        case 20: seen=&seen_pltrel; if (*seen) return -ZEROOS_EINVAL;
            *seen=1; pltrel=value; break;
        case 21: break; /* DT_DEBUG: writer's-reserved, ignored */
        case 22: return -ZEROOS_EINVAL; /* DT_TEXTREL violates W^X */
        case 23: seen=&seen_jmprel; if (*seen) return -ZEROOS_EINVAL;
            *seen=1; jmprel=value; has_jmprel=1; break;
        case 24: break; /* DT_BIND_NOW: eager binding is the only kind */
        case 36: break; /* DT_RELR: accepted as loader substrate; the
                         * kernel never applies relocations, the loader
                         * parses its own dynamic table */
        case 644485813: /* DT_GNU_HASH: second lookup substrate */
            seen=&seen_gnu_hash; if (*seen) return -ZEROOS_EINVAL;
            *seen=1; gnu_hash=value; break;
        default: break; /* unknown tags are ignored, never trusted */
        }
    }
    (void)dynamic_segment;
    if (!terminated)
        return -ZEROOS_EINVAL; /* DT_NULL must exist inside the segment */

    if (needed_count && !strtab)
        return -ZEROOS_EINVAL;
    if (has_rela) {
        if (relaent==0)
            relaent=sizeof(struct zeroos_elf64_rela);
        if (relaent!=sizeof(struct zeroos_elf64_rela) ||
            relasz%sizeof(struct zeroos_elf64_rela)!=0 ||
            relasz/sizeof(struct zeroos_elf64_rela)>ZEROOS_DYN_MAX_RELOCS ||
            dyn_vaddr_file(&parsed,rela,relasz,&scratch)!=0)
            return -ZEROOS_EINVAL;
    }
    if (has_jmprel) {
        if (pltrel!=7 /* DT_RELA */ ||
            pltrelsz%sizeof(struct zeroos_elf64_rela)!=0 ||
            pltrelsz/sizeof(struct zeroos_elf64_rela)>
                ZEROOS_DYN_MAX_PLT_RELOCS ||
            dyn_vaddr_file(&parsed,jmprel,pltrelsz,&scratch)!=0)
            return -ZEROOS_EINVAL;
    }
    if (strtab) {
        if (strsz==0 || strsz>0x100000ULL ||
            dyn_vaddr_file(&parsed,strtab,strsz,&scratch)!=0)
            return -ZEROOS_EINVAL;
    }
    if (symtab) {
        if (syment!=24 ||
            dyn_vaddr_file(&parsed,symtab,
                           sizeof(struct zeroos_elf64_rela),&scratch)!=0)
            return -ZEROOS_EINVAL;
    }
    if (hash && dyn_vaddr_file(&parsed,hash,4,&scratch)!=0)
        return -ZEROOS_EINVAL;
    if (gnu_hash && dyn_vaddr_file(&parsed,gnu_hash,16,&scratch)!=0)
        return -ZEROOS_EINVAL;

    /* Symbol-bearing relocations need a complete lookup substrate: the
     * kernel never resolves symbols, but the loader does, and a missing
     * hash/symtab pair must fail here instead of mid-load.  RELATIVE-only
     * images (interpreter bootstrap, reloc-only libraries) carry no
     * symbols and need no substrate. */
    if (symbol_reloc &&
        (!strtab || !symtab || syment!=24 || (!hash && !gnu_hash)))
        return -ZEROOS_EINVAL;

    for (uint32_t i=0; i<needed_count; ++i) {
        if (dyn_string(&parsed,strtab,strsz,needed_index[i],
                       info->needed[i],ZEROOS_DYN_NAME_MAX)!=0)
            return -ZEROOS_EINVAL;
    }
    info->needed_count=needed_count;
    if (info->has_soname) {
        if (!strtab ||
            dyn_string(&parsed,strtab,strsz,soname_index,info->soname,
                       ZEROOS_DYN_NAME_MAX)!=0)
            return -ZEROOS_EINVAL;
    }
    if (policy==ZEROOS_DYN_POLICY_LIBRARY && !info->has_soname)
        return -ZEROOS_EINVAL;
    if (policy==ZEROOS_DYN_POLICY_INTERPRETER && needed_count)
        return -ZEROOS_EINVAL; /* interpreter must be self-contained */

    /* Relocation type policy: the heart of fail-closed dynamic loading. */
    if (dyn_walk_reloc_types(&parsed,rela,relasz,policy,&symbol_reloc)!=0 ||
        dyn_walk_reloc_types(&parsed,jmprel,pltrelsz,policy,
                             &symbol_reloc)!=0)
        return -ZEROOS_EINVAL;

    info->strtab=strtab;
    info->strsz=strsz;
    info->symtab=symtab;
    info->syment=syment;
    info->hash=hash;
    info->gnu_hash=gnu_hash;
    info->rela=rela;
    info->relasz=relasz;
    info->relaent=relaent;
    info->jmprel=jmprel;
    info->pltrelsz=pltrelsz;
    return 0;
}

int elf_dynamic_check_needed(const struct zeroos_dyn_info *main_info,
                             const struct zeroos_dyn_info *libraries,
                             uint32_t library_count) {
    if (!main_info || (!libraries && library_count) ||
        library_count>ZEROOS_DYN_MAX_NEEDED)
        return -ZEROOS_EINVAL;
    for (uint32_t i=0; i<main_info->needed_count; ++i) {
        uint32_t matched=0;
        for (uint32_t j=0; j<library_count; ++j) {
            if (libraries[j].has_soname &&
                dyn_string_equal(main_info->needed[i],
                                 libraries[j].soname)) {
                matched=1;
                break;
            }
        }
        if (!matched)
            return -ZEROOS_EINVAL;
    }
    for (uint32_t i=0; i<library_count; ++i) {
        for (uint32_t k=0; k<libraries[i].needed_count; ++k) {
            uint32_t matched=0;
            for (uint32_t j=0; j<library_count; ++j) {
                if (libraries[j].has_soname &&
                    dyn_string_equal(libraries[i].needed[k],
                                     libraries[j].soname)) {
                    matched=1;
                    break;
                }
            }
            if (!matched)
                return -ZEROOS_EINVAL;
        }
    }
    return 0;
}

static int dyn_range_contains(const struct zeroos_elf_segment_range *ranges,
                              uint32_t range_count, uint64_t address,
                              uint64_t length) {
    if (length==0 || address>~0ULL-(length-1ULL))
        return 0;
    for (uint32_t i=0; i<range_count; ++i) {
        if (address>=ranges[i].start &&
            address+length-1ULL<ranges[i].end)
            return 1;
    }
    return 0;
}

/* First DT_NEEDED name (of main or of any library) that no library's
 * DT_SONAME satisfies.  Returns 0 when everything is satisfied, 1 when
 * *name_out holds the missing name, or a negative error.  Used by the
 * SPAWN2 filesystem-acquisition path (DYNAMIC_LINKING.md section 4). */
int elf_dynamic_missing_needed(const struct zeroos_dyn_info *main_info,
                               const struct zeroos_dyn_info *libraries,
                               uint32_t library_count,
                               char *name_out, uint64_t capacity) {
    if (!main_info || (!libraries && library_count) ||
        library_count>ZEROOS_DYN_MAX_NEEDED || !name_out || capacity<2)
        return -ZEROOS_EINVAL;
    for (uint32_t subject=0; subject<=library_count; ++subject) {
        const struct zeroos_dyn_info *info=
            subject==library_count ? main_info : &libraries[subject];
        for (uint32_t i=0; i<info->needed_count; ++i) {
            uint32_t matched=0;
            for (uint32_t j=0; j<library_count; ++j) {
                if (libraries[j].has_soname &&
                    dyn_string_equal(info->needed[i],
                                     libraries[j].soname)) {
                    matched=1;
                    break;
                }
            }
            if (!matched) {
                uint64_t length=0;
                while (length<capacity-1 &&
                       info->needed[i][length]) {
                    name_out[length]=info->needed[i][length];
                    ++length;
                }
                if (length>=capacity-1 || length==0)
                    return -ZEROOS_EINVAL;
                name_out[length]=0;
                return 1;
            }
        }
    }
    return 0;
}

int elf_dynamic_bootstrap(const void *image, uint64_t image_size,
                          uint64_t load_bias,
                          const struct zeroos_elf_segment_range *ranges,
                          uint32_t range_count,
                          void (*store)(void *context, uint64_t address,
                                        uint64_t value),
                          void *context) {
    struct dyn_image parsed;
    struct zeroos_elf64_phdr dynamic_segment;
    uint32_t dynamic_count=0;
    uint64_t rela=0, relasz=0, relaent=24, jmprel=0, pltrelsz=0, pltrel=0;
    uint32_t has_rela=0, has_jmprel=0, terminated=0;
    uint64_t dynamic_offset=0, dynamic_size=0, scratch=0;

    if (!store || !ranges || range_count==0 ||
        dyn_image_init(image,image_size,&parsed)!=0)
        return -ZEROOS_EINVAL;
    dynamic_segment=(struct zeroos_elf64_phdr){0};
    for (uint32_t i=0; i<parsed.phnum; ++i) {
        struct zeroos_elf64_phdr program;
        if (dyn_phdr(&parsed,i,&program)!=0)
            return -ZEROOS_EINVAL;
        if (program.type!=ZEROOS_ELF_PT_DYNAMIC)
            continue;
        ++dynamic_count;
        if (program.offset>image_size ||
            program.file_size>image_size-program.offset ||
            program.file_size==0 ||
            program.file_size%(uint64_t)sizeof(struct zeroos_elf64_dyn)!=0)
            return -ZEROOS_EINVAL;
        dynamic_segment=program;
        dynamic_offset=program.offset;
        dynamic_size=program.file_size;
    }
    if (dynamic_count==0)
        return 0; /* self-contained interpreter: nothing to relocate */
    if (dynamic_count>1)
        return -ZEROOS_EINVAL;
    (void)dynamic_segment;

    for (uint64_t offset=0; offset<dynamic_size;
         offset+=sizeof(struct zeroos_elf64_dyn)) {
        const uint8_t *entry=parsed.bytes+dynamic_offset+offset;
        int64_t tag=dyn_read_i64(entry);
        uint64_t value=dyn_read_u64(entry+8);
        if (tag==0) {
            terminated=1;
            break;
        }
        switch (tag) {
        case 2: pltrelsz=value; break;
        case 7: rela=value; has_rela=1; break;
        case 8: relasz=value; break;
        case 9: relaent=value; break;
        case 20: pltrel=value; break;
        case 23: jmprel=value; has_jmprel=1; break;
        case 17: case 22: case 36:
            return -ZEROOS_EINVAL; /* REL/TEXTREL/RELR never bootstrap */
        default: break;
        }
    }
    if (!terminated)
        return -ZEROOS_EINVAL;
    if (has_rela) {
        if (relaent==0)
            relaent=sizeof(struct zeroos_elf64_rela);
        if (relaent!=sizeof(struct zeroos_elf64_rela) ||
            relasz%sizeof(struct zeroos_elf64_rela)!=0 ||
            dyn_vaddr_file(&parsed,rela,relasz,&scratch)!=0)
            return -ZEROOS_EINVAL;
    }
    if (has_jmprel) {
        if (pltrel!=7 || pltrelsz%sizeof(struct zeroos_elf64_rela)!=0 ||
            dyn_vaddr_file(&parsed,jmprel,pltrelsz,&scratch)!=0)
            return -ZEROOS_EINVAL;
    }

    for (uint32_t pass=0; pass<2; ++pass) {
        uint64_t table=pass==0 ? rela : jmprel;
        uint64_t bytes=pass==0 ? relasz : pltrelsz;
        uint64_t offset;
        uint64_t count;
        if (bytes==0)
            continue;
        if (dyn_vaddr_file(&parsed,table,bytes,&scratch)!=0)
            return -ZEROOS_EINVAL;
        offset=scratch;
        count=bytes/sizeof(struct zeroos_elf64_rela);
        for (uint64_t i=0; i<count; ++i) {
            const uint8_t *entry=parsed.bytes+offset+
                i*sizeof(struct zeroos_elf64_rela);
            uint64_t target_vaddr=dyn_read_u64(entry);
            uint32_t type=(uint32_t)(dyn_read_u64(entry+8)&0xffffffffULL);
            int64_t addend=dyn_read_i64(entry+16);
            uint64_t target;
            uint64_t value;
            if (type==ZEROOS_R_X86_64_NONE)
                continue;
            if (type!=ZEROOS_R_X86_64_RELATIVE)
                return -ZEROOS_EINVAL; /* bootstrap set is RELATIVE only */
            if (target_vaddr>~0ULL-load_bias)
                return -ZEROOS_EINVAL;
            target=load_bias+target_vaddr;
            value=load_bias+(uint64_t)addend;
            if (!dyn_range_contains(ranges,range_count,target,
                                    sizeof(uint64_t)))
                return -ZEROOS_EINVAL;
            store(context,target,value);
        }
    }
    return 0;
}
