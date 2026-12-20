/* Host tests for the SPAWN2 validation and bootstrap module
 * (kernel/elf_dynamic.c).  Images are synthesized byte-for-byte so every
 * malformed-input branch of the fail-closed contract is reachable
 * (DYNAMIC_LINKING.md section 9). */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "elf_dynamic.h"
#include "syscall.h"

static unsigned checks;
static unsigned failures;

#define CHECK(condition) do { \
    ++checks; \
    if (!(condition)) { \
        ++failures; \
        fprintf(stderr,"FAIL %s:%d: %s\n",__FILE__,__LINE__,#condition); \
    } \
} while (0)

/* ---- synthetic image builder ------------------------------------- */

#define IMG_CAP 4096U
#define IMG_MAX_PHDRS 8U

struct image {
    uint8_t bytes[IMG_CAP];
    uint64_t size;
    uint32_t phnum;
    uint16_t type;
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

static void img_init(struct image *img, uint16_t type) {
    memset(img,0,sizeof(*img));
    img->type=type;
    img->size=64U+IMG_MAX_PHDRS*56U; /* ehdr + fixed phdr table */
}

static struct zeroos_elf64_phdr *img_add_phdr(struct image *img,
                                              uint32_t type) {
    struct zeroos_elf64_phdr *phdr;
    if (img->phnum>=IMG_MAX_PHDRS)
        return 0;
    phdr=(struct zeroos_elf64_phdr *)(void *)
        (img->bytes+64U+(uint64_t)img->phnum*56U);
    memset(phdr,0,sizeof(*phdr));
    phdr->type=type;
    ++img->phnum;
    return phdr;
}

static uint64_t img_cursor(const struct image *img) {
    return img->size;
}

static uint64_t img_append(struct image *img, const void *data,
                           uint64_t length) {
    uint64_t offset=img->size;
    if (offset+length>IMG_CAP)
        return ~0ULL;
    if (data)
        memcpy(img->bytes+offset,data,length);
    else
        memset(img->bytes+offset,0,(size_t)length);
    img->size+=length;
    return offset;
}

/* Single R+X PT_LOAD covering the whole image at link-time vaddr 0. */
static void img_finish(struct image *img, uint64_t entry) {
    struct zeroos_elf64_phdr *load=img_add_phdr(img,ZEROOS_ELF_PT_LOAD);
    struct zeroos_elf64_ehdr *header=(struct zeroos_elf64_ehdr *)(void *)
        img->bytes;
    load->flags=ZEROOS_ELF_PF_R|ZEROOS_ELF_PF_X;
    load->offset=0;
    load->virtual_address=0;
    load->file_size=img->size;
    load->memory_size=img->size;
    load->alignment=0x1000U;
    (void)header;
    img->bytes[0]=0x7f; img->bytes[1]='E'; img->bytes[2]='L';
    img->bytes[3]='F'; img->bytes[4]=2; img->bytes[5]=1;
    img->bytes[6]=1;
    put_u16(img->bytes+16,img->type);
    put_u16(img->bytes+18,ZEROOS_ELF_EM_X86_64);
    put_u32(img->bytes+20,1);
    put_u64(img->bytes+24,entry);
    put_u64(img->bytes+32,64);          /* e_phoff */
    put_u16(img->bytes+52,64);          /* e_ehsize */
    put_u16(img->bytes+54,56);          /* e_phentsize */
    put_u16(img->bytes+56,(uint16_t)img->phnum);
}

static int add_interp(struct image *img, const char *path) {
    struct zeroos_elf64_phdr *phdr;
    uint64_t offset;
    uint64_t length=strlen(path)+1U;
    offset=img_append(img,path,length);
    if (offset==~0ULL)
        return -1;
    phdr=img_add_phdr(img,ZEROOS_ELF_PT_INTERP);
    if (!phdr)
        return -1;
    phdr->offset=offset;
    phdr->file_size=length;
    phdr->virtual_address=offset;
    return 0;
}

static int add_phdr_segment(struct image *img) {
    struct zeroos_elf64_phdr *phdr=img_add_phdr(img,ZEROOS_ELF_PT_PHDR);
    if (!phdr)
        return -1;
    phdr->offset=64;
    phdr->virtual_address=64;
    phdr->file_size=(uint64_t)img->phnum*56U; /* updated in add_dynamic */
    phdr->flags=ZEROOS_ELF_PF_R;
    return 0;
}

static uint64_t dyn_begin(struct image *img) {
    return img_cursor(img);
}

static void dyn_entry(struct image *img, int64_t tag, uint64_t value) {
    uint64_t offset=img_append(img,0,16);
    put_u64(img->bytes+offset,(uint64_t)tag);
    put_u64(img->bytes+offset+8,value);
}

static int add_dynamic(struct image *img, uint64_t offset) {
    struct zeroos_elf64_phdr *phdr;
    uint64_t bytes=img->size-offset;
    phdr=img_add_phdr(img,ZEROOS_ELF_PT_DYNAMIC);
    if (!phdr)
        return -1;
    phdr->offset=offset;
    phdr->virtual_address=offset;
    phdr->file_size=bytes;
    phdr->flags=ZEROOS_ELF_PF_R|ZEROOS_ELF_PF_W;
    return 0;
}

/* Content region helpers: everything lands in the single PT_LOAD. */
static uint64_t add_bytes(struct image *img, const void *data,
                          uint64_t length) {
    return img_append(img,data,length);
}

/* ---- PT_INTERP path validation ----------------------------------- */

static void test_interp_path(void) {
    struct image img;
    char path[ZEROOS_DYN_NAME_MAX];

    img_init(&img,ZEROOS_ELF_ET_DYN);
    CHECK(add_interp(&img,"/lib/ld-zeroos.so")==0);
    img_finish(&img,0x1000);
    CHECK(elf_dynamic_interp_path(img.bytes,img.size,path,sizeof(path))==0);
    CHECK(strcmp(path,"/lib/ld-zeroos.so")==0);

    /* relative path */
    img_init(&img,ZEROOS_ELF_ET_DYN);
    CHECK(add_interp(&img,"lib/ld.so")==0);
    img_finish(&img,0x1000);
    CHECK(elf_dynamic_interp_path(img.bytes,img.size,path,sizeof(path))!=0);

    /* payload without a trailing NUL */
    img_init(&img,ZEROOS_ELF_ET_DYN);
    {
        struct zeroos_elf64_phdr *phdr;
        uint64_t offset=add_bytes(&img,"/lib/ld.soX",11);
        phdr=img_add_phdr(&img,ZEROOS_ELF_PT_INTERP);
        phdr->offset=offset; phdr->file_size=11;
        phdr->virtual_address=offset;
    }
    img_finish(&img,0x1000);
    CHECK(elf_dynamic_interp_path(img.bytes,img.size,path,sizeof(path))!=0);

    /* embedded NUL before the terminator */
    img_init(&img,ZEROOS_ELF_ET_DYN);
    {
        struct zeroos_elf64_phdr *phdr;
        uint64_t offset=add_bytes(&img,"/lib\0ld.so",10);
        phdr=img_add_phdr(&img,ZEROOS_ELF_PT_INTERP);
        phdr->offset=offset; phdr->file_size=10;
        phdr->virtual_address=offset;
    }
    img_finish(&img,0x1000);
    CHECK(elf_dynamic_interp_path(img.bytes,img.size,path,sizeof(path))!=0);

    /* empty component */
    img_init(&img,ZEROOS_ELF_ET_DYN);
    CHECK(add_interp(&img,"/lib//ld.so")==0);
    img_finish(&img,0x1000);
    CHECK(elf_dynamic_interp_path(img.bytes,img.size,path,sizeof(path))!=0);

    /* dot components */
    img_init(&img,ZEROOS_ELF_ET_DYN);
    CHECK(add_interp(&img,"/lib/./ld.so")==0);
    img_finish(&img,0x1000);
    CHECK(elf_dynamic_interp_path(img.bytes,img.size,path,sizeof(path))!=0);

    img_init(&img,ZEROOS_ELF_ET_DYN);
    CHECK(add_interp(&img,"/lib/../ld.so")==0);
    img_finish(&img,0x1000);
    CHECK(elf_dynamic_interp_path(img.bytes,img.size,path,sizeof(path))!=0);

    /* trailing slash */
    img_init(&img,ZEROOS_ELF_ET_DYN);
    CHECK(add_interp(&img,"/lib/") ==0);
    img_finish(&img,0x1000);
    CHECK(elf_dynamic_interp_path(img.bytes,img.size,path,sizeof(path))!=0);

    /* control byte */
    img_init(&img,ZEROOS_ELF_ET_DYN);
    CHECK(add_interp(&img,"/lib/\x01ld")==0);
    img_finish(&img,0x1000);
    CHECK(elf_dynamic_interp_path(img.bytes,img.size,path,sizeof(path))!=0);

    /* no PT_INTERP at all */
    img_init(&img,ZEROOS_ELF_ET_DYN);
    img_finish(&img,0x1000);
    CHECK(elf_dynamic_interp_path(img.bytes,img.size,path,sizeof(path))!=0);

    /* two PT_INTERP segments */
    img_init(&img,ZEROOS_ELF_ET_DYN);
    CHECK(add_interp(&img,"/lib/a.so")==0);
    CHECK(add_interp(&img,"/lib/b.so")==0);
    img_finish(&img,0x1000);
    CHECK(elf_dynamic_interp_path(img.bytes,img.size,path,sizeof(path))!=0);
}

/* ---- dynamic section parsing ------------------------------------- */

/* Valid main image: PT_INTERP + PT_PHDR + PT_DYNAMIC with one NEEDED,
 * DT_HASH, and a RELA/GLOB_DAT pair plus a JMPREL/JUMP_SLOT table. */
static void build_valid_main(struct image *img) {
    static const char strtab[]="\0libdynstub.so\0target\0";
    uint64_t dyn_off;
    uint64_t strtab_off;
    uint64_t symtab_off;
    uint64_t hash_off;
    uint64_t rela_off;
    uint64_t jmprel_off;
    uint32_t hash[16];

    img_init(img,ZEROOS_ELF_ET_DYN);
    CHECK(add_interp(img,"/lib/ld-zeroos.so")==0);
    CHECK(add_phdr_segment(img)==0);
    strtab_off=add_bytes(img,strtab,sizeof(strtab));
    /* symbol 0 (undef), symbol 1 defined "target", symbol 2 undef */
    {
        uint8_t sym[72];
        memset(sym,0,sizeof(sym));
        put_u32(sym+24+0,15);       /* st_name -> "target" */
        sym[24+4]=(uint8_t)(1U<<4); /* STB_GLOBAL */
        put_u16(sym+24+6,1);        /* st_shndx != 0 */
        put_u64(sym+24+8,0x1230);
        put_u32(sym+48+0,15);       /* undefined "target" reference */
        sym[48+4]=(uint8_t)(1U<<4);
        symtab_off=add_bytes(img,sym,72);
    }
    memset(hash,0,sizeof(hash));
    hash[0]=4;  /* nbucket */
    hash[1]=3;  /* nchain */
    hash[2+2]=1; /* bucket[2] -> symbol 1 */
    hash_off=add_bytes(img,hash,sizeof(hash));
    {
        uint8_t rela[24];
        memset(rela,0,sizeof(rela));
        put_u64(rela,0x3000);                  /* r_offset */
        put_u64(rela+8,((uint64_t)2U<<32)|6U); /* GLOB_DAT, sym 2 */
        put_u64(rela+16,0x40);
        rela_off=add_bytes(img,rela,24);
    }
    {
        uint8_t rela[24];
        memset(rela,0,sizeof(rela));
        put_u64(rela,0x3100);
        put_u64(rela+8,((uint64_t)1U<<32)|7U); /* JUMP_SLOT, sym 1 */
        jmprel_off=add_bytes(img,rela,24);
    }
    dyn_off=dyn_begin(img);
    dyn_entry(img,1,1);                 /* DT_NEEDED -> strtab+1 */
    dyn_entry(img,4,hash_off);          /* DT_HASH */
    dyn_entry(img,5,strtab_off);        /* DT_STRTAB */
    dyn_entry(img,6,symtab_off);        /* DT_SYMTAB */
    dyn_entry(img,7,rela_off);          /* DT_RELA */
    dyn_entry(img,8,24);                /* DT_RELASZ */
    dyn_entry(img,9,24);                /* DT_RELAENT */
    dyn_entry(img,10,sizeof(strtab));   /* DT_STRSZ */
    dyn_entry(img,11,24);               /* DT_SYMENT */
    dyn_entry(img,20,7);                /* DT_PLTREL = RELA */
    dyn_entry(img,23,jmprel_off);       /* DT_JMPREL */
    dyn_entry(img,2,24);                /* DT_PLTRELSZ */
    dyn_entry(img,0,0);                 /* DT_NULL */
    CHECK(add_dynamic(img,dyn_off)==0);
    img_finish(img,0x1000);
}

static void test_parse_main(void) {
    struct image img;
    struct zeroos_dyn_info info;

    build_valid_main(&img);
    CHECK(elf_dynamic_parse(img.bytes,img.size,ZEROOS_DYN_POLICY_MAIN,
                            &info)==0);
    CHECK(info.has_dynamic==1);
    CHECK(info.needed_count==1);
    CHECK(strcmp(info.needed[0],"libdynstub.so")==0);
    CHECK(info.hash!=0 && info.symtab!=0 && info.strtab!=0);
    CHECK(info.relasz==24 && info.pltrelsz==24);
    CHECK(info.has_soname==0);

    /* missing PT_PHDR */
    build_valid_main(&img);
    {
        struct zeroos_elf64_phdr *phdrs=
            (struct zeroos_elf64_phdr *)(void *)(img.bytes+64);
        for (uint32_t i=0; i<img.phnum; ++i)
            if (phdrs[i].type==ZEROOS_ELF_PT_PHDR)
                phdrs[i].type=0; /* became PT_NULL */
    }
    CHECK(elf_dynamic_parse(img.bytes,img.size,ZEROOS_DYN_POLICY_MAIN,
                            &info)!=0);

    /* missing PT_INTERP */
    build_valid_main(&img);
    {
        struct zeroos_elf64_phdr *phdrs=
            (struct zeroos_elf64_phdr *)(void *)(img.bytes+64);
        for (uint32_t i=0; i<img.phnum; ++i)
            if (phdrs[i].type==ZEROOS_ELF_PT_INTERP)
                phdrs[i].type=0;
    }
    CHECK(elf_dynamic_parse(img.bytes,img.size,ZEROOS_DYN_POLICY_MAIN,
                            &info)!=0);

    /* main without PT_DYNAMIC is allowed (self-contained PIE) */
    img_init(&img,ZEROOS_ELF_ET_DYN);
    CHECK(add_interp(&img,"/lib/ld-zeroos.so")==0);
    CHECK(add_phdr_segment(&img)==0);
    img_finish(&img,0x1000);
    CHECK(elf_dynamic_parse(img.bytes,img.size,ZEROOS_DYN_POLICY_MAIN,
                            &info)==0);
    CHECK(info.has_dynamic==0);
}

/* Helper: minimal dynamic image with caller-chosen tags (no PT_INTERP).
 * type/policy covered by the caller. */
static void build_dyn_image(struct image *img, uint16_t etype,
                            const int64_t *tags, const uint64_t *values,
                            uint32_t count, int terminate,
                            const void *extra, uint64_t extra_len,
                            uint64_t *extra_off) {
    uint64_t dyn_off;
    img_init(img,etype);
    if (extra_len) {
        uint64_t off=add_bytes(img,extra,extra_len);
        if (extra_off)
            *extra_off=off;
    }
    dyn_off=dyn_begin(img);
    for (uint32_t i=0; i<count; ++i)
        dyn_entry(img,tags[i],values[i]);
    if (terminate)
        dyn_entry(img,0,0);
    CHECK(add_dynamic(img,dyn_off)==0);
    img_finish(img,0x1000);
}

static void test_reject_tags(void) {
    struct image img;
    struct zeroos_dyn_info info;
    int64_t tags[4];
    uint64_t values[4];

    /* DT_REL rejected */
    tags[0]=17; values[0]=0;
    build_dyn_image(&img,ZEROOS_ELF_ET_DYN,tags,values,1,1,0,0,0);
    CHECK(elf_dynamic_parse(img.bytes,img.size,ZEROOS_DYN_POLICY_MAIN,
                            &info)!=0);

    /* DT_TEXTREL rejected */
    tags[0]=22; values[0]=0;
    build_dyn_image(&img,ZEROOS_ELF_ET_DYN,tags,values,1,1,0,0,0);
    CHECK(elf_dynamic_parse(img.bytes,img.size,ZEROOS_DYN_POLICY_MAIN,
                            &info)!=0);

    /* DT_RELR rejected */
    tags[0]=36; values[0]=0;
    build_dyn_image(&img,ZEROOS_ELF_ET_DYN,tags,values,1,1,0,0,0);
    CHECK(elf_dynamic_parse(img.bytes,img.size,ZEROOS_DYN_POLICY_MAIN,
                            &info)!=0);

    /* dynamic segment without DT_NULL rejected */
    tags[0]=21; values[0]=0; /* DT_DEBUG only */
    build_dyn_image(&img,ZEROOS_ELF_ET_DYN,tags,values,1,0,0,0,0);
    CHECK(elf_dynamic_parse(img.bytes,img.size,ZEROOS_DYN_POLICY_MAIN,
                            &info)!=0);

    /* duplicate DT_STRTAB rejected */
    tags[0]=5; values[0]=0x100;
    tags[1]=5; values[1]=0x200;
    build_dyn_image(&img,ZEROOS_ELF_ET_DYN,tags,values,2,1,0,0,0);
    CHECK(elf_dynamic_parse(img.bytes,img.size,ZEROOS_DYN_POLICY_MAIN,
                            &info)!=0);

    /* DT_NEEDED without DT_STRTAB rejected */
    tags[0]=1; values[0]=0;
    build_dyn_image(&img,ZEROOS_ELF_ET_DYN,tags,values,1,1,0,0,0);
    CHECK(elf_dynamic_parse(img.bytes,img.size,ZEROOS_DYN_POLICY_MAIN,
                            &info)!=0);
}

static void test_reloc_policies(void) {
    struct image img;
    struct zeroos_dyn_info info;
    uint8_t rela[24];
    uint8_t strtab[8];
    uint8_t symtab[24];
    uint32_t hash[8];
    uint64_t strtab_off, symtab_off, hash_off, rela_off, dyn_off;

    memset(strtab,0,sizeof(strtab));
    strtab[0]=0;
    memset(symtab,0,sizeof(symtab));
    memset(hash,0,sizeof(hash));
    hash[0]=1; hash[1]=1;
    memset(rela,0,sizeof(rela));

    /* TLS relocation type rejected for MAIN */
    img_init(&img,ZEROOS_ELF_ET_DYN);
    CHECK(add_interp(&img,"/lib/ld.so")==0);
    CHECK(add_phdr_segment(&img)==0);
    strtab_off=add_bytes(&img,strtab,sizeof(strtab));
    symtab_off=add_bytes(&img,symtab,sizeof(symtab));
    hash_off=add_bytes(&img,hash,sizeof(hash));
    put_u64(rela,0x3000);
    put_u64(rela+8,((uint64_t)1U<<32)|18U); /* R_X86_64_TPOFF64 */
    rela_off=add_bytes(&img,rela,24);
    dyn_off=dyn_begin(&img);
    dyn_entry(&img,4,hash_off);
    dyn_entry(&img,5,strtab_off);
    dyn_entry(&img,6,symtab_off);
    dyn_entry(&img,7,rela_off);
    dyn_entry(&img,8,24);
    dyn_entry(&img,9,24);
    dyn_entry(&img,10,sizeof(strtab));
    dyn_entry(&img,11,24);
    dyn_entry(&img,0,0);
    CHECK(add_dynamic(&img,dyn_off)==0);
    img_finish(&img,0x1000);
    /* v2: static-TLS relocations join the main/library policy set
     * (DYNAMIC_LINKING.md section 8); the interpreter stays RELATIVE
     * only. */
    CHECK(elf_dynamic_parse(img.bytes,img.size,ZEROOS_DYN_POLICY_MAIN,
                            &info)==0);

    /* same image as interpreter: TLS rejected (RELATIVE only) */
    CHECK(elf_dynamic_parse(img.bytes,img.size,
                            ZEROOS_DYN_POLICY_INTERPRETER,&info)!=0);

    /* interpreter accepts RELATIVE without any symbol substrate */
    img_init(&img,ZEROOS_ELF_ET_DYN);
    CHECK(add_phdr_segment(&img)==0);
    put_u64(rela,0x3000);
    put_u64(rela+8,8U); /* RELATIVE */
    put_u64(rela+16,0x40);
    rela_off=add_bytes(&img,rela,24);
    dyn_off=dyn_begin(&img);
    dyn_entry(&img,7,rela_off);
    dyn_entry(&img,8,24);
    dyn_entry(&img,9,24);
    dyn_entry(&img,0,0);
    CHECK(add_dynamic(&img,dyn_off)==0);
    img_finish(&img,0x1000);
    CHECK(elf_dynamic_parse(img.bytes,img.size,
                            ZEROOS_DYN_POLICY_INTERPRETER,&info)==0);

    /* interpreter with DT_NEEDED rejected (self-contained contract) */
    img_init(&img,ZEROOS_ELF_ET_DYN);
    CHECK(add_phdr_segment(&img)==0);
    strtab_off=add_bytes(&img,strtab,sizeof(strtab));
    dyn_off=dyn_begin(&img);
    dyn_entry(&img,5,strtab_off);
    dyn_entry(&img,10,sizeof(strtab));
    dyn_entry(&img,1,1); /* DT_NEEDED -> strtab offset 1 */
    dyn_entry(&img,0,0);
    CHECK(add_dynamic(&img,dyn_off)==0);
    img_finish(&img,0x1000);
    CHECK(elf_dynamic_parse(img.bytes,img.size,
                            ZEROOS_DYN_POLICY_INTERPRETER,&info)!=0);

    /* library: SONAME required */
    img_init(&img,ZEROOS_ELF_ET_DYN);
    CHECK(add_phdr_segment(&img)==0);
    strtab_off=add_bytes(&img,strtab,sizeof(strtab));
    dyn_off=dyn_begin(&img);
    dyn_entry(&img,5,strtab_off);
    dyn_entry(&img,10,sizeof(strtab));
    dyn_entry(&img,0,0);
    CHECK(add_dynamic(&img,dyn_off)==0);
    img_finish(&img,0x1000);
    CHECK(elf_dynamic_parse(img.bytes,img.size,ZEROOS_DYN_POLICY_LIBRARY,
                            &info)!=0);

    /* library ET_EXEC rejected */
    img.type=ZEROOS_ELF_ET_EXEC;
    put_u16(img.bytes+16,img.type);
    CHECK(elf_dynamic_parse(img.bytes,img.size,ZEROOS_DYN_POLICY_LIBRARY,
                            &info)!=0);

    /* library with SONAME + RELATIVE accepted */
    img_init(&img,ZEROOS_ELF_ET_DYN);
    CHECK(add_phdr_segment(&img)==0);
    strtab_off=add_bytes(&img,"liba.so",8);
    put_u64(rela,0x3000);
    put_u64(rela+8,8U);
    rela_off=add_bytes(&img,rela,24);
    dyn_off=dyn_begin(&img);
    dyn_entry(&img,5,strtab_off);
    dyn_entry(&img,7,rela_off);
    dyn_entry(&img,8,24);
    dyn_entry(&img,9,24);
    dyn_entry(&img,10,8);
    dyn_entry(&img,14,0); /* DT_SONAME liba.so */
    dyn_entry(&img,0,0);
    CHECK(add_dynamic(&img,dyn_off)==0);
    img_finish(&img,0x1000);
    CHECK(elf_dynamic_parse(img.bytes,img.size,ZEROOS_DYN_POLICY_LIBRARY,
                            &info)==0);
    CHECK(info.has_soname==1);
    CHECK(strcmp(info.soname,"liba.so")==0);
}

static void test_check_needed(void) {
    struct zeroos_dyn_info main_info;
    struct zeroos_dyn_info libs[2];

    memset(&main_info,0,sizeof(main_info));
    memset(libs,0,sizeof(libs));
    strcpy(main_info.needed[0],"liba.so");
    main_info.needed_count=1;
    libs[0].has_soname=1;
    strcpy(libs[0].soname,"liba.so");
    libs[1].has_soname=1;
    strcpy(libs[1].soname,"libb.so");
    libs[1].needed_count=1;
    strcpy(libs[1].needed[0],"liba.so");

    CHECK(elf_dynamic_check_needed(&main_info,libs,2)==0);

    strcpy(main_info.needed[0],"libmissing.so");
    CHECK(elf_dynamic_check_needed(&main_info,libs,2)!=0);
    strcpy(main_info.needed[0],"liba.so");

    /* a library depending on a sibling is satisfied */
    CHECK(elf_dynamic_check_needed(&main_info,libs,2)==0);

    /* a library depending on nothing preloadable fails */
    strcpy(libs[1].needed[0],"libgone.so");
    CHECK(elf_dynamic_check_needed(&main_info,libs,2)!=0);
}

struct store_record {
    uint64_t address[8];
    uint64_t value[8];
    uint32_t count;
};

static void record_store(void *context, uint64_t address, uint64_t value) {
    struct store_record *record=(struct store_record *)context;
    if (record->count<8) {
        record->address[record->count]=address;
        record->value[record->count]=value;
    }
    ++record->count;
}

static void test_bootstrap(void) {
    struct image img;
    struct store_record record;
    struct zeroos_elf_segment_range ranges[1];
    uint64_t strtab_off, rela_off, dyn_off;
    uint8_t rela[48];
    uint64_t bias=0x7f0000200000ULL;

    /* two RELATIVE relocations applied with bias */
    img_init(&img,ZEROOS_ELF_ET_DYN);
    CHECK(add_phdr_segment(&img)==0);
    strtab_off=add_bytes(&img,"\0",1);
    memset(rela,0,sizeof(rela));
    put_u64(rela,0x100);
    put_u64(rela+8,8U);      /* RELATIVE */
    put_u64(rela+16,0x10);   /* addend */
    put_u64(rela+24,0x110);
    put_u64(rela+24+8,8U);
    put_u64(rela+24+16,-8);  /* negative addend (sign-extended) */
    rela_off=add_bytes(&img,rela,48);
    dyn_off=dyn_begin(&img);
    dyn_entry(&img,5,strtab_off);
    dyn_entry(&img,7,rela_off);
    dyn_entry(&img,8,48);
    dyn_entry(&img,9,24);
    dyn_entry(&img,10,1);
    dyn_entry(&img,0,0);
    CHECK(add_dynamic(&img,dyn_off)==0);
    img_finish(&img,0x1000);

    memset(&record,0,sizeof(record));
    ranges[0].start=bias;
    ranges[0].end=bias+img.size;
    CHECK(elf_dynamic_bootstrap(img.bytes,img.size,bias,ranges,1,
                                record_store,&record)==0);
    CHECK(record.count==2);
    CHECK(record.address[0]==bias+0x100);
    CHECK(record.value[0]==bias+0x10);
    CHECK(record.address[1]==bias+0x110);
    CHECK(record.value[1]==bias+(uint64_t)(int64_t)-8);

    /* target outside the mapped ranges rejected */
    memset(&record,0,sizeof(record));
    ranges[0].start=bias+0x800;
    ranges[0].end=bias+0x900; /* 0x100 not covered */
    CHECK(elf_dynamic_bootstrap(img.bytes,img.size,bias,ranges,1,
                                record_store,&record)!=0);

    /* non-RELATIVE type rejected even post-parse */
    img_init(&img,ZEROOS_ELF_ET_DYN);
    CHECK(add_phdr_segment(&img)==0);
    strtab_off=add_bytes(&img,"\0",1);
    put_u64(rela,0x100);
    put_u64(rela+8,6U); /* GLOB_DAT */
    rela_off=add_bytes(&img,rela,24);
    dyn_off=dyn_begin(&img);
    dyn_entry(&img,5,strtab_off);
    dyn_entry(&img,7,rela_off);
    dyn_entry(&img,8,24);
    dyn_entry(&img,9,24);
    dyn_entry(&img,10,1);
    dyn_entry(&img,0,0);
    CHECK(add_dynamic(&img,dyn_off)==0);
    img_finish(&img,0x1000);
    memset(&record,0,sizeof(record));
    ranges[0].start=bias;
    ranges[0].end=bias+img.size;
    CHECK(elf_dynamic_bootstrap(img.bytes,img.size,bias,ranges,1,
                                record_store,&record)!=0);

    /* no PT_DYNAMIC: bootstrap is a no-op success */
    img_init(&img,ZEROOS_ELF_ET_DYN);
    CHECK(add_phdr_segment(&img)==0);
    img_finish(&img,0x1000);
    memset(&record,0,sizeof(record));
    CHECK(elf_dynamic_bootstrap(img.bytes,img.size,bias,ranges,1,
                                record_store,&record)==0);
    CHECK(record.count==0);
}

int main(void) {
    test_interp_path();
    test_parse_main();
    test_reject_tags();
    test_reloc_policies();
    test_check_needed();
    test_bootstrap();
    if (failures)
        fprintf(stderr,"elf_dynamic_test: %u/%u checks failed\n",
                failures,checks);
    else
        printf("elf_dynamic_test: %u checks passed\n",checks);
    return failures ? 1 : 0;
}
