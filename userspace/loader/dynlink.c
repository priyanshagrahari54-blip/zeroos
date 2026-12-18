#include "dynlink.h"

/* Freestanding scalar readers: module tables sit at whatever address the
 * kernel assigned, so nothing may assume alignment. */

static uint16_t rd_u16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0]|(uint16_t)((uint16_t)p[1]<<8));
}

static uint32_t rd_u32(const uint8_t *p) {
    uint32_t v=0;
    for (uint32_t i=0; i<4; ++i)
        v|=(uint32_t)p[i]<<(i*8U);
    return v;
}

static uint64_t rd_u64(const uint8_t *p) {
    uint64_t v=0;
    for (uint32_t i=0; i<8; ++i)
        v|=(uint64_t)p[i]<<(i*8U);
    return v;
}

static int64_t rd_i64(const uint8_t *p) {
    return (int64_t)rd_u64(p);
}

static void wr_u32(uint8_t *p, uint32_t v) {
    for (uint32_t i=0; i<4; ++i)
        p[i]=(uint8_t)(v>>(i*8U));
}

static void wr_u64(uint8_t *p, uint64_t v) {
    for (uint32_t i=0; i<8; ++i)
        p[i]=(uint8_t)(v>>(i*8U));
}

static int str_equal(const char *left, const char *right) {
    uint64_t i=0;
    for (;;) {
        if (left[i]!=right[i])
            return 0;
        if (left[i]==0)
            return 1;
        ++i;
    }
}

/* NUL-terminated string at strtab+offset, bounded by strsz. */
static int str_bounded(const struct dyn_module *module, uint64_t offset,
                       const char **out) {
    uint64_t cursor;
    if (!module->strtab || !module->strsz || offset>=module->strsz)
        return 0;
    for (cursor=offset; cursor<module->strsz; ++cursor) {
        const uint8_t *p=(const uint8_t *)(uintptr_t)module->strtab+cursor;
        if (*p==0) {
            *out=(const char *)(uintptr_t)(module->strtab+offset);
            return 1;
        }
    }
    return 0;
}

/* True when [address, address+length) lies inside one recorded PT_LOAD. */
static int dyn_in_ranges(const struct dyn_module *module, uint64_t address,
                         uint64_t length) {
    if (length==0 || address>~0ULL-(length-1ULL))
        return 0;
    for (uint32_t i=0; i<module->segment_count; ++i) {
        if (address>=module->segments[i].start &&
            address+length-1ULL<module->segments[i].end)
            return 1;
    }
    return 0;
}

uint32_t dyn_elf_hash(const char *name) {
    uint32_t h=0;
    while (*name) {
        h=(h<<4)+(uint8_t)*name;
        uint32_t g=h&0xf0000000U;
        if (g)
            h^=g>>24;
        h&=~g;
        ++name;
    }
    return h;
}

int dyn_module_init(struct dyn_module *module, uint64_t base, uint64_t phdr,
                    uint64_t phnum) {
    uint64_t dynamic_address=0;
    uint64_t dynamic_size=0;
    uint32_t dynamic_count=0;
    uint32_t terminated=0;
    uint64_t rela_link=0, jmprel_link=0;
    uint64_t strtab_link=0, symtab_link=0, hash_link=0;
    uint64_t soname_index=0;
    uint32_t has_rela=0, has_jmprel=0, has_soname=0;

    if (!module || !phdr || phnum==0 || phnum>DYN_MAX_SEGMENTS)
        return DYN_EXIT_PARSE;
    for (uint32_t i=0; i<sizeof(*module); ++i)
        ((uint8_t *)module)[i]=0;
    module->base=base;
    module->phdr=phdr;
    module->phnum=phnum;
    module->soname_offset=~0ULL;

    /* Record PT_LOAD ranges and locate PT_DYNAMIC (dynamic values are
     * link-time virtual addresses; runtime = base + value). */
    for (uint32_t i=0; i<phnum; ++i) {
        const struct zeroos_elf64_phdr *program=
            (const struct zeroos_elf64_phdr *)(const void *)
            ((const uint8_t *)(uintptr_t)phdr+
             (uint64_t)i*sizeof(struct zeroos_elf64_phdr));
        uint32_t type=program->type;
        uint64_t vaddr=program->virtual_address;
        uint64_t memsz=program->memory_size;
        uint64_t filesz=program->file_size;
        if (type==ZEROOS_ELF_PT_LOAD) {
            if (memsz==0 || base>~0ULL-vaddr ||
                base+vaddr>~0ULL-memsz)
                return DYN_EXIT_PARSE;
            if (module->segment_count>=DYN_MAX_SEGMENTS)
                return DYN_EXIT_PARSE;
            module->segments[module->segment_count].start=base+vaddr;
            module->segments[module->segment_count].end=base+vaddr+memsz;
            ++module->segment_count;
        } else if (type==ZEROOS_ELF_PT_DYNAMIC) {
            ++dynamic_count;
            if (filesz==0 || base>~0ULL-vaddr)
                return DYN_EXIT_PARSE;
            dynamic_address=base+vaddr;
            dynamic_size=filesz;
        }
    }
    if (module->segment_count==0)
        return DYN_EXIT_PARSE;
    if (dynamic_count==0) {
        /* Main images may legitimately carry no PT_DYNAMIC (fully
         * self-contained PIE); everything downstream skips them. */
        return DYN_EXIT_OK;
    }
    if (dynamic_count!=1 || dynamic_size<sizeof(struct zeroos_elf64_dyn) ||
        dynamic_size%sizeof(struct zeroos_elf64_dyn)!=0 ||
        !dyn_in_ranges(module,dynamic_address,
                       sizeof(struct zeroos_elf64_dyn)))
        return DYN_EXIT_PARSE;
    module->has_dynamic=1;

    for (uint64_t offset=0; offset<dynamic_size;
         offset+=sizeof(struct zeroos_elf64_dyn)) {
        const uint8_t *entry=(const uint8_t *)(uintptr_t)dynamic_address+
            offset;
        int64_t tag=rd_i64(entry);
        uint64_t value=rd_u64(entry+8);
        if (tag==0) {
            terminated=1;
            break;
        }
        switch (tag) {
        case 1: /* DT_NEEDED: strtab-relative index, resolved later */
            if (module->needed_count>=ZEROOS_DYN_MAX_NEEDED)
                return DYN_EXIT_PARSE;
            module->needed_offset[module->needed_count++]=value;
            break;
        case 2: module->pltrelsz=value; break;
        case 4: hash_link=value; break;
        case 5: strtab_link=value; break;
        case 6: symtab_link=value; break;
        case 7: rela_link=value; has_rela=1; break;
        case 8: module->relasz=value; break;
        case 9: module->relaent=value; break;
        case 10: module->strsz=value; break;
        case 11: module->syment=value; break;
        case 14: soname_index=value; has_soname=1; break;
        case 17: case 22: case 36:
            return DYN_EXIT_PARSE; /* DT_REL/TEXTREL/RELR unsupported */
        case 20: module->pltrel=value; break;
        case 23: jmprel_link=value; has_jmprel=1; break;
        default: break; /* unknown tags are never trusted, never fatal */
        }
    }
    if (!terminated)
        return DYN_EXIT_PARSE;

    /* Bias the address tags; sizes stay raw. */
    if (has_rela) {
        if (rela_link>~0ULL-base)
            return DYN_EXIT_PARSE;
        module->rela=base+rela_link;
    }
    if (has_jmprel) {
        if (jmprel_link>~0ULL-base)
            return DYN_EXIT_PARSE;
        module->jmprel=base+jmprel_link;
    }
    if (strtab_link) {
        if (strtab_link>~0ULL-base)
            return DYN_EXIT_PARSE;
        module->strtab=base+strtab_link;
    }
    if (symtab_link) {
        if (symtab_link>~0ULL-base)
            return DYN_EXIT_PARSE;
        module->symtab=base+symtab_link;
    }
    if (hash_link) {
        if (hash_link>~0ULL-base)
            return DYN_EXIT_PARSE;
        module->hash=base+hash_link;
    }

    if (module->relaent==0)
        module->relaent=sizeof(struct zeroos_elf64_rela);
    if (module->rela &&
        (module->relaent!=sizeof(struct zeroos_elf64_rela) ||
         module->relasz%sizeof(struct zeroos_elf64_rela)!=0 ||
         !dyn_in_ranges(module,module->rela,module->relasz)))
        return DYN_EXIT_PARSE;
    if (module->jmprel &&
        (module->pltrel!=7 /* DT_RELA */ ||
         module->pltrelsz%sizeof(struct zeroos_elf64_rela)!=0 ||
         !dyn_in_ranges(module,module->jmprel,module->pltrelsz)))
        return DYN_EXIT_PARSE;
    if (module->strtab &&
        (module->strsz==0 ||
         !dyn_in_ranges(module,module->strtab,module->strsz)))
        return DYN_EXIT_PARSE;
    if (module->symtab &&
        (module->syment!=sizeof(struct zeroos_elf64_rela) ||
         !dyn_in_ranges(module,module->symtab,module->syment)))
        return DYN_EXIT_PARSE;
    if (module->hash &&
        !dyn_in_ranges(module,module->hash,2*sizeof(uint32_t)))
        return DYN_EXIT_PARSE;

    for (uint32_t i=0; i<module->needed_count; ++i) {
        const char *name;
        if (!str_bounded(module,module->needed_offset[i],&name))
            return DYN_EXIT_PARSE;
    }
    if (has_soname) {
        const char *name;
        if (!str_bounded(module,soname_index,&name))
            return DYN_EXIT_PARSE;
        module->soname_offset=soname_index;
    }
    return DYN_EXIT_OK;
}

int dyn_lookup(const struct dyn_module *modules, uint32_t count,
               const char *name, uint64_t *value_out) {
    uint32_t hash;
    if (!modules || !name || !value_out || count==0)
        return DYN_EXIT_SYMBOL;
    hash=dyn_elf_hash(name);
    for (uint32_t m=0; m<count; ++m) {
        const struct dyn_module *module=&modules[m];
        const uint8_t *table;
        const uint8_t *buckets;
        const uint8_t *chains;
        uint32_t nbucket;
        uint32_t nchain;
        uint32_t index;
        if (!module->has_dynamic || !module->hash || !module->symtab ||
            !module->strtab || !module->syment)
            continue;
        table=(const uint8_t *)(uintptr_t)module->hash;
        nbucket=rd_u32(table);
        nchain=rd_u32(table+4);
        if (nbucket==0 || nchain==0 ||
            !dyn_in_ranges(module,module->hash,
                           2*sizeof(uint32_t)+
                           (uint64_t)(nbucket+nchain)*sizeof(uint32_t)))
            return DYN_EXIT_HASH;
        buckets=table+2*sizeof(uint32_t);
        chains=buckets+(uint64_t)nbucket*sizeof(uint32_t);
        index=rd_u32(buckets+(uint64_t)(hash%nbucket)*sizeof(uint32_t));
        while (index!=0) {
            const uint8_t *symbol;
            uint32_t st_name;
            uint16_t st_shndx;
            uint64_t st_value;
            const char *symbol_name;
            if (index>=nchain ||
                !dyn_in_ranges(module,
                               module->symtab+
                               (uint64_t)index*module->syment,
                               module->syment))
                return DYN_EXIT_HASH;
            symbol=(const uint8_t *)(uintptr_t)(module->symtab+
                                                (uint64_t)index*
                                                module->syment);
            st_name=rd_u32(symbol);
            st_shndx=rd_u16(symbol+6);
            st_value=rd_u64(symbol+8);
            if (!str_bounded(module,st_name,&symbol_name))
                return DYN_EXIT_PARSE;
            if (str_equal(symbol_name,name)) {
                if (st_shndx==0)
                    break; /* undefined here: search the next module */
                if (st_shndx==0xfff1U) /* SHN_ABS */
                    *value_out=st_value;
                else
                    *value_out=module->base+st_value;
                return DYN_EXIT_OK;
            }
            index=rd_u32(chains+(uint64_t)index*sizeof(uint32_t));
        }
    }
    return DYN_EXIT_SYMBOL;
}

int dyn_check_needed(const struct dyn_module *main_module,
                     const struct dyn_module *scope, uint32_t scope_count,
                     uint32_t library_count) {
    if (!main_module || !scope || library_count>scope_count)
        return DYN_EXIT_NEEDED;
    /* Every dependency of the main image and of each preload must be
     * satisfied by a preload's DT_SONAME (v1 has no filesystem
     * acquisition). */
    for (uint32_t subject=0; subject<=library_count; ++subject) {
        const struct dyn_module *module=
            subject==library_count ? main_module : &scope[subject];
        for (uint32_t i=0; i<module->needed_count; ++i) {
            const char *name;
            uint32_t matched=0;
            if (!str_bounded(module,module->needed_offset[i],&name))
                return DYN_EXIT_NEEDED;
            for (uint32_t j=0; j<library_count; ++j) {
                const char *soname;
                if (scope[j].soname_offset==~0ULL ||
                    !str_bounded(&scope[j],scope[j].soname_offset,&soname))
                    continue;
                if (str_equal(name,soname)) {
                    matched=1;
                    break;
                }
            }
            if (!matched)
                return DYN_EXIT_NEEDED;
        }
    }
    return DYN_EXIT_OK;
}

/* Runtime value of `symbol_index` as seen from `module`: defined symbols
 * resolve in-module (SHN_ABS stays absolute), undefined ones fall through
 * the global scope.  Symbol index 0 (STN_UNDEF) is S=0 by ABI. */
static int dyn_symbol_value(const struct dyn_module *module,
                            uint32_t symbol_index,
                            const struct dyn_module *scope,
                            uint32_t scope_count, uint64_t *value_out) {
    const uint8_t *symbol;
    uint32_t st_name;
    uint16_t st_shndx;
    uint64_t st_value;
    const char *name;
    if (symbol_index==0) {
        *value_out=0;
        return DYN_EXIT_OK;
    }
    if (!module->symtab || !module->strtab ||
        !dyn_in_ranges(module,
                       module->symtab+
                       (uint64_t)symbol_index*module->syment,
                       module->syment))
        return DYN_EXIT_HASH;
    symbol=(const uint8_t *)(uintptr_t)(module->symtab+
                                        (uint64_t)symbol_index*
                                        module->syment);
    st_name=rd_u32(symbol);
    st_shndx=rd_u16(symbol+6);
    st_value=rd_u64(symbol+8);
    if (!str_bounded(module,st_name,&name))
        return DYN_EXIT_PARSE;
    if (st_shndx==0) {
        /* Undefined: resolve through the global scope.  A weak reference
         * that matches nothing resolves to zero by ABI (the crt/startup
         * symbols every shared object carries are weak). */
        int rc=dyn_lookup(scope,scope_count,name,value_out);
        if (rc==DYN_EXIT_OK)
            return rc;
        if (((symbol[4]>>4)&0xfU)==2U) { /* STB_WEAK */
            *value_out=0;
            return DYN_EXIT_OK;
        }
        return rc;
    }
    if (st_shndx==0xfff1U) /* SHN_ABS */
        *value_out=st_value;
    else
        *value_out=module->base+st_value;
    return DYN_EXIT_OK;
}

static int dyn_apply_table(struct dyn_module *module,
                           const struct dyn_module *scope,
                           uint32_t scope_count, uint64_t table,
                           uint64_t bytes) {
    uint64_t count;
    if (bytes==0)
        return DYN_EXIT_OK;
    if (table==0 || bytes%sizeof(struct zeroos_elf64_rela)!=0 ||
        !dyn_in_ranges(module,table,bytes))
        return DYN_EXIT_PARSE;
    count=bytes/sizeof(struct zeroos_elf64_rela);
    for (uint64_t i=0; i<count; ++i) {
        const uint8_t *entry=(const uint8_t *)(uintptr_t)table+
            i*sizeof(struct zeroos_elf64_rela);
        uint64_t target_vaddr=rd_u64(entry);
        uint64_t info=rd_u64(entry+8);
        int64_t addend=rd_i64(entry+16);
        uint32_t type=(uint32_t)(info&0xffffffffULL);
        uint32_t symbol=(uint32_t)(info>>32);
        uint64_t target;
        uint64_t symbol_value=0;
        uint64_t value=0;
        uint64_t store_size=8;
        int rc;
        if (type==ZEROOS_R_X86_64_NONE)
            continue;
        if (target_vaddr>~0ULL-module->base)
            return DYN_EXIT_RANGE;
        target=module->base+target_vaddr;
        switch (type) {
        case ZEROOS_R_X86_64_RELATIVE:
            value=module->base+(uint64_t)addend;
            break;
        case ZEROOS_R_X86_64_64:
        case ZEROOS_R_X86_64_GLOB_DAT:
            rc=dyn_symbol_value(module,symbol,scope,scope_count,
                                &symbol_value);
            if (rc!=DYN_EXIT_OK)
                return rc;
            value=symbol_value+(uint64_t)addend;
            break;
        case ZEROOS_R_X86_64_JUMP_SLOT:
            rc=dyn_symbol_value(module,symbol,scope,scope_count,
                                &symbol_value);
            if (rc!=DYN_EXIT_OK)
                return rc;
            value=symbol_value; /* ABI: JUMP_SLOT ignores the addend */
            break;
        case ZEROOS_R_X86_64_32:
            rc=dyn_symbol_value(module,symbol,scope,scope_count,
                                &symbol_value);
            if (rc!=DYN_EXIT_OK)
                return rc;
            value=symbol_value+(uint64_t)addend;
            if (value>0xffffffffULL)
                return DYN_EXIT_RANGE;
            store_size=4;
            break;
        case ZEROOS_R_X86_64_32S: {
            int64_t signed_value;
            rc=dyn_symbol_value(module,symbol,scope,scope_count,
                                &symbol_value);
            if (rc!=DYN_EXIT_OK)
                return rc;
            value=symbol_value+(uint64_t)addend;
            signed_value=(int64_t)value;
            if (signed_value<-2147483648LL || signed_value>2147483647LL)
                return DYN_EXIT_RANGE;
            store_size=4;
            break;
        }
        default:
            return DYN_EXIT_RELOC; /* TLS, COPY, IRELATIVE, ... */
        }
        if (!dyn_in_ranges(module,target,store_size))
            return DYN_EXIT_RANGE;
        if (store_size==8)
            wr_u64((uint8_t *)(uintptr_t)target,value);
        else
            wr_u32((uint8_t *)(uintptr_t)target,(uint32_t)value);
    }
    return DYN_EXIT_OK;
}

int dyn_apply_relocations(struct dyn_module *module,
                          const struct dyn_module *scope,
                          uint32_t scope_count) {
    int rc;
    if (!module || !scope || scope_count==0)
        return DYN_EXIT_RELOC;
    if (!module->has_dynamic)
        return DYN_EXIT_OK;
    rc=dyn_apply_table(module,scope,scope_count,module->rela,
                       module->relasz);
    if (rc!=DYN_EXIT_OK)
        return rc;
    return dyn_apply_table(module,scope,scope_count,module->jmprel,
                           module->pltrelsz);
}
