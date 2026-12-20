/* V18: kernel/storage/zjfs.c WRITE-PATH + real journal-replay drive on host.
 * Full vfs_fs_ops (create/lookup/link/rename/readdir/map_page/set_size/fsync)
 * on an in-memory device, a minimal working page cache (pc_*), then:
 *   P3 replay: committed txns survive remount, uncommitted txn rolls back;
 *   P4 torn commit: corrupted COMMIT record -> that txn must roll back;
 *   P5 journal fuzz on real transaction content (no crash under ASan);
 *   P6 data integrity + clean fsck after everything. */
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

/* ---- in-memory image + working block backend ---- */
#define IMG_BYTES (32U*1024U*1024U)
static uint8_t image[IMG_BYTES];
static uint8_t pristine[IMG_BYTES];
static struct block_device dev;

struct block_device *block_root(struct block_device *d){ return d; }
static int g_fail_mode=0;      /* 1=fail the COMMIT-record write, 2=fail the write AFTER it */
static int g_commit_seen=0;
int block_rw(struct block_device *d, uint32_t op, uint64_t lba, void *buf, uint64_t bytes, uint8_t prio){
    (void)prio;
    uint64_t off=lba*d->sector_size;
    if(!d||!buf||off+bytes>IMG_BYTES) return -1;
    if(op==BLOCK_OP_READ) memcpy(buf,image+off,bytes);
    else if(op==BLOCK_OP_WRITE){
        if(g_fail_mode){
            uint32_t mag=0; memcpy(&mag,buf,4);
            if(g_fail_mode==1 && mag==ZJ_COMMIT_MAGIC){ g_fail_mode=0; return -1; }
            if(g_fail_mode==2 && g_commit_seen){ g_fail_mode=0; g_commit_seen=0; return -1; }
            if(mag==ZJ_COMMIT_MAGIC) g_commit_seen=1;
        }
        memcpy(image+off,buf,bytes);
    }
    else return -1;
    return 0;
}
int block_flush(struct block_device *d, uint8_t prio){ (void)d;(void)prio; return 0; }
struct block_request *block_request_alloc(struct block_device *d, uint8_t prio, int wait){
    (void)wait; struct block_request *r=(struct block_request *)calloc(1,sizeof *r);
    if(!r) return 0; r->device=d; r->priority=prio; return r; }
void block_request_free(struct block_request *r){ free(r); }
int block_request_add_buffer(struct block_request *r, uint64_t physical, uint32_t length){
    if(!r||r->segment_count>=BLOCK_MAX_SEGMENTS) return -1;
    r->segments[r->segment_count].physical=physical;
    r->segments[r->segment_count].length=length; ++r->segment_count; return 0; }
void block_submit(struct block_device *d, struct block_request *r){
    if(!r) return; int st=0; uint64_t lba=r->lba;
    for(uint16_t i=0;i<r->segment_count && st==0;i++){
        if(block_rw(d,r->op,lba,(void *)(uintptr_t)r->segments[i].physical,
                    r->segments[i].length,r->priority)) st=-SE_IO;
        lba+=r->segments[i].length/d->sector_size; }
    r->status=st; }
int block_wait(struct block_request *r){ return r?r->status:-1; }

/* ---- memory / sync / time / serial ---- */
void *page_alloc_zero(void){ void *p=aligned_alloc(4096,4096); if(p) memset(p,0,4096); return p; }
void page_free(void *p){ free(p); }
void *page_alloc(void){ return page_alloc_zero(); }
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
void serial_write_public(const char *t){ fputs(t,stdout); }
/* no inode cache in harness: NULL is a valid branch (zjfs.c:1480) */
struct vfs_superblock; struct vfs_inode;
struct vfs_inode *vfs_inode_cached(struct vfs_superblock *sb, uint64_t ino){ (void)sb;(void)ino; return 0; }
void vfs_inode_put(struct vfs_inode *i){ (void)i; }

/* ---- minimal working page cache (single list per mapping) ---- */
static struct pc_page *pc_lookup(struct pc_mapping *m, uint64_t index){
    for(struct pc_page *p=m->pages; p; p=p->lru_next) if(p->index==index) return p;
    return 0;
}
int pc_get(struct pc_mapping *m, uint64_t index, uint64_t block, int fill,
           uint8_t prio, struct pc_page **out){
    if(!m||!out) return -SE_INVAL;
    struct pc_page *p=pc_lookup(m,index);
    if(!p){
        p=(struct pc_page *)calloc(1,sizeof *p);
        void *buf=aligned_alloc(4096,4096);
        if(!p||!buf){ free(p); free(buf); return -SE_NOMEM; }
        memset(buf,0,4096);
        p->mapping=m; p->index=index; p->physical=(uint64_t)(uintptr_t)buf;
        p->refcount=1; p->flags=PC_VALID;
        if(block){
            p->block=block;
            if(fill && block_rw(m->device,BLOCK_OP_READ,block*m->sectors_per_block,
                                buf,4096,prio)){ p->flags|=PC_ERROR; return -SE_IO; }
        }
        p->lru_next=m->pages; m->pages=p; ++m->nrpages;
    } else if(block && !p->block){
        p->block=block;
    }
    ++p->refcount;
    *out=p;
    return 0;
}
struct pc_page *pc_find(struct pc_mapping *m, uint64_t index){
    struct pc_page *p=pc_lookup(m,index);
    if(p) ++p->refcount;
    return p;
}
void pc_put(struct pc_page *p){ if(p && p->refcount) --p->refcount; }
void pc_mark_dirty(struct pc_page *p, uint64_t block){
    if(!p) return;
    if(block) p->block=block;
    if(!(p->flags&PC_DIRTY)){ p->flags|=PC_DIRTY; ++p->mapping->ndirty; }
}
int pc_writeback_mapping(struct pc_mapping *m, int wait, uint8_t priority){
    (void)wait;
    int first=0;
    for(struct pc_page *p=m->pages; p; p=p->lru_next){
        if(!(p->flags&PC_DIRTY)) continue;
        if(!p->block){ p->flags&=~PC_DIRTY; if(m->ndirty) --m->ndirty; continue; }
        if(block_rw(m->device,BLOCK_OP_WRITE,p->block*m->sectors_per_block,
                    (void *)(uintptr_t)p->physical,4096,priority)){
            m->error=-SE_IO; ++m->error_seq; if(!first) first=-SE_IO;
        } else {
            p->flags&=~PC_DIRTY; if(m->ndirty) --m->ndirty;
        }
    }
    return first;
}
int pc_invalidate(struct pc_mapping *m, uint64_t from){
    struct pc_page **pp=&m->pages;
    while(*pp){
        struct pc_page *p=*pp;
        if(p->index>=from){
            *pp=p->lru_next;
            if(p->flags&PC_DIRTY){ p->flags&=~PC_DIRTY; if(m->ndirty) --m->ndirty; }
            if(m->nrpages) --m->nrpages;
            free((void *)(uintptr_t)p->physical);
            free(p);
        } else pp=&p->lru_next;
    }
    return 0;
}

/* ---- mount + inode helpers ---- */
static void inode_init(struct vfs_inode *in, struct vfs_superblock *sb, uint64_t ino){
    memset(in,0,sizeof *in);
    in->sb=sb; in->ino=ino; in->refcount=1;
    in->mapping.device=sb->device;
    in->mapping.sectors_per_block=8;
    in->mapping.in_use=1;
}
static uint64_t g_root_ino;
static int mount_rw(struct vfs_superblock *vsb, struct vfs_inode *root){
    memset(vsb,0,sizeof *vsb);
    int rc=zjfs_mount(&dev,0,vsb);
    if(rc) return rc;
    vsb->in_use=1;
    inode_init(root,vsb,g_root_ino);
    rc=vsb->ops->read_inode(vsb,g_root_ino,root);
    if(rc) return rc;
    vsb->root=root;
    return 0;
}

int main(void){
    memset(&dev,0,sizeof dev);
    strcpy(dev.name,"zj0");
    dev.sector_size=512;
    dev.sectors=IMG_BYTES/512;

    /* ---- gate ---- */
    struct zj_format_options opts={.label="wpath"};
    int rc=zjfs_format(&dev,&opts);
    CHECK(rc==0,"format");
    CHECK(zjfs_probe(&dev)==0,"probe");
    struct zj_check_report rep;
    CHECK(zjfs_check(&dev,0,&rep)==0 && rep.fatal==0,"check clean after format");
    memcpy(pristine,image,IMG_BYTES);
    struct zj_super sb; memcpy(&sb,pristine,sizeof sb);
    g_root_ino=sb.root_ino;
    printf("gate ok: root_ino=%llu journal=%llu..%llu\n",
           (unsigned long long)g_root_ino,
           (unsigned long long)sb.journal_start,
           (unsigned long long)(sb.journal_start+sb.journal_blocks-1));

    /* ---- P2: full metadata + data write path ---- */
    static struct vfs_superblock vsb1;
    static struct vfs_inode root1, dirA, f1;
    rc=mount_rw(&vsb1,&root1);
    CHECK(rc==0,"mount rw #1");

    struct vfs_statfs st0,st1;
    CHECK(vsb1.ops->statfs(&vsb1,&st0)==0,"statfs baseline");

    uint64_t ino_d=0,ino_f1=0;
    CHECK(vsb1.ops->create(&root1,"dirA",4,VFS_S_IFDIR|0755U,0,0,&ino_d)==0,"mkdir dirA");
    CHECK(vsb1.ops->create(&root1,"f1",2,VFS_S_IFREG|0644U,0,0,&ino_f1)==0,"create f1");
    CHECK(ino_d!=0 && ino_f1!=0 && ino_d!=ino_f1,"distinct inodes");

    inode_init(&dirA,&vsb1,ino_d);
    CHECK(vsb1.ops->read_inode(&vsb1,ino_d,&dirA)==0,"read dirA");
    inode_init(&f1,&vsb1,ino_f1);
    CHECK(vsb1.ops->read_inode(&vsb1,ino_f1,&f1)==0,"read f1");
    CHECK(VFS_S_ISDIR(dirA.mode) && VFS_S_ISREG(f1.mode),"modes");

    uint64_t ino=0;
    CHECK(vsb1.ops->lookup(&root1,"f1",2,&ino)==0 && ino==ino_f1,"lookup f1");
    CHECK(vsb1.ops->lookup(&root1,"nope",4,&ino)==-SE_NOENT,"negative lookup");
    CHECK(vsb1.ops->link(&root1,"fl",2,&f1)==0,"link f1->fl");
    CHECK(vsb1.ops->lookup(&root1,"fl",2,&ino)==0 && ino==ino_f1,"lookup fl == f1");
    CHECK(vsb1.ops->rename(&root1,"fl",2,&root1,"f2",2,&f1,0)==0,"rename fl->f2");
    CHECK(vsb1.ops->lookup(&root1,"f2",2,&ino)==0 && ino==ino_f1,"lookup f2");
    CHECK(vsb1.ops->lookup(&root1,"fl",2,&ino)==-SE_NOENT,"old name gone");

    uint64_t cookie=0; struct vfs_dirent de; int entries=0;
    while(vsb1.ops->readdir(&root1,&cookie,&de)==1) ++entries;
    printf("readdir root entries=%d\n",entries);
    CHECK(entries==6,"root has . .. dirA f1 f2 lost+found (mkfs)");

    /* data: allocate page0, write pattern, fsync (ordered commit), read back from DISK */
    uint64_t blk=0; int isnew=0;
    CHECK(vsb1.ops->map_page(&f1,0,1,&blk,&isnew)==0 && isnew==1 && blk!=0,"map_page new");
    struct pc_page *pg=0;
    CHECK(pc_get(&f1.mapping,0,blk,0,BLOCK_PRIO_NORMAL,&pg)==0,"pc_get fill0");
    memset((void *)(uintptr_t)pg->physical,0xAB,4096);
    pc_mark_dirty(pg,blk); pc_put(pg);
    CHECK(vsb1.ops->fsync(&f1,0)==0,"fsync (ordered writeback)");
    CHECK(pc_invalidate(&f1.mapping,0)==0,"drop cache");
    uint64_t blk2=0; int n2=1;
    CHECK(vsb1.ops->map_page(&f1,0,0,&blk2,&n2)==0 && blk2==blk,"map_page existing");
    CHECK(pc_get(&f1.mapping,0,blk2,1,BLOCK_PRIO_NORMAL,&pg)==0,"pc_get fill1 (disk)");
    CHECK(((uint8_t *)(uintptr_t)pg->physical)[0]==0xAB &&
          ((uint8_t *)(uintptr_t)pg->physical)[4095]==0xAB,"pattern roundtrip via disk");
    pc_put(pg);

    CHECK(vsb1.ops->set_size(&f1,8192)==0 && f1.size==8192,"set_size 8192");
    CHECK(vsb1.ops->set_size(&f1,0)==0 && f1.size==0,"truncate to 0");
    CHECK(vsb1.ops->update_inode(&f1)==0,"update_inode");
    CHECK(vsb1.ops->fsync(&f1,1)==0,"fsync data_only");
    CHECK(vsb1.ops->sync(&vsb1)==0,"sync");
    CHECK(vsb1.ops->statfs(&vsb1,&st1)==0 &&
          st1.free_inodes<st0.free_inodes && st1.free_blocks<st0.free_blocks,
          "statfs moved after creates");
    CHECK(vsb1.ops->unlink(&root1,"f2",2,&f1,0)==0,"unlink f2");
    CHECK(vsb1.ops->lookup(&root1,"f2",2,&ino)==-SE_NOENT,"f2 gone");
    CHECK(zjfs_commit(&vsb1)==0,"explicit commit P2");
    printf("P2 write-path done\n");

    /* ---- P3: replay correctness (no unmount between) ---- */
    uint64_t ino_c=0;
    CHECK(vsb1.ops->create(&root1,"committed",9,VFS_S_IFREG|0644U,0,0,&ino_c)==0,"create committed");
    CHECK(zjfs_commit(&vsb1)==0,"commit committed");
    uint64_t ino_l=0;
    CHECK(vsb1.ops->create(&root1,"lost",4,VFS_S_IFREG|0644U,0,0,&ino_l)==0,"create lost (open txn)");
    /* crash simulation: reopen WITHOUT unmount -> replay runs */
    static struct vfs_superblock vsb2; static struct vfs_inode root2;
    rc=mount_rw(&vsb2,&root2);
    CHECK(rc==0,"mount #2 (replay)");
    CHECK(vsb2.ops->lookup(&root2,"f1",2,&ino)==0,"replay: f1 present (committed P2)");
    CHECK(vsb2.ops->lookup(&root2,"committed",9,&ino)==0 && ino==ino_c,"replay: committed present");
    CHECK(vsb2.ops->lookup(&root2,"lost",4,&ino)==-SE_NOENT,"replay: uncommitted txn rolled back");
    CHECK(vsb2.ops->lookup(&root2,"f2",2,&ino)==-SE_NOENT,"replay: pre-commit unlink held");
    printf("P3 replay done\n");

    /* unmount #2 checkpoints (even the open "lost" txn commits at unmount) */
    CHECK(vsb2.ops->unmount(&vsb2)==0,"unmount #2 (checkpoint)");
    memcpy(pristine,image,IMG_BYTES);   /* snapB: clean deterministic fs */
    struct zj_super sbB; memcpy(&sbB,pristine,sizeof sbB);

    /* A: corrupt COMMIT record of an ALREADY-CHECKPOINTED txn.
     * Design (zjfs.c header): commit checkpoints home images (step5), so a
     * later-corrupted record cannot (and must not) roll back the txn; replay
     * discards the bad record and the home images stay authoritative. */
    static struct vfs_superblock vsb3; static struct vfs_inode root3;
    rc=mount_rw(&vsb3,&root3);
    CHECK(rc==0,"mount #3");
    uint64_t ino_v=0;
    CHECK(vsb3.ops->create(&root3,"victim",6,VFS_S_IFREG|0644U,0,0,&ino_v)==0,"create victim");
    CHECK(zjfs_commit(&vsb3)==0,"commit victim (journal+checkpoint)");
    uint32_t zjtc=ZJ_COMMIT_MAGIC;
    int flipped=0;
    for(uint64_t b=sbB.journal_start; b<sbB.journal_start+sbB.journal_blocks; ++b){
        uint32_t mag=0; memcpy(&mag,image+b*4096ULL,4);
        if(mag==zjtc){ image[b*4096ULL+20]^=0x5A; flipped=1; }  /* data_crc/reserved zone */
    }
    CHECK(flipped==1,"found commit record");
    static struct vfs_superblock vsb4; static struct vfs_inode root4;
    rc=mount_rw(&vsb4,&root4);
    CHECK(rc==0,"mount #4 (corrupt commit of checkpointed txn)");
    CHECK(vsb4.ops->lookup(&root4,"victim",6,&ino)==0,
          "A: checkpointed txn survives its corrupted commit record (correct)");
    CHECK(vsb4.ops->lookup(&root4,"f1",2,&ino)==0,"A: f1 intact");
    CHECK(vsb4.ops->unmount(&vsb4)==0,"A: unmount #4");
    CHECK(zjfs_check(&dev,0,&rep)==0 && rep.fatal==0,"A: fsck clean after corrupt-record recovery");
    printf("INFO A: post-checkpoint commit-record corruption -> txn intact, fsck clean (by design)\n");
    (void)vsb3;   /* abandoned: disk restored next */

    /* B: torn COMMIT record (the write itself fails mid-commit) */
    memcpy(image,pristine,IMG_BYTES);
    static struct vfs_superblock vsb5; static struct vfs_inode root5;
    rc=mount_rw(&vsb5,&root5);
    CHECK(rc==0,"mount #5");
    uint64_t ino_b=0;
    CHECK(vsb5.ops->create(&root5,"tornB",5,VFS_S_IFREG|0644U,0,0,&ino_b)==0,"create tornB");
    g_fail_mode=1; g_commit_seen=0;
    int crc=zjfs_commit(&vsb5);
    g_fail_mode=0;
    printf("INFO B: commit with failed COMMIT-record write -> rc=%d\n",crc);
    CHECK(crc!=0,"B: commit reports the failed write");
    (void)vsb5;   /* aborted fs: abandoned, no unmount */
    static struct vfs_superblock vsb6; static struct vfs_inode root6;
    rc=mount_rw(&vsb6,&root6);
    CHECK(rc==0,"mount #6 (replay after torn commit)");
    CHECK(vsb6.ops->lookup(&root6,"tornB",5,&ino)==-SE_NOENT,"B: torn txn rolled back (absent)");
    CHECK(vsb6.ops->lookup(&root6,"f1",2,&ino)==0,"B: f1 intact");
    CHECK(vsb6.ops->unmount(&vsb6)==0,"B: unmount #6");
    CHECK(zjfs_check(&dev,0,&rep)==0 && rep.fatal==0,"B: fsck clean after torn-commit rollback");
    printf("INFO B: torn commit record -> txn discarded, fs fail-closed clean\n");

    /* C: checkpoint interrupted after durable COMMIT -> replay must REDO */
    memcpy(image,pristine,IMG_BYTES);
    static struct vfs_superblock vsb7; static struct vfs_inode root7;
    rc=mount_rw(&vsb7,&root7);
    CHECK(rc==0,"mount #7");
    uint64_t ino_c2=0;
    CHECK(vsb7.ops->create(&root7,"tornC",5,VFS_S_IFREG|0644U,0,0,&ino_c2)==0,"create tornC");
    g_fail_mode=2; g_commit_seen=0;
    crc=zjfs_commit(&vsb7);
    g_fail_mode=0; g_commit_seen=0;
    printf("INFO C: commit with failed checkpoint write -> rc=%d\n",crc);
    CHECK(crc!=0,"C: commit reports the failed checkpoint write");
    (void)vsb7;
    static struct vfs_superblock vsb8; static struct vfs_inode root8;
    rc=mount_rw(&vsb8,&root8);
    CHECK(rc==0,"mount #8 (replay redo)");
    CHECK(vsb8.ops->lookup(&root8,"tornC",5,&ino)==0 && ino==ino_c2,
          "C: durable COMMIT -> replay REDO completes the txn (present)");
    CHECK(vsb8.ops->unmount(&vsb8)==0,"C: unmount #8");
    CHECK(zjfs_check(&dev,0,&rep)==0 && rep.fatal==0,"C: fsck clean after redo");
    printf("INFO C: interrupted checkpoint -> redo on remount, fsck clean\n");

    /* ---- P5: journal-region fuzz on REAL transaction content ---- */
    memcpy(pristine,image,IMG_BYTES);   /* post-recovery fs = new baseline */
    srand(0xBEEF);
    int mounted=0, mounts_ok=0, mounts_refused=0;
    for(int iter=0; iter<120; iter++){
        memcpy(image,pristine,IMG_BYTES);
        uint64_t blk=sb.journal_start+(uint64_t)rand()%sb.journal_blocks;
        uint32_t off=(uint32_t)(blk*4096+(rand()%4096));
        if(off+4<=IMG_BYTES) image[off]^=(uint8_t)(1+(rand()%255));
        static struct vfs_superblock vsbF; static struct vfs_inode rootF;
        rc=mount_rw(&vsbF,&rootF);
        if(rc==0){ ++mounts_ok; mounted=1; }
        else ++mounts_refused;
        if(mounted){ vsbF.ops->unmount(&vsbF); mounted=0; }
        checks++;
    }
    printf("P5 journal fuzz: mounts_ok=%d refused=%d (no-crash is the invariant)\n",
           mounts_ok,mounts_refused);
    memcpy(image,pristine,IMG_BYTES);

    /* ---- P6: data + structure integrity after all recovery paths ---- */
    static struct vfs_superblock vsb9; static struct vfs_inode root9,f6;
    rc=mount_rw(&vsb9,&root9);
    CHECK(rc==0,"final mount");
    CHECK(vsb9.ops->lookup(&root9,"f1",2,&ino)==0,"final: f1 present");
    inode_init(&f6,&vsb9,ino);
    CHECK(vsb9.ops->read_inode(&vsb9,ino,&f6)==0,"final: read f1");
    CHECK(f6.size==0,"final: truncated size survived recovery");
    /* fresh write cycle proves the write path still works post-recovery */
    CHECK(vsb9.ops->set_size(&f6,4096)==0 && f6.size==4096,"final: set_size 4096");
    uint64_t b6=0; int m6=0;
    CHECK(vsb9.ops->map_page(&f6,0,1,&b6,&m6)==0 && m6==1 && b6!=0,"final: map new page0");
    CHECK(pc_get(&f6.mapping,0,b6,0,BLOCK_PRIO_NORMAL,&pg)==0,"final: pc_get");
    memset((void *)(uintptr_t)pg->physical,0xCD,4096);
    pc_mark_dirty(pg,b6); pc_put(pg);
    CHECK(vsb9.ops->fsync(&f6,0)==0,"final: fsync");
    CHECK(pc_invalidate(&f6.mapping,0)==0,"final: drop cache");
    CHECK(vsb9.ops->map_page(&f6,0,0,&b6,&m6)==0 && b6!=0,"final: remap");
    CHECK(pc_get(&f6.mapping,0,b6,1,BLOCK_PRIO_NORMAL,&pg)==0,"final: read from disk");
    CHECK(((uint8_t *)(uintptr_t)pg->physical)[0]==0xCD &&
          ((uint8_t *)(uintptr_t)pg->physical)[4095]==0xCD,"final: post-recovery write roundtrip");
    pc_put(pg);
    CHECK(vsb9.ops->unmount(&vsb9)==0,"final unmount (checkpoints clean)");
    CHECK(zjfs_check(&dev,0,&rep)==0 && rep.fatal==0,"final fsck clean");
    printf("P6 integrity done\n");

    for(int i=0;i<fn;i++) printf("  FAIL-TYPE %s : %ld\n", fm[i], fv[i]);
    printf("audit_v18_zjfs_write: checks=%ld fails=%ld -> %s\n", checks, fails, fails?"FAIL":"ALL PASSED");
    return fails?1:0;
}
