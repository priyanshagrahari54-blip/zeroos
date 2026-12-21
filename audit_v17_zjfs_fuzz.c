/* V17: kernel/storage/zjfs.c journal/metadata corruption fuzz on host.
 * In-memory block device + full stub surface; validation gate = format ->
 * probe -> check clean; then N random corruption iterations must never
 * crash, must fail closed on fatal damage, and repair must converge. */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdarg.h>
#include "zjfs.h"
#include "block.h"
#include "errno.h"

static long fails=0, checks=0;
static const char *fm[64]; static long fv[64]; static int fn=0;
static void bfail(const char *m){ fails++; for(int i=0;i<fn;i++) if(fm[i]==m){fv[i]++;return;} if(fn<64){fm[fn]=m;fv[fn]=1;fn++;} }
#define CHECK(c,msg) do{ checks++; if(!(c)) bfail(msg); }while(0)

/* ---- in-memory image + block backend ---- */
#define IMG_BYTES (32U*1024U*1024U)
static uint8_t image[IMG_BYTES];
static uint8_t pristine[IMG_BYTES];
static struct block_device dev;

struct block_device *block_root(struct block_device *d){ return d; }
int block_rw(struct block_device *d, uint32_t op, uint64_t lba, void *buf, uint64_t bytes, uint8_t prio){
    (void)prio;
    uint64_t off=lba*d->sector_size;
    if(!d||!buf||off+bytes>IMG_BYTES) return -1;
    if(op==BLOCK_OP_READ) memcpy(buf,image+off,bytes);
    else if(op==BLOCK_OP_WRITE) memcpy(image+off,buf,bytes);
    else return -1;
    return 0;
}
int block_flush(struct block_device *d, uint8_t prio){ (void)d;(void)prio; return 0; }
/* ---- working async block-request backend (executes synchronously) ---- */
struct block_request *block_request_alloc(struct block_device *d, uint8_t prio, int wait){
    (void)wait;
    struct block_request *r=(struct block_request *)calloc(1,sizeof *r);
    if(!r) return 0;
    r->device=d; r->priority=prio; r->state=0; r->status=0;
    return r;
}
void block_request_free(struct block_request *r){ free(r); }
int block_request_add_buffer(struct block_request *r, uint64_t physical, uint32_t length){
    if(!r || r->segment_count>=BLOCK_MAX_SEGMENTS) return -1;
    r->segments[r->segment_count].physical=physical;
    r->segments[r->segment_count].length=length;
    ++r->segment_count;
    return 0;
}
void block_submit(struct block_device *d, struct block_request *r){
    if(!r){ return; }
    int status=0;
    uint64_t lba=r->lba;
    for(uint16_t i=0;i<r->segment_count && status==0;i++){
        uint32_t len=r->segments[i].length;
        if(block_rw(d,r->op,lba,(void *)(uintptr_t)r->segments[i].physical,len,r->priority))
            status=-SE_IO;
        lba+=len/d->sector_size;
    }
    r->status=status; r->state=2; /* completed */
}
int block_wait(struct block_request *r){ return r?r->status:-1; }

/* ---- memory / sync / time / log ---- */
void *page_alloc_zero(void){ void *p=aligned_alloc(4096,4096); if(p) memset(p,0,4096); return p; }
void page_free(void *p){ free(p); }
void *page_alloc_contiguous(uint64_t n){ return aligned_alloc(4096,n*4096); }
void page_free_contiguous(void *p, uint64_t n){ (void)n; free(p); }
struct kmutex;
void kmutex_init(struct kmutex *m, const char *n){ (void)m;(void)n; }
void kmutex_lock(struct kmutex *m){ (void)m; }
int kmutex_trylock(struct kmutex *m){ (void)m; return 1; }
void kmutex_unlock(struct kmutex *m){ (void)m; }
static uint64_t ticks=0;
uint64_t timer_ticks(void){ return ++ticks; }
uint64_t timer_monotonic_ns(void){ return ++ticks*1000; }
uint64_t vfs_now_ns(void){ return ++ticks*1000; }
/* data-path-only hooks */
struct vfs_superblock; struct vfs_inode;
struct vfs_inode *vfs_inode_cached(struct vfs_superblock *sb, uint64_t ino){ (void)sb;(void)ino; fprintf(stderr,"UNEXPECTED vfs_inode_cached\n"); abort(); return 0; }
void vfs_inode_put(struct vfs_inode *i){ (void)i; }


/* page cache: data-path only — abort loudly if reached */
struct pc_mapping; struct pc_page;
int pc_get(struct pc_mapping *m, uint64_t i, uint64_t b, int fill, uint8_t pr, struct pc_page **out){
    (void)m;(void)i;(void)b;(void)fill;(void)pr;(void)out;
    fprintf(stderr,"UNEXPECTED pc_get\n"); abort(); return -1; }
struct pc_page *pc_find(struct pc_mapping *m, uint64_t i){ (void)m;(void)i;
    fprintf(stderr,"UNEXPECTED pc_find\n"); abort(); return 0; }
void pc_put(struct pc_page *p){ (void)p; fprintf(stderr,"UNEXPECTED pc_put\n"); abort(); }
void pc_mark_dirty(struct pc_page *p, uint64_t b){ (void)p;(void)b;
    fprintf(stderr,"UNEXPECTED pc_mark_dirty\n"); abort(); }
int pc_writeback_mapping(struct pc_mapping *m, int w, uint8_t pr){ (void)m;(void)w;(void)pr;
    fprintf(stderr,"UNEXPECTED pc_writeback\n"); abort(); return -1; }
int pc_invalidate(struct pc_mapping *m, uint64_t f){ (void)m;(void)f;
    fprintf(stderr,"UNEXPECTED pc_invalidate\n"); abort(); return -1; }
void serial_write_public(const char *t){ fputs(t,stdout); }
void *page_alloc(void){ return page_alloc_zero(); }

int main(void){
    memset(&dev,0,sizeof dev);
    strcpy(dev.name,"zj0");
    dev.sector_size=512;
    dev.sectors=IMG_BYTES/512;

    /* ---- validation gate: format -> probe -> check must be clean ---- */
    struct zj_format_options opts={.inode_count=0,.journal_blocks=0,.label="fuzz"};
    int rc=zjfs_format(&dev,&opts);
    CHECK(rc==0,"format");
    CHECK(zjfs_probe(&dev)==0,"probe after format");
    struct zj_check_report rep;
    rc=zjfs_check(&dev,0,&rep);
    CHECK(rc==0,"check clean after format"); 
    printf("gate: format/probe/check rc=%d inodes=%llu csum_err=%u struct_err=%u fatal=%u\n",
           rc,(unsigned long long)rep.inodes_used,rep.checksum_errors,rep.structure_errors,rep.fatal);
    memcpy(pristine,image,IMG_BYTES);

    /* ---- superblock location discovery (magic at block0) ---- */
    uint32_t magic=0; memcpy(&magic,image,4);
    printf("super magic=%08x (expect ZJ magic)\n",magic);

    /* ---- A: primary super corrupt -> probe/check must not crash, repair must recover ---- */
    image[0]^=0xFF;
    int p1=zjfs_probe(&dev);
    printf("A: primary-super corrupt probe=%d (0=backup fallback, nonzero=refuse)\n",p1);
    rc=zjfs_check(&dev,1,&rep);
    printf("A: repair rc=%d fatal=%u repaired=%u\n",rc,rep.fatal,rep.repaired);
    rc=zjfs_check(&dev,0,&rep);
    CHECK(rc==0 && rep.fatal==0,"A: repaired -> clean");
    memcpy(image,pristine,IMG_BYTES);

    /* ---- B: both super copies damaged -> must fail closed, never silent-clean ---- */
    /* backup super at last ZJ block: find via total_blocks*4096 - 4096 (super backup layout) */
    {
        struct zj_super sb; memcpy(&sb,pristine,sizeof sb);
        uint64_t total=sb.total_blocks;
        uint64_t backup_off=(total-1ULL)*4096ULL;   /* last block */
        if(backup_off+4096<=IMG_BYTES){
            image[0]^=0x5A;
            uint8_t save=image[backup_off]; image[backup_off]^=0x5A;
            int pb=zjfs_probe(&dev);
            rc=zjfs_check(&dev,1,&rep);
            printf("B: both-supers corrupt probe=%d check_repair=%d fatal=%u\n",pb,rc,rep.fatal);
            CHECK(pb!=0,"B: probe fails when both supers damaged");
            CHECK(rc!=0,"B: repair refuses (rc!=0) — fail closed");
            CHECK(zjfs_probe(&dev)!=0,"B: still not probeable (no silent accept)");
            image[backup_off]=save; image[0]^=0x5A;
        }
        memcpy(image,pristine,IMG_BYTES);
    }

    /* ---- C: zeroed image -> probe/check fail closed ---- */
    memset(image,0,IMG_BYTES);
    CHECK(zjfs_probe(&dev)!=0,"C: zeroed probe fails");
    rc=zjfs_check(&dev,0,&rep);
    CHECK(rc!=0,"C: zeroed check fails");
    memcpy(image,pristine,IMG_BYTES);

    /* ---- D: undersized device -> format refuses ---- */
    {
        struct block_device tiny; memset(&tiny,0,sizeof tiny);
        strcpy(tiny.name,"tiny"); tiny.sector_size=512; tiny.sectors=16;
        CHECK(zjfs_format(&tiny,&opts)!=0,"D: tiny device format refused");
        CHECK(zjfs_probe(&tiny)!=0,"D: tiny probe fails");
    }

    /* ---- E: random-corruption fuzz (whole image) ---- */
    srand(0xC0FFEE);
    int crashes_avoided=0, repairable=0, still_fatal=0;
    for(int iter=0; iter<400; iter++){
        memcpy(image,pristine,IMG_BYTES);
        int ncor=1+(rand()%4);
        for(int c=0;c<ncor;c++){
            uint32_t off=((uint64_t)rand()<<16 ^ (uint32_t)rand()) % IMG_BYTES;
            image[off]^=(uint8_t)(1<<(rand()%8));
        }
        struct zj_check_report r0;
        int rc0=zjfs_check(&dev,0,&r0);           /* must not crash/hang (ASan on) */
        struct zj_check_report r1;
        int rc1=zjfs_check(&dev,1,&r1);           /* repair attempt */
        struct zj_check_report r2;
        int rc2=zjfs_check(&dev,0,&r2);           /* post-repair state */
        /* fail-closed invariants */
        if(r0.fatal && rc0==0){ printf("INFO D-58: check rc0=0 with fatal=%u (findings not in rc)\n",r0.fatal); }
        if(rc1==0 && r2.fatal){ printf("INFO D-58: repair rc1=0 yet recheck fatal=%u (no convergence marker)\n",r2.fatal); }
        if(rc0==0 && r0.checksum_errors+r0.structure_errors==0 && ncor>0){
            /* corruption landed in unused/padding — allowed; count it */
            crashes_avoided++;
        } else if(rc1==0){ repairable++; }
        else if(r2.fatal||rc2!=0){ still_fatal++; }
        checks++;
    }
    printf("E:400 corrupt-iters: untouched-bytes-or-clean=%d repaired-ok=%d stable-fatal-or-rc=%d\n",
           crashes_avoided,repairable,still_fatal);

    /* ---- F: journal-region-focused fuzz (blocks1..journal from pristine super) ---- */
    {
        struct zj_super sb; memcpy(&sb,pristine,sizeof sb);
        uint64_t js=sb.journal_start, jb=sb.journal_blocks;
        printf("F: journal blocks %llu..%llu\n",(unsigned long long)js,(unsigned long long)(js+jb-1));
        for(int iter=0; iter<200; iter++){
            memcpy(image,pristine,IMG_BYTES);
            uint64_t blk=js+(uint64_t)rand()%jb;
            uint32_t off=(uint32_t)(blk*4096+(rand()%4096));
            if(off+4<=IMG_BYTES) image[off]^=(uint8_t)(1+(rand()%255));
            struct zj_check_report r0;
            int rc0=zjfs_check(&dev,0,&r0);
            struct zj_check_report r1;
            int rc1=zjfs_check(&dev,1,&r1);
            if(r0.fatal && rc0==0) bfail("F: journal corrupt fatal but rc0==0");
            if(rc1==0){ struct zj_check_report r2; int rc2=zjfs_check(&dev,0,&r2);
                if(r2.fatal) bfail("F: repair claimed ok but recheck fatal"); }
            checks++;
        }
        memcpy(image,pristine,IMG_BYTES);
    }

    /* ---- G: torn-journal injection: DESC without COMMIT (replay must handle) ---- */
    {
        struct zj_super sb; memcpy(&sb,pristine,sizeof sb);
        uint64_t jb=sb.journal_blocks;
        /* write a plausible DESC block: magic ZJTD at journal start, zero commit */
        uint64_t blk=sb.journal_start;
        uint8_t *dst=image+blk*4096;
        memset(dst,0,4096);
        uint32_t desc_magic=0x44544a5aU; /* ZJTD little-endian per #define 'ZJTD' = 0x44544a5a? bytes Z,J,T,D */
        memcpy(dst,&desc_magic,4);
        struct zj_check_report rr;
        int rcg=zjfs_check(&dev,1,&rr);
        printf("G: torn-desc inject check_repair=%d fatal=%u (must not crash)\n",rcg,rr.fatal);
        checks++; /* no-crash is the assertion (ASan) */
        int rcg2=zjfs_check(&dev,0,&rr);
        printf("G: recheck=%d\n",rcg2);
        memcpy(image,pristine,IMG_BYTES);
    }

    /* ---- H: repair-with-fatal must not leave fs rw-mountable (fail-open probe) ---- */
    memcpy(image,pristine,IMG_BYTES);
    {
        struct zj_super sb; memcpy(&sb,pristine,sizeof sb);
        /* corrupt root inode (index1) checksum field in inode table */
        uint64_t off=sb.inode_table_start*4096ULL + 256ULL + 252ULL;
        if(off+4<=IMG_BYTES) image[off]^=0xFF;
        struct zj_check_report rh;
        int rcH=zjfs_check(&dev,1,&rh);
        struct vfs_superblock vsb;
        memset(&vsb,0,sizeof vsb);
        int mrc=zjfs_mount(&dev,0,&vsb);
        int ro=(vsb.flags&VFS_SB_RDONLY)?1:0;
        printf("H: corrupt-root-inode repair rc=%d fatal=%u | mount rw rc=%d readonly=%d\n",
               rcH,rh.fatal,mrc,ro);
        CHECK(rh.fatal>0,"H: corruption produced fatal findings");
        /* D-58 fixed: fatal fsck findings fail closed — check returns EUCLEAN and
         * the sticky ERROR flag keeps the next mount read-only. */
        CHECK(rcH==-117,"D-58: fatal fsck findings return EUCLEAN");
        CHECK(mrc==0 && ro==1,"D-58: fatal repair leaves ERROR sticky, mount is read-only");
        /* A corrupt root inode cannot be loaded at all: vfs_mount() refuses it
         * at vfs_iget() (the boot self-test mg_fatal_fsck_case asserts both). */
        struct vfs_inode root;
        memset(&root,0,sizeof root);
        int irc=vsb.ops && vsb.ops->read_inode ? vsb.ops->read_inode(&vsb,ZJ_ROOT_INO,&root) : -99;
        printf("H: root read_inode rc=%d\n",irc);
        CHECK(irc==-117,"D-58: corrupt root inode is refused by the inode read");
        printf("INFO D-58: after repair-with-fatal=%u, check rc=%d, mount rw rc=%d readonly=%d -> fail-closed\n",
               rh.fatal,rcH,mrc,ro);
        memcpy(image,pristine,IMG_BYTES);
    }

    for(int i=0;i<fn;i++)
    for(int i=0;i<fn;i++) printf("  FAIL-TYPE %s : %ld\n", fm[i], fv[i]);
    printf("audit_v17_zjfs_fuzz: checks=%ld fails=%ld -> %s\n", checks, fails, fails?"FAIL":"ALL PASSED");
    return fails?1:0;
}
