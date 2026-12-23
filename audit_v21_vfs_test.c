/* V21: kernel/storage/vfs.c deep drive on host.
 * Real pagecache + real block layer contract (done-callback backend) + an
 * in-memory fake filesystem behind vfs_fs_ops. Covers: namespace, POSIX IO,
 * permissions, fdtables, errseq-once, churn eviction, unmount guards, and a
 * deterministic reentrant probe for D-65 (resolve-vs-unmount race). */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdarg.h>
#include "pagecache.h"
#include "vfs.h"
#include "zjfs.h"
#include "block.h"
#include "errno.h"

static long fails=0, checks=0;
static const char *fm[64]; static long fv[64]; static int fn=0;
static void bfail(const char *m){ fails++; for(int i=0;i<fn;i++) if(fm[i]==m){fv[i]++;return;} if(fn<64){fm[fn]=m;fv[fn]=1;fn++;} }
#define CHECK(c,msg) do{ checks++; if(!(c)) bfail(msg); }while(0)

/* ---------------- block backend (image + done-callback + injection) ------ */
#define IMG_BYTES (16U*1024U*1024U)
static uint8_t image[IMG_BYTES];
static struct block_device dev;
static int g_failw[16]; static int g_nfailw=0;
static int g_fail_reads=0;
struct block_device *block_root(struct block_device *d){ return d; }
int block_rw(struct block_device *d, uint32_t op, uint64_t lba, void *buf, uint64_t bytes, uint8_t prio){
    (void)prio;
    uint64_t off=lba*d->sector_size;
    if(!d||!buf||off+bytes>IMG_BYTES) return -1;
    if(op==BLOCK_OP_READ){
        if(g_fail_reads>0){ --g_fail_reads; return -1; }
        memcpy(buf,image+off,bytes);
    } else if(op==BLOCK_OP_WRITE){
        for(int i=0;i<g_nfailw;i++) if(g_failw[i]==(int)lba) return -1;
        memcpy(image+off,buf,bytes);
    } else return -1;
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
    if(!r) return;
    int st=0; uint64_t lba=r->lba;
    for(uint16_t i=0;i<r->segment_count && st==0;i++){
        if(block_rw(d,r->op,lba,(void *)(uintptr_t)r->segments[i].physical,
                    r->segments[i].length,r->priority)) st=-SE_IO;
        lba+=r->segments[i].length/d->sector_size; }
    r->status=st;
    if(r->done) r->done(r);
}
int block_wait(struct block_request *r){ return r?r->status:-1; }
int block_open(struct block_device *d){ (void)d; return 0; }
void block_close(struct block_device *d){ (void)d; }

/* ---------------- kernel stubs ------------------------------------------ */
void spinlock_init(struct spinlock *l){ (void)l; }
void spin_unlock(struct spinlock *l){ (void)l; }
uint64_t spin_lock_irqsave(struct spinlock *l){ (void)l; return 0; }
void spin_unlock_irqrestore(struct spinlock *l, uint64_t f){ (void)l;(void)f; }
void wait_queue_init(struct wait_queue *q){ (void)q; }
int wait_queue_prepare(struct wait_queue *q, uint64_t *f){ (void)q; if(f)*f=0; return 0; }
int wait_queue_commit(uint64_t f){ (void)f; return 0; }
uint64_t wait_queue_wake_all(struct wait_queue *q){ (void)q; return 0; }
void kmutex_init(struct kmutex *m, const char *n){ (void)m;(void)n; }
void kmutex_lock(struct kmutex *m){ (void)m; }
void kmutex_unlock(struct kmutex *m){ (void)m; }
int kmutex_trylock(struct kmutex *m){ (void)m; return 1; }
struct kcompletion;
void kcompletion_init(struct kcompletion *c){ (void)c; }
void kcompletion_reset(struct kcompletion *c){ (void)c; }
void kcompletion_signal(struct kcompletion *c){ (void)c; }
void kcompletion_wait(struct kcompletion *c){ (void)c; }
void task_yield(void){ }
typedef void (*task_entry_t)(void *);
int task_create(task_entry_t e, void *a, uint64_t *id){ (void)e;(void)a; if(id)*id=1; return -1; }
void serial_write_public(const char *t){ fputs(t,stdout); }
int task_sleep_ticks(uint64_t t){ (void)t; return 0; }
static uint64_t g_mono=1000;
uint64_t timer_monotonic_ns(void){ return (g_mono+=1000); }
uint64_t timer_wallclock_unix_seconds(void){ return 1700000000ULL; }
static uint64_t ticks=0;
uint64_t timer_ticks(void){ return ++ticks; }
uint64_t memory_free_pages(void){ return 65536; }
void *page_alloc(void){ void *p=aligned_alloc(4096,4096); if(p) memset(p,0,4096); return p; }
void page_free(void *p){ free(p); }

/* ---------------- fake filesystem --------------------------------------- */
#define FNODES 512
#define FALIAS 128
#define FBLKS  64
struct fnode { int used,tomb; uint32_t parent; char name[32]; uint64_t ino;
    uint32_t mode,links,uid,gid; uint64_t size,atime,mtime,ctime;
    uint32_t blk[FBLKS]; };
struct falias { int used; uint32_t parent; char name[32]; uint64_t ino; };
static struct fnode fntab[FNODES];
static struct falias fa[FALIAS];
static uint64_t fnext_ino=10, fnext_blk=100;
static int fmounted, fsync_fail, sync_fail;
static int hook_armed; static char hook_name[32];
static int hook_runs, hook_unmount_rc=-999;
static int fake_ready=0;

static struct fnode *fby(uint64_t ino){ for(int i=0;i<FNODES;i++) if(fntab[i].used&&!fntab[i].tomb&&fntab[i].ino==ino) return &fntab[i]; return 0; }
static struct fnode *fchild(uint32_t dir,const char *name,uint32_t len){
    for(int i=0;i<FNODES;i++) if(fntab[i].used&&!fntab[i].tomb&&fntab[i].parent==dir&&
        fntab[i].name[len]==0&&memcmp(fntab[i].name,name,len)==0) return &fntab[i];
    for(int i=0;i<FALIAS;i++) if(fa[i].used&&fa[i].parent==dir&&
        fa[i].name[len]==0&&memcmp(fa[i].name,name,len)==0) return fby(fa[i].ino);
    return 0; }
static struct fnode *falloc(void){ for(int i=0;i<FNODES;i++) if(!fntab[i].used){ memset(&fntab[i],0,sizeof fntab[i]); return &fntab[i]; } return 0; }
static void ffree_node(struct fnode *n){
    for(int i=0;i<FALIAS;i++) if(fa[i].used&&fa[i].ino==n->ino) fa[i].used=0;
    n->used=0; }
static uint64_t fnow(void){ return 1700000000000000000ULL; }

static int fop_lookup(struct vfs_inode *dir,const char *name,uint32_t length,uint64_t *ino){
    struct fnode *c=fchild((uint32_t)dir->ino,name,length);
    if(!c) return -SE_NOENT;
    *ino=c->ino;
    if(hook_armed && length==strlen(hook_name) && memcmp(name,hook_name,length)==0){
        hook_armed=0; ++hook_runs;
        hook_unmount_rc=vfs_unmount("/",1);   /* D-65: unmount mid-resolve */
    }
    return 0;
}
static int fop_read_inode(struct vfs_superblock *sb,uint64_t ino,struct vfs_inode *inode){
    (void)sb;
    struct fnode *n=fby(ino);
    if(!n) return -SE_STALE;
    inode->mode=n->mode; inode->links=n->links; inode->uid=n->uid; inode->gid=n->gid;
    inode->size=n->size; inode->atime_ns=n->atime; inode->mtime_ns=n->mtime;
    inode->ctime_ns=n->ctime; inode->crtime_ns=n->ctime; inode->fs_parent=n->parent;
    uint64_t b=0; for(int i=0;i<FBLKS;i++) if(n->blk[i]) ++b;
    inode->blocks=b; inode->generation=0;
    return 0;
}
static int fop_create(struct vfs_inode *dir,const char *name,uint32_t length,uint32_t mode,
                      uint32_t uid,uint32_t gid,uint64_t *ino){
    if(fchild((uint32_t)dir->ino,name,length)) return -SE_EXIST;
    struct fnode *n=falloc(); if(!n) return -SE_NFILE;
    n->used=1; n->tomb=0; n->parent=(uint32_t)dir->ino;
    memcpy(n->name,name,length); n->name[length]=0;
    n->ino=fnext_ino++; n->mode=mode; n->uid=uid; n->gid=gid;
    n->atime=n->mtime=n->ctime=fnow();
    if(VFS_S_ISDIR(mode)){ n->links=2; ++fby(dir->ino)->links; }
    else n->links=1;
    *ino=n->ino; return 0;
}
static int fop_unlink(struct vfs_inode *dir,const char *name,uint32_t length,
                      struct vfs_inode *victim,int directory){
    (void)dir;
    struct fnode *n=fby(victim->ino); if(!n) return -SE_NOENT;
    if(directory){
        for(int i=0;i<FNODES;i++) if(fntab[i].used&&!fntab[i].tomb&&fntab[i].parent==n->ino)
            return -SE_NOTEMPTY;
    }
    /* remove the dentry */
    if(n->parent==(uint32_t)dir->ino && n->name[length]==0 && memcmp(n->name,name,length)==0){
        n->parent=0;                       /* detach primary dentry */
    } else {
        for(int i=0;i<FALIAS;i++) if(fa[i].used&&fa[i].ino==n->ino&&
            fa[i].parent==(uint32_t)dir->ino&&fa[i].name[length]==0&&
            memcmp(fa[i].name,name,length)==0){ fa[i].used=0; break; }
    }
    if(directory){ struct fnode *p=fby(n->parent?n->parent:dir->ino); if(p&&p->links) --p->links; }
    if(n->links) --n->links;
    if(n->links==0){ ffree_node(n); }
    victim->links=n->links;                /* keep vfs inode in sync (as zjfs does) */
    return 0;
}
static int fop_link(struct vfs_inode *dir,const char *name,uint32_t length,struct vfs_inode *inode){
    if(fchild((uint32_t)dir->ino,name,length)) return -SE_EXIST;
    struct fnode *n=fby(inode->ino); if(!n) return -SE_NOENT;
    for(int i=0;i<FALIAS;i++) if(!fa[i].used){
        fa[i].used=1; fa[i].parent=(uint32_t)dir->ino;
        memcpy(fa[i].name,name,length); fa[i].name[length]=0;
        fa[i].ino=n->ino; ++n->links; return 0; }
    return -SE_NFILE;
}
static int fop_rename(struct vfs_inode *od,const char *on,uint32_t ol,
                      struct vfs_inode *nd,const char *nn,uint32_t nl,
                      struct vfs_inode *moved,struct vfs_inode *replaced){
    if(replaced && replaced->ino!=moved->ino){
        struct fnode *r=fby(replaced->ino);
        if(r){ if(r->links) --r->links; if(!r->links) ffree_node(r); }
    }
    struct fnode *m=fby(moved->ino); if(!m) return -SE_NOENT;
    if(m->parent==(uint32_t)od->ino && m->name[ol]==0 && memcmp(m->name,on,ol)==0){
        int was_dir=VFS_S_ISDIR(m->mode);
        uint32_t oldp=m->parent;
        if(was_dir && oldp!=(uint32_t)nd->ino){
            struct fnode *op=fby(oldp); struct fnode *np=fby(nd->ino);
            if(op&&op->links) --op->links; if(np) ++np->links;
        }
        m->parent=(uint32_t)nd->ino; memcpy(m->name,nn,nl); m->name[nl]=0;
        m->ctime=fnow();
    } else {
        for(int i=0;i<FALIAS;i++) if(fa[i].used&&fa[i].ino==m->ino&&
            fa[i].parent==(uint32_t)od->ino&&fa[i].name[ol]==0&&memcmp(fa[i].name,on,ol)==0){
            fa[i].parent=(uint32_t)nd->ino; memcpy(fa[i].name,nn,nl); fa[i].name[nl]=0; break; }
    }
    return 0;
}
static int fop_readdir(struct vfs_inode *dir,uint64_t *cookie,struct vfs_dirent *out){
    uint64_t want=*cookie, seen=0;
    for(int i=0;i<FNODES;i++){
        if(!(fntab[i].used&&!fntab[i].tomb&&fntab[i].parent==dir->ino)) continue;
        if(seen++==want){
            out->ino=fntab[i].ino;
            out->type=(uint32_t)((fntab[i].mode&VFS_S_IFMT)>>12);
            out->name_len=(uint32_t)strlen(fntab[i].name);
            memcpy(out->name,fntab[i].name,out->name_len+1);
            *cookie=want+1; return 0; }
    }
    for(int i=0;i<FALIAS;i++){
        if(!(fa[i].used&&fa[i].parent==dir->ino)) continue;
        if(seen++==want){
            struct fnode *n=fby(fa[i].ino);
            out->ino=fa[i].ino;
            out->type=(uint32_t)(((n?n->mode:0)&VFS_S_IFMT)>>12);
            out->name_len=(uint32_t)strlen(fa[i].name);
            memcpy(out->name,fa[i].name,out->name_len+1);
            *cookie=want+1; return 0; }
    }
    return -SE_NOENT;
}
static int fop_map_page(struct vfs_inode *inode,uint64_t index,int create,uint64_t *block,int *new){
    struct fnode *n=fby(inode->ino); if(!n) return -SE_NOENT;
    if(index>=FBLKS) return -SE_FBIG;
    if(n->blk[index]){ *block=n->blk[index]; *new=0; return 0; }
    if(!create){ *block=0; *new=1; return 0; }     /* hole reads as zeros */
    n->blk[index]=(uint32_t)fnext_blk++;
    *block=n->blk[index]; *new=1; return 0;
}
static int fop_set_size(struct vfs_inode *inode,uint64_t size){
    struct fnode *n=fby(inode->ino); if(!n) return -SE_NOENT;
    n->size=size; inode->size=size;
    uint64_t keep=(size+4095ULL)/4096ULL;
    for(uint64_t i=keep;i<FBLKS;i++) n->blk[i]=0;
    return 0;
}
static int fop_update(struct vfs_inode *inode){ (void)inode; return 0; }
static void fop_release(struct vfs_inode *inode){
    struct fnode *n=fby(inode->ino); if(n) ffree_node(n); }
static void fop_evict(struct vfs_inode *inode){ (void)inode; }
static int fop_fsync(struct vfs_inode *inode,int data_only){ (void)inode;(void)data_only; return fsync_fail?-SE_IO:0; }
static int fop_sync(struct vfs_superblock *sb){ (void)sb; return sync_fail?-SE_IO:0; }
static int fop_statfs(struct vfs_superblock *sb,struct vfs_statfs *out){
    (void)sb; out->block_size=4096; out->total_blocks=4096; out->free_blocks=2048;
    out->total_inodes=FNODES; out->free_inodes=64; out->flags=0; out->name_max=255; return 0; }
static int fop_unmount(struct vfs_superblock *sb){ (void)sb; fmounted=0; return 0; }

static const struct vfs_fs_ops fops={
    .lookup=fop_lookup, .read_inode=fop_read_inode, .create=fop_create,
    .unlink=fop_unlink, .link=fop_link, .rename=fop_rename, .readdir=fop_readdir,
    .map_page=fop_map_page, .set_size=fop_set_size, .update_inode=fop_update,
    .release_inode=fop_release, .evict_inode=fop_evict, .fsync=fop_fsync,
    .sync=fop_sync, .statfs=fop_statfs, .unmount=fop_unmount,
};
int zjfs_mount(struct block_device *device,uint32_t flags,struct vfs_superblock *sb){
    (void)device;(void)flags;
    if(!fake_ready){
        memset(fntab,0,sizeof fntab); memset(fa,0,sizeof fa);
        fntab[0].used=1; fntab[0].ino=ZJ_ROOT_INO; fntab[0].mode=VFS_S_IFDIR|0755U;
        fntab[0].links=2; fntab[0].parent=ZJ_ROOT_INO; fntab[0].name[0]=0;
        fntab[0].atime=fntab[0].mtime=fntab[0].ctime=fnow();
        fake_ready=1;
    }
    sb->ops=&fops; sb->fs=fntab; sb->device=device; strcpy(sb->fs_name,"fake");
    fmounted=1; return 0;
}
int zjfs_periodic(struct vfs_superblock *sb){ (void)sb; return 0; }

/* ---------------- helpers ------------------------------------------------ */
static const struct vfs_cred root={0,0};
static const struct vfs_cred user={500,500};
static struct vfs_file *op(const char *path,uint32_t flags){
    struct vfs_file *f=0;
    int rc=vfs_open(&root,path,flags,0644U,&f);
    if(rc){ printf("DEBUG op(%s,0x%x) rc=%d\n",path,flags,rc); return 0; }
    return f; }

int main(void){
    setvbuf(stdout,0,_IONBF,0);
    memset(&dev,0,sizeof dev); strcpy(dev.name,"vfs0");
    dev.sector_size=512; dev.sectors=IMG_BYTES/512;

    CHECK(vfs_init()==0,"vfs_init");
    CHECK(vfs_init()==0,"vfs_init idempotent");
    CHECK(pc_init()==0,"pc_init");
    CHECK(vfs_mount(&dev,"/",0)==0,"mount root");
    CHECK(vfs_mount(&dev,"/",0)==-SE_BUSY,"double mount same device -> BUSY");

    struct vfs_stat st;
    CHECK(vfs_stat(&root,"/",&st)==0 && VFS_S_ISDIR(st.mode),"stat root is dir");

    /* ---- create/write/read/seek/fstat ---- */
    struct vfs_file *f=op("/hello",VFS_O_CREAT|VFS_O_RDWR);
    CHECK(f!=0,"O_CREAT|O_RDWR");
    const char *msg="Hello, ZEROOS!";
    { int wrc=vfs_write(f,msg,14); printf("DEBUG first write rc=%d\n",wrc);
      CHECK(wrc==14,"write 14"); }
    CHECK(vfs_fsync(f,0)==0,"fsync clean");
    CHECK(vfs_seek(f,0,VFS_SEEK_SET)==0,"seek set");
    char buf[64]; memset(buf,0,sizeof buf);
    CHECK(vfs_read(f,buf,64)==14 && memcmp(buf,msg,14)==0,"read back 14");
    CHECK(vfs_seek(f,0,VFS_SEEK_END)==14,"seek end");
    CHECK(vfs_pwrite(f,"Z",1,7)==1,"pwrite mid");
    CHECK(vfs_pread(f,buf,5,7)==5 && buf[0]=='Z',"pread mid");
    CHECK(vfs_fstat(f,&st)==0 && st.size==14,"fstat size 14");
    vfs_file_put(f);

    /* ---- open flags matrix ---- */
    CHECK(vfs_open(&root,"/hello",VFS_O_RDONLY,0,&f)==0 && f,"reopen existing");
    vfs_file_put(f);
    CHECK(vfs_open(&root,"/hello",VFS_O_CREAT|VFS_O_EXCL,0,&f)==-SE_EXIST,"O_EXCL -> EEXIST");
    CHECK(vfs_open(&root,"/missing",VFS_O_RDONLY,0,&f)==-SE_NOENT,"ENOENT");
    CHECK(vfs_open(&root,"/hello",VFS_O_DIRECTORY,0,&f)==-SE_NOTDIR,"O_DIRECTORY on file");
    CHECK(vfs_open(&root,"/",VFS_O_WRONLY,0,&f)==-SE_ISDIR,"write to dir");
    CHECK(vfs_open(&root,"/hello",VFS_O_CREAT|VFS_O_TRUNC|VFS_O_WRONLY,0,&f)==0 && f,"TRUNC open");
    CHECK(vfs_fstat(f,&st)==0 && st.size==0,"truncated to 0");
    CHECK(vfs_read(f,buf,10)==-SE_BADF,"read on WRONLY -> BADF");
    vfs_file_put(f);
    /* read on write-only fd must be BADF */
    f=op("/hello",VFS_O_WRONLY|VFS_O_CREAT);
    CHECK(f!=0,"wronly open");
    CHECK(vfs_read(f,buf,10)==-SE_BADF,"read on WRONLY -> BADF");
    CHECK(vfs_write(f,"abc",3)==3,"wronly write");
    vfs_file_put(f);
    f=op("/hello",VFS_O_RDONLY);
    CHECK(f!=0,"rdonly reopen");
    CHECK(vfs_write(f,"abc",3)==-SE_BADF,"write on RDONLY -> BADF");
    vfs_file_put(f);

    /* ---- append + truncate grow ---- */
    f=op("/hello",VFS_O_RDWR|VFS_O_APPEND);
    CHECK(f!=0,"append open");
    CHECK(vfs_write(f,"-end",4)==4,"append write");
    CHECK(vfs_fstat(f,&st)==0 && st.size==7,"append at end");
    CHECK(vfs_ftruncate(f,4096*2+10)==0,"ftruncate grow");
    CHECK(vfs_fstat(f,&st)==0 && st.size==8202,"grown size");
    CHECK(vfs_seek(f,8190,VFS_SEEK_SET)==8190,"seek tail");
    CHECK(vfs_read(f,buf,20)==12,"tail read to EOF (8202-8190)");
    CHECK(buf[0]==0 && buf[11]==0,"sparse tail is zero");
    CHECK(vfs_ftruncate(f,3)==0,"ftruncate shrink");
    CHECK(vfs_fstat(f,&st)==0 && st.size==3,"shrunk size");
    vfs_file_put(f);

    /* ---- mkdir / readdir / rmdir ---- */
    CHECK(vfs_mkdir(&root,"/dir",0755)==0,"mkdir");
    CHECK(vfs_mkdir(&root,"/dir",0755)==-SE_EXIST,"mkdir existing");
    f=op("/dir/f",VFS_O_CREAT|VFS_O_RDWR);
    CHECK(f!=0,"create in dir");
    CHECK(vfs_write(f,"xyz",3)==3,"write in dir");
    vfs_file_put(f);
    CHECK(vfs_rmdir(&root,"/dir")==-SE_NOTEMPTY,"rmdir non-empty -> NOTEMPTY");
    struct vfs_dirent de; uint64_t cookie=0; int seen_f=0, entries=0;
    f=op("/dir",VFS_O_RDONLY|VFS_O_DIRECTORY);
    CHECK(f!=0,"opendir");
    while(vfs_readdir(f,&de)==0){ ++entries; if(de.name_len==1&&de.name[0]=='f') seen_f=1; }
    CHECK(entries>=1 && seen_f,"readdir sees f");
    vfs_file_put(f);
    CHECK(vfs_unlink(&root,"/dir/f")==0,"unlink file in dir");
    CHECK(vfs_rmdir(&root,"/dir")==0,"rmdir now empty");
    CHECK(vfs_stat(&root,"/dir",&st)==-SE_NOENT,"dir gone");

    /* ---- rename (move, replace, cycle, no-op) ---- */
    CHECK(vfs_mkdir(&root,"/a",0755)==0,"mkdir a");
    CHECK(vfs_mkdir(&root,"/a/b",0755)==0,"mkdir a/b");
    f=op("/a/b/c",VFS_O_CREAT|VFS_O_RDWR); CHECK(f!=0,"create a/b/c");
    vfs_write(f,"deep",4); vfs_file_put(f);
    CHECK(vfs_rename(&root,"/a/b/c","/a/c")==0,"rename up");
    CHECK(vfs_stat(&root,"/a/c",&st)==0,"renamed present");
    CHECK(vfs_stat(&root,"/a/b/c",&st)==-SE_NOENT,"old name gone");
    CHECK(vfs_rename(&root,"/a","/a/b/evil")==-SE_INVAL,"rename into own descendant -> EINVAL");
    CHECK(vfs_rename(&root,"/a/c","/a/c")==0,"same-inode rename no-op");
    CHECK(vfs_mkdir(&root,"/z",0755)==0,"mkdir z");
    CHECK(vfs_rename(&root,"/a/c","/z")==-SE_ISDIR,"rename file onto dir -> ISDIR");

    /* ---- hard links ---- */
    CHECK(vfs_link(&root,"/a/c","/alias")==0,"hardlink");
    CHECK(vfs_stat(&root,"/a/c",&st)==0,"a/c stat");
    uint64_t ino_z=st.ino;
    CHECK(vfs_stat(&root,"/alias",&st)==0 && st.ino==ino_z,"link same ino");
    CHECK(vfs_link(&root,"/","/loop")==-SE_PERM,"link dir forbidden");
    CHECK(vfs_unlink(&root,"/alias")==0,"unlink alias");
    CHECK(vfs_stat(&root,"/a/c",&st)==0 && st.links==1,"primary survives, links 1");
    f=op("/a/c",VFS_O_RDONLY); CHECK(f!=0,"read via primary after alias unlink");
    memset(buf,0,8);
    CHECK(vfs_read(f,buf,4)==4 && memcmp(buf,"deep",4)==0,"data intact"); vfs_file_put(f);
    CHECK(vfs_rmdir(&root,"/z")==0,"cleanup empty z");

    /* ---- unlink-while-open ---- */
    f=op("/tmpf",VFS_O_CREAT|VFS_O_RDWR); CHECK(f!=0,"create tmpf");
    vfs_write(f,"keep",4);
    CHECK(vfs_unlink(&root,"/tmpf")==0,"unlink open file");
    CHECK(vfs_stat(&root,"/tmpf",&st)==-SE_NOENT,"name gone");
    CHECK(vfs_seek(f,0,VFS_SEEK_SET)==0,"seek unlinked");
    memset(buf,0,8); CHECK(vfs_read(f,buf,4)==4 && memcmp(buf,"keep",4)==0,"unlinked file still reads");
    vfs_file_put(f);   /* last ref -> release -> node freed */
    CHECK(vfs_stat(&root,"/tmpf",&st)==-SE_NOENT,"still gone after close");

    /* ---- permissions ---- */
    f=0; CHECK(vfs_open(&root,"/priv",VFS_O_CREAT|VFS_O_RDWR,0600U,&f)==0 && f,"root creates priv 0600");
    vfs_write(f,"secret",6); vfs_file_put(f);
    CHECK(vfs_open(&user,"/priv",VFS_O_RDONLY,0,&f)==-SE_ACCES,"other -> EACCES");
    CHECK(vfs_chmod(&root,"/priv",0666)==0,"chmod 0666");
    CHECK(vfs_open(&user,"/priv",VFS_O_RDONLY,0,&f)==0,"other ok after chmod");
    vfs_file_put(f);
    CHECK(vfs_chmod(&user,"/priv",0600)==-SE_PERM,"non-owner chmod -> EPERM");
    CHECK(vfs_chown(&user,"/priv",1,1)==-SE_PERM,"non-root chown -> EPERM");
    CHECK(vfs_chmod(&root,"/priv",0600)==0,"root chmod 0600");
    CHECK(vfs_open(&user,"/priv",VFS_O_RDONLY,0,&f)==-SE_ACCES,"other denied after 0600");
    CHECK(vfs_chown(&root,"/priv",500,500)==0,"root chown to user");
    struct vfs_metrics m; vfs_metrics_snapshot(&m);
    CHECK(m.permission_denials>=2,"denial metric");

    /* ---- fdtable ---- */
    struct vfs_fdtable *t=vfs_fdtable_lookup(42,1,1);
    CHECK(t!=0,"fdtable create");
    CHECK(vfs_fdtable_lookup(42,1,1)==t,"fdtable re-lookup");
    CHECK(vfs_fdtable_lookup(42,2,1)!=t,"generation isolation");
    f=op("/hello",VFS_O_RDWR); CHECK(f!=0,"open for fd test");
    int fd=vfs_fd_install(t,f);
    CHECK(fd>=0,"fd install");
    struct vfs_file *g=vfs_fd_get(t,fd);
    CHECK(g==f && f->refcount==2,"fd_get +1");
    int fd2=vfs_fd_dup(t,fd);
    CHECK(fd2>=0 && fd2!=fd && f->refcount==3,"dup +1");
    vfs_file_put(g);                       /* release the fd_get borrow */
    CHECK(vfs_fd_close(t,fd)==0 && f->refcount==1,"close -1");
    CHECK(vfs_fd_close(t,99)==-SE_BADF,"bad fd close");
    vfs_process_exit(42,1);
    vfs_process_exit(42,2);
    vfs_deferred_work();
    vfs_metrics_snapshot(&m);
    CHECK(m.closes>=3,"closes counted");
    CHECK(vfs_fdtable_count()==0,"fdtable freed after exit");

    /* ---- fsync errseq exactly-once (background failure) ---- */
    f=op("/errf",VFS_O_CREAT|VFS_O_RDWR); CHECK(f!=0,"create errf");
    CHECK(vfs_write(f,"data",4)==4,"write errf");
    struct vfs_inode *ei=f->inode;
    /* find the file's data block for targeted writeback failure */
    struct fnode *en=fby(ei->ino); CHECK(en!=0 && en->blk[0]!=0,"errf has block");
    g_failw[g_nfailw++]=(int)en->blk[0];   /* lba == block id (512B sectors: pc uses block*8!) */
    /* NOTE: pc writeback writes at lba=block*8 (8 sectors/page) */
    g_nfailw=0; g_failw[g_nfailw++]=(int)(en->blk[0]*8ULL);
    /* background-style failure: direct writeback, then disarm, then fsync observes once */
    int brc=pc_writeback_mapping(&ei->mapping,1,BLOCK_PRIO_NORMAL);
    printf("DEBUG brc=%d blk=%u failw0=%d\n",brc,(unsigned)en->blk[0],g_failw[0]);
    CHECK(brc==-SE_IO,"background writeback failed");
    g_nfailw=0;
    CHECK(vfs_fsync(f,0)!=0,"first fsync observes the unseen error");
    CHECK(vfs_fsync(f,0)==0,"second fsync: error observed exactly once");
    vfs_file_put(f);

    vfs_metrics_snapshot(&m);
    printf("DEBUG delta opens-closes=%lld files_open=%llu\n",
        (long long)m.opens-(long long)m.closes,(unsigned long long)m.files_open);
    /* ---- sync_all + unmount guards ---- */
    CHECK(vfs_sync_all()==0,"sync_all clean");
    vfs_metrics_snapshot(&m); printf("DEBUG files_open before hold=%llu\n",(unsigned long long)m.files_open);
    f=op("/hold",VFS_O_CREAT|VFS_O_RDWR); CHECK(f!=0,"open hold");
    CHECK(vfs_unmount("/",1)==-SE_BUSY,"unmount with live file -> BUSY");
    vfs_file_put(f);
    /* force unmount while dirty data exists: write then unmount force with failing writeback */
    f=op("/dirty",VFS_O_CREAT|VFS_O_RDWR); CHECK(f!=0,"create dirty");
    vfs_write(f,"flushme",7);
    en=fby(f->inode->ino);
    vfs_file_put(f);
    g_failw[g_nfailw++]=(int)(en->blk[0]*8ULL);
    { int furc=vfs_unmount("/",1); printf("DEBUG force unmount rc=%d\n",furc);
      CHECK(furc==-SE_IO,"force unmount proceeds but reports writeback error"); }
    g_nfailw=0;
    { int src2=vfs_stat(&root,"/dirty",&st); printf("DEBUG post-unmount stat rc=%d\n",src2);
      CHECK(src2==-SE_NOENT,"unmounted -> NOENT"); }
    CHECK(vfs_mount(&dev,"/",0)==0,"remount");
    CHECK(vfs_stat(&root,"/dirty",&st)==0,"file persisted (force unmount)");
    CHECK(vfs_unmount("/",0)==0,"clean unmount");
    CHECK(vfs_mount(&dev,"/",0)==0,"mount again for churn");

    /* ---- inode/dcache churn (> VFS_MAX_INODES=256, > DCACHE=256) ---- */
    char path[32];
    for(int i=0;i<300;i++){
        snprintf(path,sizeof path,"/f%03d",i);
        struct vfs_file *cf=op(path,VFS_O_CREAT|VFS_O_RDWR);
        if(!cf){ bfail("churn create"); break; }
        vfs_write(cf,"x",1);
        vfs_file_put(cf);
    }
    vfs_metrics_snapshot(&m);
    CHECK(m.inodes_cached<=VFS_MAX_INODES,"inode cache bounded during churn");
    /* dcache: repeat stat of a churn file (may be dcache-miss after eviction) */
    CHECK(vfs_stat(&root,"/f000",&st)==0,"stat after churn");
    CHECK(vfs_stat(&root,"/f000",&st)==0,"repeat stat");
    vfs_metrics_snapshot(&m);
    CHECK(m.inode_cache_hits>=1,"inode cache hit");
    /* unlink all churn files (exercises release at scale) */
    for(int i=0;i<300;i++){
        snprintf(path,sizeof path,"/f%03d",i);
        if(vfs_unlink(&root,path)!=0){ bfail("churn unlink"); break; }
    }
    vfs_metrics_snapshot(&m);
    CHECK(m.inodes_cached<64,"inodes released after churn unlink");

    /* ---- D-65 probe: unmount during in-flight resolve ---- */
    f=op("/vicfile",VFS_O_CREAT|VFS_O_RDWR); CHECK(f!=0,"create vicfile");
    vfs_write(f,"v",1); vfs_file_put(f);
    /* evict /vicfile inode + dentry via churn (300 > 256) so next stat misses cache */
    for(int i=0;i<300;i++){
        snprintf(path,sizeof path,"/g%03d",i);
        struct vfs_file *cf=op(path,VFS_O_CREAT|VFS_O_RDWR);
        if(cf){ vfs_write(cf,"y",1); vfs_file_put(cf); }
    }
    strcpy(hook_name,"vicfile"); hook_armed=1;
    int probe_rc=vfs_stat(&root,"/vicfile",&st);
    CHECK(hook_runs==1,"D-65: unmount executed mid-resolve");
    CHECK(hook_unmount_rc==0,"D-65: unmount succeeded while resolve held root ref");
    CHECK(probe_rc==0,"D-65: stale stat succeeded against unmounted fs");
    CHECK(vfs_stat(&root,"/vicfile",&st)==-SE_NOENT,"post-unmount lookup -> NOENT");
    vfs_metrics_snapshot(&m);
    CHECK(m.inodes_cached>0,"D-65: inode slots leaked on dead superblock");
    printf("D-65 probe: hook_runs=%d unmount_rc=%d stale_stat_rc=%d leaked_inodes=%llu\n",
        hook_runs,hook_unmount_rc,probe_rc,(unsigned long long)m.inodes_cached);

    /* remount for a clean final state (best-effort) */
    (void)vfs_mount(&dev,"/",0);

    vfs_metrics_snapshot(&m);
    printf("metrics: opens=%llu closes=%llu reads=%llu writes=%llu lookups=%llu "
           "dcache(h=%llu m=%llu) inode(h=%llu m=%llu) denials=%llu\n",
        (unsigned long long)m.opens,(unsigned long long)m.closes,
        (unsigned long long)m.reads,(unsigned long long)m.writes,
        (unsigned long long)m.lookups,(unsigned long long)m.dcache_hits,
        (unsigned long long)m.dcache_misses,(unsigned long long)m.inode_cache_hits,
        (unsigned long long)m.inode_cache_misses,(unsigned long long)m.permission_denials);

    for(int i=0;i<fn;i++) printf("  FAIL-TYPE %s : %ld\n", fm[i], fv[i]);
    printf("audit_v21_vfs_test: checks=%ld fails=%ld -> %s\n", checks, fails, fails?"FAIL":"ALL PASSED");
    return fails?1:0;
}
