/* Host tests for the loader relocation core (userspace/loader/dynlink.c):
 * SYSV hash, module init validation, scope lookup with UNDEF fall-through,
 * the needed-soname contract, and every relocation type of the v1 set
 * (DYNAMIC_LINKING.md section 9).  Modules are synthesized byte-for-byte
 * so the production dyn_module_init/dyn_lookup/dyn_apply_relocations run
 * against exact images. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "dynlink.h"

static unsigned checks;
static unsigned failures;

#define CHECK(condition) do { \
    ++checks; \
    if (!(condition)) { \
        ++failures; \
        fprintf(stderr,"FAIL %s:%d: %s\n",__FILE__,__LINE__,#condition); \
    } \
} while (0)

#define IMG_CAP 4096U
#define MAX_SYMS 8U
#define MAX_RELAS 8U

struct image {
    uint8_t bytes[IMG_CAP];
    uint64_t size;
    uint32_t phnum;
    uint64_t tail_off; /* start of the optional zero tail (v2 tests) */
};

static void put_u16(uint8_t *p, uint16_t v) {
    p[0]=(uint8_t)v; p[1]=(uint8_t)(v>>8);
}

static void put_u32(uint8_t *p, uint32_t v) {
    for (uint32_t i=0; i<4; ++i)
        p[i]=(uint8_t)(v>>(i*8U));
}

static void put_u64(uint8_t *p, uint64_t v) {
    for (uint32_t i=0; i<8; ++i)
        p[i]=(uint8_t)(v>>(i*8U));
}

static uint32_t rd32(const uint8_t *p) {
    uint32_t v=0;
    for (uint32_t i=0; i<4; ++i)
        v|=(uint32_t)p[i]<<(i*8U);
    return v;
}

static uint64_t rd64(const uint8_t *p) {
    uint64_t v=0;
    for (uint32_t i=0; i<8; ++i)
        v|=(uint64_t)p[i]<<(i*8U);
    return v;
}

static void img_init(struct image *img) {
    memset(img,0,sizeof(*img));
    img->size=64U+8U*56U; /* ehdr + 8-slot phdr table */
}

static struct zeroos_elf64_phdr *img_add_phdr(struct image *img,
                                              uint32_t type) {
    struct zeroos_elf64_phdr *phdr=(struct zeroos_elf64_phdr *)(void *)
        (img->bytes+64U+(uint64_t)img->phnum*56U);
    memset(phdr,0,sizeof(*phdr));
    phdr->type=type;
    ++img->phnum;
    return phdr;
}

static uint64_t img_append(struct image *img, const void *data,
                           uint64_t length) {
    uint64_t offset=img->size;
    if (offset+length>IMG_CAP)
        return ~0ULL;
    if (data)
        memcpy(img->bytes+offset,data,(size_t)length);
    else
        memset(img->bytes+offset,0,(size_t)length);
    img->size+=length;
    return offset;
}

/* ---- module builder ------------------------------------------------ */

struct sym_spec {
    const char *name;   /* NULL = st_name 0 */
    uint8_t info;
    uint16_t shndx;
    uint64_t value;
    uint64_t size;      /* st_size (COPY relocations) */
};

struct rela_spec {
    uint64_t offset;
    uint32_t sym;
    uint32_t type;
    int64_t addend;
};

struct module_spec {
    const char *soname;               /* NULL = no DT_SONAME */
    const char *needed[4];            /* entries until NULL */
    const struct sym_spec *syms;      /* NULL/0 = no DT_SYMTAB */
    uint32_t nsyms;
    const struct rela_spec *relas;    /* DT_RELA table */
    uint32_t nrelas;
    const struct rela_spec *jmprelas; /* DT_JMPREL table */
    uint32_t njmprelas;
    int with_hash;
    int with_null;                    /* 0 = omit DT_NULL (malformed) */
    int no_dynamic;                   /* 1 = no PT_DYNAMIC at all */
    int omit_pltrel;                  /* DT_JMPREL without DT_PLTREL */
    uint64_t relaent;                 /* 0 -> 24 */
    uint32_t extra_tag;               /* 0 = none */
    uint64_t extra_value;
    const uint64_t *relr;             /* DT_RELR entries */
    uint32_t nrelr;
    uint64_t tail_bytes;              /* zero tail for reloc targets */
};

static void dyn_put(struct image *img, uint64_t *at, uint64_t tag,
                    uint64_t value) {
    put_u64(img->bytes+*at,tag);
    put_u64(img->bytes+*at+8,value);
    *at+=16;
}

static void build_module(struct image *img, const struct module_spec *spec) {
    uint8_t strtab[512];
    uint64_t strtab_len=1;
    uint64_t soname_index=~0ULL;
    uint64_t needed_index[4];
    uint32_t needed_count=0;
    uint64_t sym_name[MAX_SYMS];
    uint64_t strtab_off, symtab_off=0, hash_off=0;
    uint64_t rela_off=0, jmprel_off=0, dyn_off=0, relr_off=0;
    uint64_t dyn_count=0;
    uint64_t cursor=0;

    memset(strtab,0,sizeof(strtab));
    strtab[0]=0;
    for (uint32_t i=0; i<4 && spec->needed[i]; ++i) {
        size_t len=strlen(spec->needed[i])+1;
        memcpy(strtab+strtab_len,spec->needed[i],len);
        needed_index[needed_count++]=strtab_len;
        strtab_len+=len;
    }
    if (spec->soname) {
        size_t len=strlen(spec->soname)+1;
        memcpy(strtab+strtab_len,spec->soname,len);
        soname_index=strtab_len;
        strtab_len+=len;
    }
    for (uint32_t i=0; i<spec->nsyms && i<MAX_SYMS; ++i) {
        if (spec->syms[i].name) {
            size_t len=strlen(spec->syms[i].name)+1;
            sym_name[i]=strtab_len;
            memcpy(strtab+strtab_len,spec->syms[i].name,len);
            strtab_len+=len;
        } else {
            sym_name[i]=0;
        }
    }

    img_init(img);
    strtab_off=img_append(img,strtab,strtab_len);

    if (spec->nsyms) {
        uint8_t symtab[24U*MAX_SYMS];
        memset(symtab,0,sizeof(symtab));
        for (uint32_t i=0; i<spec->nsyms && i<MAX_SYMS; ++i) {
            put_u32(symtab+i*24,(uint32_t)sym_name[i]);
            symtab[i*24+4]=spec->syms[i].info;
            put_u16(symtab+i*24+6,spec->syms[i].shndx);
            put_u64(symtab+i*24+8,spec->syms[i].value);
            put_u64(symtab+i*24+16,spec->syms[i].size);
        }
        symtab_off=img_append(img,symtab,(uint64_t)spec->nsyms*24U);
    }

    if (spec->with_hash) {
        uint8_t hash[8+4+4*MAX_SYMS];
        uint32_t nchain=spec->nsyms;
        memset(hash,0,sizeof(hash));
        put_u32(hash,1);        /* nbucket = 1: everything in bucket 0 */
        put_u32(hash+4,nchain);
        if (nchain>1)
            put_u32(hash+8,1);  /* bucket[0] -> symbol 1 */
        for (uint32_t i=1; i<nchain; ++i)
            put_u32(hash+12+i*4,(i+1<nchain)?i+1:0);
        hash_off=img_append(img,hash,12U+(uint64_t)nchain*4U);
    }

    if (spec->nrelas) {
        uint8_t rela[24U*MAX_RELAS];
        memset(rela,0,sizeof(rela));
        for (uint32_t i=0; i<spec->nrelas && i<MAX_RELAS; ++i) {
            put_u64(rela+i*24,spec->relas[i].offset);
            put_u64(rela+i*24+8,((uint64_t)spec->relas[i].sym<<32)|
                   spec->relas[i].type);
            put_u64(rela+i*24+16,(uint64_t)spec->relas[i].addend);
        }
        rela_off=img_append(img,rela,(uint64_t)spec->nrelas*24U);
    }
    if (spec->njmprelas) {
        uint8_t rela[24U*MAX_RELAS];
        memset(rela,0,sizeof(rela));
        for (uint32_t i=0; i<spec->njmprelas && i<MAX_RELAS; ++i) {
            put_u64(rela+i*24,spec->jmprelas[i].offset);
            put_u64(rela+i*24+8,((uint64_t)spec->jmprelas[i].sym<<32)|
                   spec->jmprelas[i].type);
            put_u64(rela+i*24+16,(uint64_t)spec->jmprelas[i].addend);
        }
        jmprel_off=img_append(img,rela,(uint64_t)spec->njmprelas*24U);
    }

    if (spec->tail_bytes) {
        /* RELR base addresses carry their meaning in bit0, so the tail
         * must start8-byte aligned. */
        while (img->size&7ULL) {
            uint8_t pad=0;
            (void)img_append(img,&pad,1);
        }
        img->tail_off=img_append(img,0,spec->tail_bytes);
    } else {
        img->tail_off=0;
    }
    if (spec->nrelr) {
        uint8_t relr[8U*16];
        uint32_t i;
        memset(relr,0,sizeof(relr));
        /* Entries are tail-relative so the spec can be written before
         * the image exists; the builder rebases them. */
        for (i=0; i<spec->nrelr && i<16; ++i)
            put_u64(relr+i*8,img->tail_off+spec->relr[i]);
        relr_off=img_append(img,relr,(uint64_t)i*8U);
    } else {
        relr_off=0;
    }

    if (!spec->no_dynamic) {
        /* Exact-sized table: init rejects a DT_NULL that never appears
         * inside the segment, so there are no reserved slots. */
        dyn_count=2; /* DT_STRTAB + DT_STRSZ */
        if (spec->nsyms)
            dyn_count+=2;
        if (spec->with_hash)
            dyn_count+=1;
        if (spec->soname)
            dyn_count+=1;
        dyn_count+=needed_count;
        if (spec->nrelas)
            dyn_count+=3;
        if (spec->njmprelas)
            dyn_count+=3;
        if (spec->extra_tag)
            dyn_count+=1;
        if (spec->nrelr)
            dyn_count+=2;
        if (spec->with_null)
            dyn_count+=1;

        dyn_off=img_append(img,0,dyn_count*16);
        cursor=dyn_off;
        dyn_put(img,&cursor,5,strtab_off);
        dyn_put(img,&cursor,10,strtab_len);
        if (spec->nsyms) {
            dyn_put(img,&cursor,6,symtab_off);
            dyn_put(img,&cursor,11,24);
        }
        if (spec->with_hash)
            dyn_put(img,&cursor,4,hash_off);
        if (spec->soname)
            dyn_put(img,&cursor,14,soname_index);
        for (uint32_t i=0; i<needed_count; ++i)
            dyn_put(img,&cursor,1,needed_index[i]);
        if (spec->nrelas) {
            dyn_put(img,&cursor,7,rela_off);
            dyn_put(img,&cursor,8,(uint64_t)spec->nrelas*24U);
            dyn_put(img,&cursor,9,spec->relaent?spec->relaent:24);
        }
        if (spec->njmprelas) {
            dyn_put(img,&cursor,23,jmprel_off);
            dyn_put(img,&cursor,2,(uint64_t)spec->njmprelas*24U);
            if (!spec->omit_pltrel)
                dyn_put(img,&cursor,20,7); /* DT_PLTREL = DT_RELA */
        }
        if (spec->extra_tag)
            dyn_put(img,&cursor,spec->extra_tag,spec->extra_value);
        if (spec->nrelr) {
            dyn_put(img,&cursor,36,relr_off);      /* DT_RELR */
            dyn_put(img,&cursor,35,(uint64_t)spec->nrelr*8U); /* RELRSZ */
        }
        if (spec->with_null)
            dyn_put(img,&cursor,0,0);
    }

    {
        struct zeroos_elf64_phdr *load=img_add_phdr(img,
            ZEROOS_ELF_PT_LOAD);
        load->flags=ZEROOS_ELF_PF_R|ZEROOS_ELF_PF_X;
        load->offset=0;
        load->virtual_address=0;
        load->file_size=img->size;
        load->memory_size=img->size;
        load->alignment=0x1000U;
        if (!spec->no_dynamic) {
            struct zeroos_elf64_phdr *dynamic=img_add_phdr(img,
                ZEROOS_ELF_PT_DYNAMIC);
            dynamic->offset=dyn_off;
            dynamic->virtual_address=dyn_off;
            dynamic->file_size=cursor-dyn_off;
            dynamic->flags=ZEROOS_ELF_PF_R|ZEROOS_ELF_PF_W;
        }
    }

    img->bytes[0]=0x7f; img->bytes[1]='E'; img->bytes[2]='L';
    img->bytes[3]='F'; img->bytes[4]=2; img->bytes[5]=1;
    img->bytes[6]=1;
    put_u16(img->bytes+16,ZEROOS_ELF_ET_DYN);
    put_u16(img->bytes+18,ZEROOS_ELF_EM_X86_64);
    put_u32(img->bytes+20,1);
    put_u64(img->bytes+32,64);
    put_u16(img->bytes+52,64);
    put_u16(img->bytes+54,56);
    put_u16(img->bytes+56,(uint16_t)img->phnum);
}

static int init_module(struct dyn_module *m, struct image *img) {
    return dyn_module_init(m,(uint64_t)(uintptr_t)img->bytes,
                           (uint64_t)(uintptr_t)img->bytes+64,
                           img->phnum);
}

/* ---- tests --------------------------------------------------------- */

static const struct sym_spec base_syms[] = {
    { NULL,       0,          0,      0 , 0 },
    { "target",   (1U<<4)|3,  1,      0x200 , 0},   /* GLOBAL defined */
    { "wmissing", (2U<<4)|0,  0,      0 , 0},       /* WEAK undefined */
    { "gone",     (1U<<4)|0,  0,      0 , 0},       /* GLOBAL undefined */
    { "absval",   (1U<<4)|0,  0xfff1, 0x9999 , 0},  /* SHN_ABS */
};

static void test_hash(void) {
    CHECK(dyn_elf_hash("")==0);
    CHECK(dyn_elf_hash("a")==97);
    CHECK(dyn_elf_hash("abc")==26499);
}

static void test_init(void) {
    struct image img;
    struct dyn_module m;
    struct module_spec spec;
    static const struct rela_spec rel_table[] = {
        { 0x100, 0, ZEROOS_R_X86_64_RELATIVE, 0x50 },
    };
    static const struct rela_spec jmp_table[] = {
        { 0x108, 1, ZEROOS_R_X86_64_JUMP_SLOT, 999 },
    };

    /* valid library: soname, symbols, hash, RELA + JMPREL */
    memset(&spec,0,sizeof(spec));
    spec.soname="liba.so";
    spec.syms=base_syms;
    spec.nsyms=5;
    spec.relas=rel_table; spec.nrelas=1;
    spec.jmprelas=jmp_table; spec.njmprelas=1;
    spec.with_hash=1;
    spec.with_null=1;
    build_module(&img,&spec);
    CHECK(init_module(&m,&img)==DYN_EXIT_OK);
    CHECK(m.has_dynamic==1);
    CHECK(m.segment_count==1);
    CHECK(m.soname_offset==1);
    CHECK(m.needed_count==0);
    CHECK(m.rela!=0 && m.jmprel!=0);

    /* DT_REL rejected */
    memset(&spec,0,sizeof(spec));
    spec.with_null=1;
    spec.extra_tag=17;
    spec.extra_value=0;
    build_module(&img,&spec);
    CHECK(init_module(&m,&img)==DYN_EXIT_PARSE);

    /* dynamic segment without DT_NULL rejected */
    memset(&spec,0,sizeof(spec));
    spec.syms=base_syms;
    spec.nsyms=5;
    spec.with_null=0;
    build_module(&img,&spec);
    CHECK(init_module(&m,&img)==DYN_EXIT_PARSE);

    /* wrong DT_RELAENT rejected */
    memset(&spec,0,sizeof(spec));
    spec.relas=rel_table; spec.nrelas=1;
    spec.relaent=16;
    spec.with_null=1;
    build_module(&img,&spec);
    CHECK(init_module(&m,&img)==DYN_EXIT_PARSE);

    /* DT_JMPREL without DT_PLTREL rejected */
    memset(&spec,0,sizeof(spec));
    spec.jmprelas=jmp_table; spec.njmprelas=1;
    spec.omit_pltrel=1;
    spec.with_null=1;
    build_module(&img,&spec);
    CHECK(init_module(&m,&img)==DYN_EXIT_PARSE);

    /* self-contained image without PT_DYNAMIC is legal */
    memset(&spec,0,sizeof(spec));
    spec.no_dynamic=1;
    build_module(&img,&spec);
    CHECK(init_module(&m,&img)==DYN_EXIT_OK);
    CHECK(m.has_dynamic==0);
}

static const struct sym_spec dup_undef_syms[] = {
    { NULL, 0, 0, 0 , 0 },
    { "dup", (1U<<4)|0, 0, 0 , 0 },
};
static const struct sym_spec dup_a_syms[] = {
    { NULL, 0, 0, 0 , 0 },
    { "dup", (1U<<4)|3, 1, 0x111 , 0 },
};
static const struct sym_spec dup_b_syms[] = {
    { NULL, 0, 0, 0 , 0 },
    { "dup", (1U<<4)|3, 1, 0x222 , 0 },
};

static void test_lookup(void) {
    struct image img_a, img_u, img_da, img_db;
    struct dyn_module a, u, da, db;
    struct dyn_module scope[2];
    struct module_spec spec;
    uint64_t value=0;
    uint64_t base_a, base_da, base_db;

    /* base module: defined, SHN_ABS, missing */
    memset(&spec,0,sizeof(spec));
    spec.syms=base_syms;
    spec.nsyms=5;
    spec.with_hash=1;
    spec.with_null=1;
    build_module(&img_a,&spec);
    CHECK(init_module(&a,&img_a)==DYN_EXIT_OK);
    base_a=(uint64_t)(uintptr_t)img_a.bytes;

    CHECK(dyn_lookup(&a,1,"target",&value)==DYN_EXIT_OK);
    CHECK(value==base_a+0x200);
    CHECK(dyn_lookup(&a,1,"absval",&value)==DYN_EXIT_OK);
    CHECK(value==0x9999);
    CHECK(dyn_lookup(&a,1,"nope",&value)==DYN_EXIT_SYMBOL);

    /* three modules sharing the name "dup": undefined holder, 0x111, 0x222 */
    memset(&spec,0,sizeof(spec));
    spec.syms=dup_undef_syms;
    spec.nsyms=2;
    spec.with_hash=1;
    spec.with_null=1;
    build_module(&img_u,&spec);
    CHECK(init_module(&u,&img_u)==DYN_EXIT_OK);

    memset(&spec,0,sizeof(spec));
    spec.syms=dup_a_syms;
    spec.nsyms=2;
    spec.with_hash=1;
    spec.with_null=1;
    build_module(&img_da,&spec);
    CHECK(init_module(&da,&img_da)==DYN_EXIT_OK);
    base_da=(uint64_t)(uintptr_t)img_da.bytes;

    memset(&spec,0,sizeof(spec));
    spec.syms=dup_b_syms;
    spec.nsyms=2;
    spec.with_hash=1;
    spec.with_null=1;
    build_module(&img_db,&spec);
    CHECK(init_module(&db,&img_db)==DYN_EXIT_OK);
    base_db=(uint64_t)(uintptr_t)img_db.bytes;

    /* scope order: the first module that defines the name wins */
    scope[0]=da; scope[1]=db;
    CHECK(dyn_lookup(scope,2,"dup",&value)==DYN_EXIT_OK);
    CHECK(value==base_da+0x111);
    scope[0]=db; scope[1]=da;
    CHECK(dyn_lookup(scope,2,"dup",&value)==DYN_EXIT_OK);
    CHECK(value==base_db+0x222);

    /* an UNDEF entry falls through to the next module */
    scope[0]=u; scope[1]=db;
    CHECK(dyn_lookup(scope,2,"dup",&value)==DYN_EXIT_OK);
    CHECK(value==base_db+0x222);
}

static void test_needed(void) {
    struct image img_main, img_liba, img_libb;
    struct dyn_module main_m, liba, libb;
    struct dyn_module scope[2];
    struct module_spec spec;

    /* main needs liba.so; liba (soname liba.so) needs libb.so;
     * libb carries soname libb.so -> whole graph satisfied. */
    memset(&spec,0,sizeof(spec));
    spec.needed[0]="liba.so";
    spec.with_null=1;
    build_module(&img_main,&spec);
    CHECK(init_module(&main_m,&img_main)==DYN_EXIT_OK);
    CHECK(main_m.needed_count==1);

    memset(&spec,0,sizeof(spec));
    spec.soname="liba.so";
    spec.needed[0]="libb.so";
    spec.with_null=1;
    build_module(&img_liba,&spec);
    CHECK(init_module(&liba,&img_liba)==DYN_EXIT_OK);

    memset(&spec,0,sizeof(spec));
    spec.soname="libb.so";
    spec.with_null=1;
    build_module(&img_libb,&spec);
    CHECK(init_module(&libb,&img_libb)==DYN_EXIT_OK);

    scope[0]=liba; scope[1]=libb;
    CHECK(dyn_check_needed(&main_m,scope,2,2)==DYN_EXIT_OK);

    /* a dependency no preload provides fails closed */
    memset(&spec,0,sizeof(spec));
    spec.needed[0]="libx.so";
    spec.with_null=1;
    build_module(&img_main,&spec);
    CHECK(init_module(&main_m,&img_main)==DYN_EXIT_OK);
    CHECK(dyn_check_needed(&main_m,scope,2,2)==DYN_EXIT_NEEDED);
}

static void test_apply(void) {
    struct image img;
    struct dyn_module m;
    struct module_spec spec;
    uint64_t base;
    static const struct rela_spec good_relas[] = {
        { 0x100, 0, ZEROOS_R_X86_64_RELATIVE, 0x50 },
        { 0x108, 1, ZEROOS_R_X86_64_GLOB_DAT, 0 },
        { 0x110, 4, ZEROOS_R_X86_64_64, 0x10 },
        { 0x118, 0, ZEROOS_R_X86_64_32, 0x42 },
        { 0x11c, 0, ZEROOS_R_X86_64_32S, -5 },
        { 0x120, 2, ZEROOS_R_X86_64_GLOB_DAT, 0 },
    };
    static const struct rela_spec good_jmp[] = {
        { 0x128, 1, ZEROOS_R_X86_64_JUMP_SLOT, 999 },
    };
    static const struct rela_spec tls_relas[] = {
        { 0x300, 0, 18, 0 },
    };
    static const struct rela_spec outside_relas[] = {
        { 0x9000, 0, ZEROOS_R_X86_64_RELATIVE, 0 },
    };
    static const struct rela_spec undef_relas[] = {
        { 0x100, 3, ZEROOS_R_X86_64_GLOB_DAT, 0 },
    };
    static const struct rela_spec wide_relas[] = {
        { 0x100, 1, ZEROOS_R_X86_64_32, 0 },
    };

    /* full success set in one table */
    memset(&spec,0,sizeof(spec));
    spec.syms=base_syms;
    spec.nsyms=5;
    spec.relas=good_relas; spec.nrelas=6;
    spec.jmprelas=good_jmp; spec.njmprelas=1;
    spec.with_hash=1;
    spec.with_null=1;
    build_module(&img,&spec);
    CHECK(init_module(&m,&img)==DYN_EXIT_OK);
    base=(uint64_t)(uintptr_t)img.bytes;
    CHECK(dyn_apply_relocations(&m,&m,1)==DYN_EXIT_OK);
    CHECK(rd64(img.bytes+0x100)==base+0x50);
    CHECK(rd64(img.bytes+0x108)==base+0x200);
    CHECK(rd64(img.bytes+0x110)==0x9999ULL+0x10);
    CHECK(rd32(img.bytes+0x118)==0x42U);
    CHECK(rd32(img.bytes+0x11c)==(uint32_t)-5);
    CHECK(rd64(img.bytes+0x120)==0);           /* weak undef -> 0 */
    CHECK(rd64(img.bytes+0x128)==base+0x200);  /* JUMP_SLOT ignores addend */

    /* v2: TPOFF64 applies against the static-TLS block: symbol 0 means
     * "this module's block", so the stored value is tpoff[id]+addend. */
    memset(&spec,0,sizeof(spec));
    spec.syms=base_syms;
    spec.nsyms=5;
    spec.relas=tls_relas; spec.nrelas=1;
    spec.with_hash=1;
    spec.with_null=1;
    build_module(&img,&spec);
    CHECK(init_module(&m,&img)==DYN_EXIT_OK);
    {
        static const int64_t tpoff[2]={-0x100,-0x200};
        dyn_tls_init(0x70000000ULL,2,tpoff);
        m.module_id=2; /* library slot: tpoff[1] == -0x200 */
    }
    CHECK(dyn_apply_relocations(&m,&m,1)==DYN_EXIT_OK);
    CHECK(rd64(img.bytes+0x300)==(uint64_t)(int64_t)-0x200);

    /* target outside the module's PT_LOAD rejected */
    memset(&spec,0,sizeof(spec));
    spec.relas=outside_relas; spec.nrelas=1;
    spec.with_null=1;
    build_module(&img,&spec);
    CHECK(init_module(&m,&img)==DYN_EXIT_OK);
    CHECK(dyn_apply_relocations(&m,&m,1)==DYN_EXIT_RANGE);

    /* strong undefined symbol rejected */
    memset(&spec,0,sizeof(spec));
    spec.syms=base_syms;
    spec.nsyms=5;
    spec.relas=undef_relas; spec.nrelas=1;
    spec.with_hash=1;
    spec.with_null=1;
    build_module(&img,&spec);
    CHECK(init_module(&m,&img)==DYN_EXIT_OK);
    CHECK(dyn_apply_relocations(&m,&m,1)==DYN_EXIT_SYMBOL);

    /* 32-bit relocation of a host pointer cannot fit */
    memset(&spec,0,sizeof(spec));
    spec.syms=base_syms;
    spec.nsyms=5;
    spec.relas=wide_relas; spec.nrelas=1;
    spec.with_hash=1;
    spec.with_null=1;
    build_module(&img,&spec);
    CHECK(init_module(&m,&img)==DYN_EXIT_OK);
    CHECK(dyn_apply_relocations(&m,&m,1)==DYN_EXIT_RANGE);

    /* no PT_DYNAMIC: apply is a no-op success, scope still required */
    memset(&spec,0,sizeof(spec));
    spec.no_dynamic=1;
    build_module(&img,&spec);
    CHECK(init_module(&m,&img)==DYN_EXIT_OK);
    CHECK(dyn_apply_relocations(&m,&m,1)==DYN_EXIT_OK);
    CHECK(dyn_apply_relocations(&m,&m,0)==DYN_EXIT_RELOC);
}

/* v2 relocation coverage: DT_RELR compaction, R_X86_64_COPY, and the
 * TLSDESC descriptor pair (DYNAMIC_LINKING.md section 8).  Absolute
 * reloc targets depend on the built tail, so they are patched into the
 * image after build_module and before init_module. */
static void test_v2_apply(void) {
    static struct image img;
    static struct dyn_module m;
    static struct module_spec spec;
    static struct sym_spec v2_syms[2];
    static const uint64_t relr_spec[2] = { 0, 8 }; /* tail-relative */
    static struct rela_spec one_rela[1];
    uint64_t base;

    /* --- DT_RELR: even base + bitmap run covering two slots --- */
    v2_syms[0]=(struct sym_spec){ NULL, 0, 0, 0, 0 };
    v2_syms[1]=(struct sym_spec){ "payload", (1U<<4)|3, 1, 0, 0 };
    memset(&spec,0,sizeof(spec));
    spec.syms=v2_syms;
    spec.nsyms=2;
    spec.with_hash=1;
    spec.with_null=1;
    spec.relr=relr_spec;
    spec.nrelr=2;
    spec.tail_bytes=64;
    build_module(&img,&spec);
    CHECK(init_module(&m,&img)==DYN_EXIT_OK);
    CHECK(m.relr!=0 && m.relrsz==16);
    base=(uint64_t)(uintptr_t)img.bytes;
    put_u64(img.bytes+img.tail_off+0,0x10); /* addends in place */
    put_u64(img.bytes+img.tail_off+8,0x20);
    CHECK(dyn_apply_relocations(&m,&m,1)==DYN_EXIT_OK);
    CHECK(rd64(img.bytes+img.tail_off+0)==base+0x10);
    CHECK(rd64(img.bytes+img.tail_off+8)==base+0x20);

    /* --- R_X86_64_COPY: st_size bytes copied from the definition --- */
    memset(&spec,0,sizeof(spec));
    spec.syms=v2_syms;
    spec.nsyms=2;
    spec.with_hash=1;
    spec.with_null=1;
    spec.tail_bytes=64;
    one_rela[0]=(struct rela_spec){ 0, 1, ZEROOS_R_X86_64_COPY, 0 };
    spec.relas=one_rela;
    spec.nrelas=1;
    build_module(&img,&spec);
    CHECK(init_module(&m,&img)==DYN_EXIT_OK);
    /* definition:8 bytes at tail+32; patch sym value/size and the
     * relocation target (both absolute) now that the tail is known.
     * m.symtab / m.rela are runtime addresses: subtract the base. */
    {
        uint64_t img_base=(uint64_t)(uintptr_t)img.bytes;
        put_u64(img.bytes+(m.symtab-img_base)+24+8,img.tail_off+32);
        put_u64(img.bytes+(m.symtab-img_base)+24+16,8);
        put_u64(img.bytes+(m.rela-img_base),img.tail_off);
    }
    put_u64(img.bytes+img.tail_off+32,0x0123456789abcdefULL);
    CHECK(dyn_apply_relocations(&m,&m,1)==DYN_EXIT_OK);
    CHECK(rd64(img.bytes+img.tail_off)==0x0123456789abcdefULL);

    /* --- TLSDESC: descriptor {resolver, tp-offset} --- */
    memset(&spec,0,sizeof(spec));
    spec.syms=v2_syms;
    spec.nsyms=2;
    spec.with_hash=1;
    spec.with_null=1;
    spec.tail_bytes=64;
    one_rela[0]=(struct rela_spec){ 0, 0, ZEROOS_R_X86_64_TLSDESC, 0 };
    spec.relas=one_rela;
    spec.nrelas=1;
    build_module(&img,&spec);
    CHECK(init_module(&m,&img)==DYN_EXIT_OK);
    {
        static const int64_t tpoff[1]={-0x40};
        dyn_tls_init(0x70000000ULL,1,tpoff);
        m.module_id=1;
    }
    {
        uint64_t img_base=(uint64_t)(uintptr_t)img.bytes;
        put_u64(img.bytes+(m.rela-img_base),img.tail_off);
    }
    CHECK(dyn_apply_relocations(&m,&m,1)==DYN_EXIT_OK);
    CHECK(rd64(img.bytes+img.tail_off+0)==
          (uint64_t)(uintptr_t)&dyn_tlsdesc_resolver);
    CHECK(rd64(img.bytes+img.tail_off+8)==(uint64_t)(int64_t)-0x40);
}

int main(void) {
    test_hash();
    test_init();
    test_lookup();
    test_needed();
    test_apply();
    test_v2_apply();
    if (failures)
        fprintf(stderr,"loader_reloc_test: %u/%u checks failed\n",
                failures,checks);
    else
        printf("loader_reloc_test: %u checks passed\n",checks);
    return failures ? 1 : 0;
}
