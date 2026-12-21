/*
 * Boot-time hostile ZJFS image certification (gap-closure section L).
 *
 * Every case builds an on-disk state a hostile image could ship - a forged
 * superblock, a dinode with a device/symlink type, a directory record with a
 * zero/unaligned/out-of-range rec_len, a block pointer aimed at metadata,
 * a crafted journal transaction - and asserts the kernel either refuses the
 * image (EUCLEAN/ESTALE/EROFS) or serves it safely, with no panic, no
 * out-of-bounds index and no loop driven by untrusted metadata.
 *
 * The image is a ramdisk formatted fresh for this certification (the
 * functional-test device is reused after its own tree is unmounted; the
 * ramdisk pool is bounded at four devices). Pristine copies of every block
 * a case can touch are snapshotted with ramdisk_peek and restored with
 * ramdisk_poke, so the cases never depend on each other.
 */
#include "ramdisk.h"
#include "storage.h"
#include "vfs.h"
#include "zjfs.h"
#include "../crc.h"
#include "../kstring.h"
#include "../memory.h"

#define MG_CHECK(cond, what) do { if (!(cond)) { \
    klog("ZEROOS: storage fs test FAILED: %s (line %d).", what, __LINE__); \
    return -1; } } while (0)

static const struct vfs_cred mg_root={0,0};

enum {
    MG_SB=0, MG_BACKUP, MG_JOURNAL, MG_JOURNAL1, MG_JOURNAL2, MG_JOURNAL3,
    MG_ITABLE, MG_ROOTBLK, MG_DIRBLK, MG_IND, MG_FILEDATA, MG_IMBMAP, MG_BBMAP,
    MG_WORK, MG_WORK2, MG_PAGES
};

struct mg_disk {
    struct block_device *device;
    uint32_t spb;
    uint64_t total;
    uint64_t data_start;
    uint64_t inode_table_start;
    uint64_t inode_bitmap_start;
    uint64_t block_bitmap_start;
    uint64_t journal_start;
    uint64_t journal_blocks;
    uint64_t inode_count;
    uint64_t root_ino;
    uint64_t dir_ino;
    uint64_t file_ino;
    uint64_t big_ino;
    uint64_t root_block;
    uint64_t dir_block;
    uint64_t file_block;
    uint64_t big_indirect;
    uint8_t *pages[MG_PAGES];
};

static uint8_t *mg_page(struct mg_disk *d, uint32_t index) {
    return d->pages[index];
}

static void mg_wr16(uint8_t *p, uint16_t v) {
    p[0]=(uint8_t)v; p[1]=(uint8_t)(v>>8);
}

static void mg_wr32(uint8_t *p, uint32_t v) {
    p[0]=(uint8_t)v; p[1]=(uint8_t)(v>>8); p[2]=(uint8_t)(v>>16); p[3]=(uint8_t)(v>>24);
}

static uint32_t mg_meta_csum(const uint8_t *block, uint64_t number) {
    return crc32c(block,4092)^(uint32_t)number;
}

static uint32_t mg_dir_csum(const uint8_t *block, uint64_t number) {
    uint32_t crc=crc32c(block,8);
    static const uint8_t zero[4]={0,0,0,0};
    crc=crc32c_update(crc,zero,4);
    crc=crc32c_update(crc,block+12,4096-12);
    return crc^(uint32_t)number;
}

static void mg_seal_dir(uint8_t *block, uint64_t number) {
    mg_wr32(block+8,mg_dir_csum(block,number));
}

static int mg_read_block(struct mg_disk *d, uint64_t block, uint8_t *out) {
    return ramdisk_peek(d->device,block*d->spb,out,d->spb);
}

static int mg_write_block(struct mg_disk *d, uint64_t block, const uint8_t *in) {
    return ramdisk_poke(d->device,block*d->spb,in,d->spb);
}

static int mg_alloc_pages(struct mg_disk *d) {
    for (uint32_t i=0; i<MG_PAGES; ++i) {
        void *page=page_alloc_zero();
        if (!page)
            return -1;
        memset(page,0,ZJ_BLOCK_SIZE);
        d->pages[i]=(uint8_t *)page;
    }
    return 0;
}

static void mg_free_pages(struct mg_disk *d) {
    for (uint32_t i=0; i<MG_PAGES; ++i) {
        if (d->pages[i])
            page_free(d->pages[i]);
        d->pages[i]=0;
    }
}

/* Restore every block the hostile cases may have changed. */
static int mg_restore(struct mg_disk *d) {
    int rc=0;
    if (mg_write_block(d,0,mg_page(d,MG_SB))!=0) rc=-1;
    if (mg_write_block(d,d->total-1U,mg_page(d,MG_BACKUP))!=0) rc=-1;
    for (uint32_t i=0; i<4U; ++i)
        if (mg_write_block(d,d->journal_start+i,
                           mg_page(d,MG_JOURNAL+i))!=0) rc=-1;
    if (mg_write_block(d,d->inode_table_start,mg_page(d,MG_ITABLE))!=0) rc=-1;
    if (mg_write_block(d,d->root_block,mg_page(d,MG_ROOTBLK))!=0) rc=-1;
    if (mg_write_block(d,d->inode_bitmap_start,mg_page(d,MG_IMBMAP))!=0) rc=-1;
    if (mg_write_block(d,d->block_bitmap_start,mg_page(d,MG_BBMAP))!=0) rc=-1;
    if (mg_write_block(d,d->dir_block,mg_page(d,MG_DIRBLK))!=0) rc=-1;
    if (mg_write_block(d,d->big_indirect,mg_page(d,MG_IND))!=0) rc=-1;
    if (mg_write_block(d,d->file_block,mg_page(d,MG_FILEDATA))!=0) rc=-1;
    return rc;
}

/* Format the ramdisk fresh and build the pristine tree: one directory, one
 * 200-byte file, and one 13-block file (spills into the single-indirect
 * block). Then snapshot every block the hostile cases touch. */
static int mg_setup(struct mg_disk *d, struct block_device *device) {
    memset(d,0,sizeof(*d));
    if (mg_alloc_pages(d)!=0)
        return -1;
    uint8_t *work=mg_page(d,MG_WORK);
    uint8_t *other=mg_page(d,MG_WORK2);
    d->device=device;
    d->spb=ZJ_BLOCK_SIZE/block_root(device)->sector_size;
    struct zj_format_options options;
    memset(&options,0,sizeof(options));
    options.label="hostile";
    MG_CHECK(zjfs_format(device,&options)==0,"hostile format");
    MG_CHECK(vfs_mount(device,"/x",0)==0,"hostile base mount");
    MG_CHECK(vfs_mkdir(&mg_root,"/x/dir",0755)==0,"hostile base mkdir");
    uint32_t x=0x1111U;
    for (uint32_t i=200U; i>0; --i) {
        x^=x<<13; x^=x>>17; x^=x<<5;
        work[i-1U]=(uint8_t)x;
    }
    struct vfs_file *f;
    MG_CHECK(vfs_open(&mg_root,"/x/dir/file",VFS_O_CREAT|VFS_O_TRUNC|VFS_O_WRONLY,
                      0644,&f)==0,"hostile base file open");
    MG_CHECK(vfs_write(f,work,200)==200,"hostile base file write");
    vfs_file_put(f);
    MG_CHECK(vfs_open(&mg_root,"/x/dir/big",VFS_O_CREAT|VFS_O_TRUNC|VFS_O_WRONLY,
                      0644,&f)==0,"hostile base big open");
    for (uint32_t i=0; i<13U; ++i) {
        for (uint32_t j=0; j<4096U; ++j)
            other[j]=(uint8_t)(i*31U+j);
        MG_CHECK(vfs_pwrite(f,other,4096,(uint64_t)i*4096U)==4096,
                 "hostile base big write");
    }
    MG_CHECK(vfs_fsync(f,0)==0,"hostile base big fsync");
    vfs_file_put(f);
    struct vfs_stat st;
    MG_CHECK(vfs_stat(&mg_root,"/x/dir",&st)==0,"stat base dir");
    d->dir_ino=st.ino;
    MG_CHECK(vfs_stat(&mg_root,"/x/dir/file",&st)==0,"stat base file");
    d->file_ino=st.ino;
    MG_CHECK(vfs_stat(&mg_root,"/x/dir/big",&st)==0,"stat base big");
    d->big_ino=st.ino;
    MG_CHECK(vfs_unmount("/x",0)==0,"hostile base unmount");
    MG_CHECK(mg_read_block(d,0,work)==0,"read base superblock");
    struct zj_super *sb=(struct zj_super *)work;
    MG_CHECK(sb->magic==ZJ_MAGIC,"base superblock magic");
    d->total=sb->total_blocks;
    d->data_start=sb->data_start;
    d->inode_table_start=sb->inode_table_start;
    d->inode_bitmap_start=sb->inode_bitmap_start;
    d->block_bitmap_start=sb->block_bitmap_start;
    d->journal_start=sb->journal_start;
    d->journal_blocks=sb->journal_blocks;
    d->inode_count=sb->inode_count;
    d->root_ino=sb->root_ino;
    d->root_block=d->data_start;            /* root directory block */
    /* Every inode this test uses must live in the inode-table block that is
     * snapshotted below. */
    MG_CHECK(d->dir_ino<ZJ_INODES_PER_BLOCK &&
             d->file_ino<ZJ_INODES_PER_BLOCK &&
             d->big_ino<ZJ_INODES_PER_BLOCK,
             "test inodes share the first inode-table block");
    MG_CHECK(mg_read_block(d,0,mg_page(d,MG_SB))==0,"snapshot sb");
    MG_CHECK(mg_read_block(d,d->total-1U,mg_page(d,MG_BACKUP))==0,"snapshot backup");
    for (uint32_t i=0; i<4U; ++i)
        MG_CHECK(mg_read_block(d,d->journal_start+i,
                               mg_page(d,MG_JOURNAL+i))==0,"snapshot journal");
    MG_CHECK(mg_read_block(d,d->inode_table_start,mg_page(d,MG_ITABLE))==0,
             "snapshot inode table");
    MG_CHECK(mg_read_block(d,d->inode_bitmap_start,mg_page(d,MG_IMBMAP))==0,
             "snapshot inode bitmap");
    MG_CHECK(mg_read_block(d,d->block_bitmap_start,mg_page(d,MG_BBMAP))==0,
             "snapshot block bitmap");
    /* Locate the directory block and the indirect block from the dinodes. */
    uint8_t *itable=mg_page(d,MG_ITABLE);
    struct zj_dinode *dir=(struct zj_dinode *)(itable+
        ((d->dir_ino%ZJ_INODES_PER_BLOCK)*ZJ_INODE_SIZE));
    struct zj_dinode *file=(struct zj_dinode *)(itable+
        ((d->file_ino%ZJ_INODES_PER_BLOCK)*ZJ_INODE_SIZE));
    struct zj_dinode *big=(struct zj_dinode *)(itable+
        ((d->big_ino%ZJ_INODES_PER_BLOCK)*ZJ_INODE_SIZE));
    d->dir_block=dir->direct[0];
    d->file_block=file->direct[0];
    d->big_indirect=big->indirect;
    MG_CHECK(d->dir_block>=d->data_start && d->dir_block<d->total-1U,
             "base dir block located");
    MG_CHECK(d->file_block>=d->data_start && d->file_block<d->total-1U,
             "base file block located");
    MG_CHECK(d->big_indirect>=d->data_start && d->big_indirect<d->total-1U,
             "base indirect block located");
    MG_CHECK(mg_read_block(d,d->root_block,mg_page(d,MG_ROOTBLK))==0,
             "snapshot root directory block");
    MG_CHECK(mg_read_block(d,d->dir_block,mg_page(d,MG_DIRBLK))==0,
             "snapshot dir block");
    MG_CHECK(mg_read_block(d,d->big_indirect,mg_page(d,MG_IND))==0,
             "snapshot indirect");
    MG_CHECK(mg_read_block(d,d->file_block,mg_page(d,MG_FILEDATA))==0,
             "snapshot data");
    return 0;
}

/* ------------------------------------------------------ superblock attacks */

/* Rebuild the primary superblock with one hostile field (re-sealed so the
 * structural check, not the CRC, must catch it). Variant 15 leaves the CRC
 * stale instead. */
static void mg_mutate_super(uint8_t *blk, int variant, struct mg_disk *d) {
    struct zj_super *sb=(struct zj_super *)blk;
    if (variant==15) {
        sb->checksum^=1U;
        return;
    }
    switch (variant) {
    case 0:  sb->magic=0x12345678U; break;
    case 1:  sb->version=2U; break;
    case 2:  sb->block_size=8192U; break;
    case 3:  sb->inode_size=128U; break;
    case 4:  sb->features_incompat=1U; break;
    case 5:  sb->total_blocks=d->total+1U; break;
    case 6:  sb->total_blocks=255U; break;
    case 7:  sb->inode_count=d->inode_count+1U; break;
    case 8:  sb->journal_blocks=d->total/2U+1U; break;
    case 9:  sb->journal_start=2U; break;
    case 10: sb->inode_bitmap_start=5U; break;
    case 11: sb->data_start=d->total-2U; break;
    case 12: sb->root_ino=5U; break;
    case 13: sb->orphan_head=d->inode_count; break;
    case 14: sb->free_blocks=d->total+1U; break;
    default: break;
    }
    sb->checksum=mg_meta_csum(blk,0);
}

static int mg_superblock_cases(struct mg_disk *d) {
    uint8_t *work=mg_page(d,MG_WORK);
    uint8_t *zero=mg_page(d,MG_WORK2);
    memset(zero,0,ZJ_BLOCK_SIZE);
    for (int variant=0; variant<16; ++variant) {
        memcpy(work,mg_page(d,MG_SB),ZJ_BLOCK_SIZE);
        mg_mutate_super(work,variant,d);
        MG_CHECK(mg_write_block(d,0,work)==0,"superblock variant write");
        MG_CHECK(mg_write_block(d,d->total-1U,zero)==0,
                 "superblock variant clear backup");
        MG_CHECK(zjfs_probe(d->device)!=0,
                 "hostile superblock rejected by probe");
        MG_CHECK(vfs_mount(d->device,"/x",0)!=0,
                 "hostile superblock rejected by mount");
        MG_CHECK(mg_restore(d)==0,"superblock variant restore");
    }
    /* A backup superblock that disagrees with the device geometry is refused. */
    MG_CHECK(mg_write_block(d,0,zero)==0,"clear primary");
    memcpy(work,mg_page(d,MG_BACKUP),ZJ_BLOCK_SIZE);
    ((struct zj_super *)work)->total_blocks=d->total-1U;
    ((struct zj_super *)work)->checksum=mg_meta_csum(work,d->total-1U);
    MG_CHECK(mg_write_block(d,d->total-1U,work)==0,"write mismatched backup");
    MG_CHECK(zjfs_probe(d->device)!=0 && vfs_mount(d->device,"/x",0)!=0,
             "backup superblock geometry mismatch rejected");
    MG_CHECK(mg_restore(d)==0,"backup mismatch restore");
    /* Positive control: a destroyed primary falls back to the valid backup. */
    MG_CHECK(mg_write_block(d,0,zero)==0,"clear primary for fallback");
    MG_CHECK(vfs_mount(d->device,"/x",0)==0,"mount from valid backup");
    struct vfs_stat st;
    MG_CHECK(vfs_stat(&mg_root,"/x/dir/file",&st)==0 && st.size==200U,
             "backup fallback serves the tree");
    MG_CHECK(vfs_unmount("/x",0)==0,"backup fallback unmount");
    MG_CHECK(mg_restore(d)==0,"fallback restore");
    return 0;
}

/* ----------------------------------------------------------- ERROR state */

static int mg_error_state_case(struct mg_disk *d) {
    uint8_t *work=mg_page(d,MG_WORK);
    memcpy(work,mg_page(d,MG_SB),ZJ_BLOCK_SIZE);
    ((struct zj_super *)work)->state=ZJ_STATE_CLEAN|ZJ_STATE_ERROR;
    ((struct zj_super *)work)->checksum=mg_meta_csum(work,0);
    MG_CHECK(mg_write_block(d,0,work)==0,"error-state primary write");
    memcpy(work,mg_page(d,MG_BACKUP),ZJ_BLOCK_SIZE);
    ((struct zj_super *)work)->state=ZJ_STATE_CLEAN|ZJ_STATE_ERROR;
    ((struct zj_super *)work)->checksum=mg_meta_csum(work,d->total-1U);
    MG_CHECK(mg_write_block(d,d->total-1U,work)==0,"error-state backup write");
    MG_CHECK(vfs_mount(d->device,"/x",0)==0,"ERROR-flagged image mounts");
    struct vfs_statfs s;
    MG_CHECK(vfs_statfs("/x",&s)==0 && (s.flags&VFS_SB_RDONLY)!=0,
             "ERROR-flagged image mounts read-only");
    MG_CHECK(vfs_mkdir(&mg_root,"/x/newdir",0755)==-SE_ROFS,
             "ERROR-flagged image refuses mkdir");
    MG_CHECK(vfs_unlink(&mg_root,"/x/dir/file")==-SE_ROFS,
             "ERROR-flagged image refuses unlink");
    struct vfs_stat st;
    MG_CHECK(vfs_stat(&mg_root,"/x/dir/file",&st)==0 && st.size==200U,
             "ERROR-flagged image still reads");
    MG_CHECK(vfs_unmount("/x",0)==0,"ERROR-flagged unmount");
    struct zj_check_report rep;
    MG_CHECK(zjfs_check(d->device,1,&rep)==0 && rep.fatal==0,
             "fsck repair accepts the ERROR-flagged image");
    MG_CHECK(vfs_mount(d->device,"/x",0)==0,"remount after repair");
    MG_CHECK(vfs_statfs("/x",&s)==0 && !(s.flags&(VFS_SB_RDONLY|VFS_SB_ERROR)),
             "repair clears ERROR and restores read-write");
    MG_CHECK(vfs_unmount("/x",0)==0,"unmount after repair");
    MG_CHECK(mg_restore(d)==0,"error-state restore");
    return 0;
}

/* ----------------------------------------------------------- dinode attacks */

static void mg_seal_dinode(struct zj_dinode *node, uint64_t ino) {
    node->checksum=crc32c((const uint8_t *)node,252)^(uint32_t)ino;
}

/* variant 0-4: unsupported types (symlink/char/block/FIFO/socket)
 * variant 5: empty slot, 6: tindirect, 7: oversize size, 8: blocks over the
 * volume, 9: stale checksum (uid flip, not re-sealed). */
static int mg_poke_file_dinode(struct mg_disk *d, int variant) {
    uint8_t *work=mg_page(d,MG_WORK);
    memcpy(work,mg_page(d,MG_ITABLE),ZJ_BLOCK_SIZE);
    struct zj_dinode *node=(struct zj_dinode *)(work+
        ((d->file_ino%ZJ_INODES_PER_BLOCK)*ZJ_INODE_SIZE));
    switch (variant) {
    case 0: node->mode=(uint16_t)(0xA000U|0777U); break;   /* symlink */
    case 1: node->mode=(uint16_t)(0x2000U|0666U); break;   /* char device */
    case 2: node->mode=(uint16_t)(0x6000U|0600U); break;   /* block device */
    case 3: node->mode=(uint16_t)(0x1000U|0644U); break;   /* FIFO */
    case 4: node->mode=(uint16_t)(0xC000U|0644U); break;   /* socket */
    case 5: memset(node,0,sizeof(*node)); break;
    case 6: node->tindirect=1U; break;
    case 7: node->size=ZJ_MAX_FILE_BLOCKS*ZJ_BLOCK_SIZE+1U; break;
    case 8: node->blocks=d->total+1U; break;
    default: node->uid^=1U; break;                         /* stale checksum */
    }
    if (variant!=5 && variant!=9)
        mg_seal_dinode(node,d->file_ino);
    return mg_write_block(d,d->inode_table_start,work);
}

static int mg_poke_dir_dinode(struct mg_disk *d, int variant) {
    uint8_t *work=mg_page(d,MG_WORK);
    memcpy(work,mg_page(d,MG_ITABLE),ZJ_BLOCK_SIZE);
    struct zj_dinode *node=(struct zj_dinode *)(work+
        ((d->dir_ino%ZJ_INODES_PER_BLOCK)*ZJ_INODE_SIZE));
    switch (variant) {
    case 0: node->mode=(uint16_t)(0xA000U|0755U); break;   /* symlink dir */
    case 1: node->mode=(uint16_t)(0x2000U|0755U); break;   /* device dir */
    case 2: node->tindirect=1U; break;
    case 3: node->size=2U*ZJ_BLOCK_SIZE; break;            /* size > blocks */
    case 4: node->size=ZJ_BLOCK_SIZE+1U; break;            /* unaligned size */
    case 5: node->blocks=d->total+1U; break;
    default: node->uid^=1U; break;                         /* stale checksum */
    }
    if (variant!=6)
        mg_seal_dinode(node,d->dir_ino);
    return mg_write_block(d,d->inode_table_start,work);
}

static int mg_dinode_cases(struct mg_disk *d) {
    struct vfs_stat st;
    for (int variant=0; variant<10; ++variant) {
        MG_CHECK(mg_poke_file_dinode(d,variant)==0,"file dinode patch");
        MG_CHECK(vfs_mount(d->device,"/x",0)==0,
                 "hostile file dinode still mounts");
        int rc=vfs_stat(&mg_root,"/x/dir/file",&st);
        if (variant==5)
            MG_CHECK(rc==-SE_STALE,"free inode slot -> ESTALE");
        else
            MG_CHECK(rc==-SE_UCLEAN,"hostile file dinode -> EUCLEAN");
        MG_CHECK(vfs_unmount("/x",0)==0,"hostile file dinode unmount");
        MG_CHECK(mg_restore(d)==0,"file dinode restore");
    }
    for (int variant=0; variant<7; ++variant) {
        MG_CHECK(mg_poke_dir_dinode(d,variant)==0,"dir dinode patch");
        MG_CHECK(vfs_mount(d->device,"/x",0)==0,
                 "hostile dir dinode still mounts");
        MG_CHECK(vfs_stat(&mg_root,"/x/dir",&st)==-SE_UCLEAN,
                 "hostile dir dinode -> EUCLEAN");
        MG_CHECK(vfs_stat(&mg_root,"/x/dir/file",&st)==-SE_UCLEAN,
                 "lookup through hostile dir dinode -> EUCLEAN");
        MG_CHECK(vfs_unmount("/x",0)==0,"hostile dir dinode unmount");
        MG_CHECK(mg_restore(d)==0,"dir dinode restore");
    }
    /* A root inode that is not a directory must refuse the mount outright. */
    uint8_t *work=mg_page(d,MG_WORK);
    memcpy(work,mg_page(d,MG_ITABLE),ZJ_BLOCK_SIZE);
    struct zj_dinode *root=(struct zj_dinode *)(work+
        ((d->root_ino%ZJ_INODES_PER_BLOCK)*ZJ_INODE_SIZE));
    root->mode=(uint16_t)(0xA000U|0755U);
    mg_seal_dinode(root,d->root_ino);
    MG_CHECK(mg_write_block(d,d->inode_table_start,work)==0,"root type patch");
    MG_CHECK(vfs_mount(d->device,"/x",0)==-SE_UCLEAN,
             "hostile root inode type refuses mount");
    MG_CHECK(mg_restore(d)==0,"root type restore");
    return 0;
}

/* ------------------------------------------------------ block map attacks */

static int mg_poke_file_direct(struct mg_disk *d, uint32_t block) {
    uint8_t *work=mg_page(d,MG_WORK);
    memcpy(work,mg_page(d,MG_ITABLE),ZJ_BLOCK_SIZE);
    struct zj_dinode *node=(struct zj_dinode *)(work+
        ((d->file_ino%ZJ_INODES_PER_BLOCK)*ZJ_INODE_SIZE));
    node->direct[0]=block;
    mg_seal_dinode(node,d->file_ino);
    return mg_write_block(d,d->inode_table_start,work);
}

static int mg_poke_big_indirect(struct mg_disk *d, uint32_t block) {
    uint8_t *work=mg_page(d,MG_WORK);
    memcpy(work,mg_page(d,MG_ITABLE),ZJ_BLOCK_SIZE);
    struct zj_dinode *node=(struct zj_dinode *)(work+
        ((d->big_ino%ZJ_INODES_PER_BLOCK)*ZJ_INODE_SIZE));
    node->indirect=block;
    mg_seal_dinode(node,d->big_ino);
    return mg_write_block(d,d->inode_table_start,work);
}

static int mg_pointer_cases(struct mg_disk *d) {
    struct vfs_file *f;
    uint8_t *buf=mg_page(d,MG_WORK2);
    for (int variant=0; variant<4; ++variant) {
        uint32_t target=0;
        if (variant==0) target=1U;                            /* journal block */
        else if (variant==1) target=(uint32_t)(d->total-1U);  /* backup SB */
        else if (variant==2) target=(uint32_t)(d->total+7U);  /* past device */
        else target=(uint32_t)d->inode_table_start;           /* metadata below data */
        MG_CHECK(mg_poke_file_direct(d,target)==0,"file direct patch");
        MG_CHECK(vfs_mount(d->device,"/x",0)==0,"hostile block pointer mounts");
        MG_CHECK(vfs_open(&mg_root,"/x/dir/file",VFS_O_RDONLY,0,&f)==0,
                 "open file with hostile pointer");
        MG_CHECK(vfs_pread(f,buf,200,0)==-SE_UCLEAN,
                 "hostile data block pointer -> EUCLEAN");
        vfs_file_put(f);
        MG_CHECK(vfs_open(&mg_root,"/x/dir/big",VFS_O_RDONLY,0,&f)==0,
                 "open big file beside hostile pointer");
        MG_CHECK(vfs_pread(f,buf,16,0)==16,"big file unaffected");
        vfs_file_put(f);
        MG_CHECK(vfs_unmount("/x",0)==0,"hostile pointer unmount");
        MG_CHECK(mg_restore(d)==0,"hostile pointer restore");
    }
    /* Indirect-block pointer and indirect-block integrity. */
    for (int variant=0; variant<8; ++variant) {
        uint8_t *work=mg_page(d,MG_WORK);
        if (variant<4) {
            uint32_t target=0;
            if (variant==0) target=1U;
            else if (variant==1) target=(uint32_t)(d->total-1U);
            else if (variant==2) target=(uint32_t)(d->total+3U);
            else target=(uint32_t)d->inode_table_start;
            MG_CHECK(mg_poke_big_indirect(d,target)==0,"indirect dinode patch");
        } else {
            memcpy(work,mg_page(d,MG_IND),ZJ_BLOCK_SIZE);
            if (variant==4) {
                /* Wrong owner, CRC re-sealed over the wrong owner. */
                mg_wr32(work+4088,(uint32_t)(d->big_ino+1U));
                mg_wr32(work+4092,mg_meta_csum(work,d->big_indirect));
            } else if (variant==5) {
                /* Stale CRC: data byte flipped, checksum not re-sealed. */
                work[8]^=0x5aU;
            } else if (variant==6) {
                mg_wr32(work,1U);       /* pointer to journal block */
                mg_wr32(work+4092,mg_meta_csum(work,d->big_indirect));
            } else {
                mg_wr32(work,(uint32_t)(d->total-1U));  /* backup SB */
                mg_wr32(work+4092,mg_meta_csum(work,d->big_indirect));
            }
            MG_CHECK(mg_write_block(d,d->big_indirect,work)==0,
                     "indirect block patch");
        }
        MG_CHECK(vfs_mount(d->device,"/x",0)==0,"hostile indirect mounts");
        MG_CHECK(vfs_open(&mg_root,"/x/dir/big",VFS_O_RDONLY,0,&f)==0,
                 "open file with hostile indirect");
        MG_CHECK(vfs_pread(f,buf,16,12U*ZJ_BLOCK_SIZE)==-SE_UCLEAN,
                 "hostile indirect -> EUCLEAN");
        vfs_file_put(f);
        MG_CHECK(vfs_unmount("/x",0)==0,"hostile indirect unmount");
        MG_CHECK(mg_restore(d)==0,"hostile indirect restore");
    }
    return 0;
}

/* --------------------------------------------------- cross-link detection */

static int mg_cross_link_case(struct mg_disk *d) {
    MG_CHECK(mg_poke_file_direct(d,(uint32_t)d->dir_block)==0,"cross-link patch");
    MG_CHECK(vfs_mount(d->device,"/x",0)==0,"cross-linked image mounts");
    struct vfs_file *f;
    MG_CHECK(vfs_open(&mg_root,"/x/dir/file",VFS_O_RDONLY,0,&f)==0,
             "open cross-linked file");
    int64_t n=vfs_pread(f,mg_page(d,MG_WORK2),200,0);
    MG_CHECK(n==200,"cross-linked block read is bounded");
    vfs_file_put(f);
    MG_CHECK(vfs_unmount("/x",0)==0,"cross-linked unmount");
    struct zj_check_report rep;
    MG_CHECK(zjfs_check(d->device,0,&rep)==-SE_UCLEAN,
             "fatal fsck findings fail closed (D-58)");
    MG_CHECK(rep.fatal>0 && rep.structure_errors>0,
             "fsck reports the cross-linked block as fatal");
    MG_CHECK(mg_restore(d)==0,"cross-link restore");
    return 0;
}

/* ----------------------------------------------------- directory records */

/* The directory block of "/x/dir" holds its records from offset 16 ("file"
 * first, then "big"). Each variant re-seals the directory CRC so the
 * record validator itself has to reject the edit. */
static void mg_mutate_dir_block(uint8_t *blk, int variant, struct mg_disk *d) {
    if (variant==9) {
        blk[2000]^=1U;                  /* stale CRC, no re-seal */
        return;
    }
    switch (variant) {
    case 0: mg_wr16(blk+16+4,0); break;                    /* rec_len 0 */
    case 1: mg_wr16(blk+16+4,12); break;                   /* below 8+8 */
    case 2: mg_wr16(blk+16+4,13); break;                   /* unaligned */
    case 3: mg_wr16(blk+16+4,4090); break;                 /* past block */
    case 4: blk[16+6]=0; break;                            /* name_len 0 */
    case 5: blk[16+6]=250; break;                          /* name_len > rec_len */
    case 6: mg_wr32(blk+16,(uint32_t)d->inode_count); break;   /* ino range */
    case 7: mg_wr32(blk,0x4a4a4a4aU); break;               /* bad magic */
    case 8: mg_wr32(blk+4,(uint32_t)(d->dir_ino+1U)); break;   /* bad owner */
    default: break;
    }
    mg_seal_dir(blk,d->dir_block);
}

static int mg_directory_cases(struct mg_disk *d) {
    struct vfs_stat st;
    for (int variant=0; variant<10; ++variant) {
        uint8_t *work=mg_page(d,MG_WORK);
        memcpy(work,mg_page(d,MG_DIRBLK),ZJ_BLOCK_SIZE);
        mg_mutate_dir_block(work,variant,d);
        MG_CHECK(mg_write_block(d,d->dir_block,work)==0,"dir record patch");
        MG_CHECK(vfs_mount(d->device,"/x",0)==0,"hostile dir record mounts");
        MG_CHECK(vfs_stat(&mg_root,"/x/dir/file",&st)==-SE_UCLEAN,
                 "hostile dir record -> EUCLEAN on lookup");
        MG_CHECK(vfs_stat(&mg_root,"/x/dir/big",&st)==-SE_UCLEAN,
                 "hostile dir record rejects every name");
        struct vfs_file *dirf;
        MG_CHECK(vfs_open(&mg_root,"/x/dir",VFS_O_RDONLY,0,&dirf)==0,
                 "open hostile directory");
        struct vfs_dirent de;
        int rc=0;
        for (int i=0; i<3; ++i)
            rc=vfs_readdir(dirf,&de);
        MG_CHECK(rc==-SE_UCLEAN,"hostile dir record -> EUCLEAN on readdir");
        vfs_file_put(dirf);
        MG_CHECK(vfs_unmount("/x",0)==0,"hostile dir record unmount");
        if (variant==0) {
            struct zj_check_report rep;
            int check_rc=zjfs_check(d->device,0,&rep);
            MG_CHECK(rep.fatal>0 || rep.structure_errors>0,
                     "fsck reports malformed directory records");
            MG_CHECK(check_rc==-SE_UCLEAN,
                     "fatal fsck findings fail closed (D-58)");
        }
        MG_CHECK(mg_restore(d)==0,"dir record restore");
    }
    /* A hole in a directory (zero direct[0]) is corruption, not an empty dir. */
    uint8_t *work=mg_page(d,MG_WORK);
    memcpy(work,mg_page(d,MG_ITABLE),ZJ_BLOCK_SIZE);
    struct zj_dinode *node=(struct zj_dinode *)(work+
        ((d->dir_ino%ZJ_INODES_PER_BLOCK)*ZJ_INODE_SIZE));
    node->direct[0]=0;
    mg_seal_dinode(node,d->dir_ino);
    MG_CHECK(mg_write_block(d,d->inode_table_start,work)==0,"dir hole patch");
    MG_CHECK(vfs_mount(d->device,"/x",0)==0,"dir-hole image mounts");
    MG_CHECK(vfs_stat(&mg_root,"/x/dir/file",&st)==-SE_UCLEAN,
             "directory hole -> EUCLEAN");
    MG_CHECK(vfs_unmount("/x",0)==0,"dir-hole unmount");
    MG_CHECK(mg_restore(d)==0,"dir-hole restore");
    return 0;
}

/* --------------------------------------------------------- journal attacks */

/* Build a pending transaction: jsb at j0, descriptor at j0+1, one image at
 * j0+2, commit at j0+3. commit_kind 1 = bad magic, 2 = stale data CRC. */
static int mg_build_journal(struct mg_disk *d, uint64_t target, uint32_t count,
                            uint8_t fill, int commit_kind) {
    uint8_t *work=mg_page(d,MG_WORK);
    uint64_t j0=d->journal_start;
    memset(work,0,ZJ_BLOCK_SIZE);
    struct zj_jsb *jsb=(struct zj_jsb *)work;
    jsb->magic=ZJ_JSB_MAGIC;
    jsb->version=1;
    jsb->sequence=50;
    jsb->blocks=d->journal_blocks;
    jsb->checksum=mg_meta_csum(work,j0);
    if (mg_write_block(d,j0,work)!=0)
        return -1;
    memset(work,0,ZJ_BLOCK_SIZE);
    struct zj_desc *desc=(struct zj_desc *)work;
    desc->magic=ZJ_DESC_MAGIC;
    desc->count=count;
    desc->sequence=51;
    desc->targets[0]=target;
    desc->checksum=mg_meta_csum(work,j0+1U);
    if (mg_write_block(d,j0+1U,work)!=0)
        return -1;
    if (count>ZJ_DESC_MAX)
        return 0;                       /* no commit record: count alone is hostile */
    memset(work,fill,ZJ_BLOCK_SIZE);
    uint32_t crc=crc32c(work,ZJ_BLOCK_SIZE);
    if (mg_write_block(d,j0+2U,work)!=0)
        return -1;
    memset(work,0,ZJ_BLOCK_SIZE);
    struct zj_commit *commit=(struct zj_commit *)work;
    commit->magic=commit_kind==1 ? 0xdeadbeefU : ZJ_COMMIT_MAGIC;
    commit->count=count;
    commit->sequence=51;
    commit->data_crc=commit_kind==2 ? crc^0xffffffffU : crc;
    commit->checksum=mg_meta_csum(work,j0+2U+count);
    return mg_write_block(d,j0+2U+count,work);
}

static int mg_journal_cases(struct mg_disk *d) {
    struct vfs_stat st;
    struct vfs_file *f;
    uint8_t *buf=mg_page(d,MG_WORK2);
    /* (a) targets outside the volume, inside the journal, far past it. */
    MG_CHECK(mg_build_journal(d,d->total,1,0x5aU,0)==0,"journal out-of-volume build");
    MG_CHECK(vfs_mount(d->device,"/x",0)==-SE_UCLEAN,
             "journal target past the volume refused");
    MG_CHECK(mg_restore(d)==0,"journal out-of-volume restore");
    MG_CHECK(mg_build_journal(d,d->total+1000U,1,0x5aU,0)==0,"journal far build");
    MG_CHECK(vfs_mount(d->device,"/x",0)==-SE_UCLEAN,
             "journal target far past the volume refused");
    MG_CHECK(mg_restore(d)==0,"journal far restore");
    MG_CHECK(mg_build_journal(d,d->journal_start+1U,1,0x5aU,0)==0,
             "journal self-target build");
    MG_CHECK(vfs_mount(d->device,"/x",0)==-SE_UCLEAN,
             "journal target inside the journal refused");
    MG_CHECK(mg_restore(d)==0,"journal self-target restore");
    /* (b) a descriptor count beyond ZJ_DESC_MAX is discarded and the mount
     * proceeds untouched. */
    MG_CHECK(mg_build_journal(d,d->file_block,0xffffU,0x5aU,0)==0,
             "journal huge count build");
    MG_CHECK(vfs_mount(d->device,"/x",0)==0,
             "huge descriptor count discarded at mount");
    MG_CHECK(vfs_stat(&mg_root,"/x/dir/file",&st)==0 && st.size==200U,
             "files intact after discarded huge descriptor");
    MG_CHECK(vfs_unmount("/x",0)==0,"huge descriptor unmount");
    MG_CHECK(mg_restore(d)==0,"huge descriptor restore");
    /* (c) bad commit magic / stale data CRC: transaction discarded, target
     * block untouched. */
    for (int kind=1; kind<=2; ++kind) {
        MG_CHECK(mg_build_journal(d,d->file_block,1,0x5aU,kind)==0,
                 "journal torn-commit build");
        MG_CHECK(vfs_mount(d->device,"/x",0)==0,"torn journal discarded at mount");
        MG_CHECK(vfs_open(&mg_root,"/x/dir/file",VFS_O_RDONLY,0,&f)==0,
                 "open file after torn journal");
        MG_CHECK(vfs_pread(f,buf,200,0)==200 &&
                 memcmp(buf,mg_page(d,MG_FILEDATA),200)==0,
                 "file data untouched by discarded journal");
        vfs_file_put(f);
        MG_CHECK(vfs_unmount("/x",0)==0,"torn journal unmount");
        MG_CHECK(mg_restore(d)==0,"torn journal restore");
    }
    /* (d) Positive control: a well-formed transaction is applied to its
     * target and to nothing else. */
    MG_CHECK(mg_build_journal(d,d->file_block,1,0x5aU,0)==0,"journal replay build");
    MG_CHECK(vfs_mount(d->device,"/x",0)==0,"valid pending journal replays");
    MG_CHECK(vfs_open(&mg_root,"/x/dir/file",VFS_O_RDONLY,0,&f)==0,
             "open file after journal replay");
    MG_CHECK(vfs_pread(f,buf,200,0)==200,"read replayed block");
    int match=1;
    for (uint32_t i=0; i<200U; ++i)
        if (buf[i]!=0x5aU)
            match=0;
    MG_CHECK(match,"replayed image content is exact");
    vfs_file_put(f);
    MG_CHECK(vfs_unmount("/x",0)==0,"journal replay unmount");
    MG_CHECK(mg_restore(d)==0,"journal replay restore");
    return 0;
}

/* ------------------------------------------- special files / mount policy */

static int mg_policy_cases(struct mg_disk *d) {
    /* Mount-option and mount-argument policy (no user mount syscall exists;
     * the kernel API is closed to unknown flags and malformed mount points). */
    MG_CHECK(vfs_mount(0,"/x",0)==-SE_INVAL,"NULL device mount rejected");
    MG_CHECK(vfs_mount(d->device,"x",0)==-SE_INVAL,"relative mount path rejected");
    MG_CHECK(vfs_mount(d->device,"/a/b",0)==-SE_INVAL,"nested mount path rejected");
    MG_CHECK(vfs_mount(d->device,"/x",0x80U)==-SE_INVAL,"unknown mount flag rejected");
    char longpath[40];
    longpath[0]='/';
    for (uint32_t i=1; i<36U; ++i)
        longpath[i]='m';
    longpath[36]=0;
    MG_CHECK(vfs_mount(d->device,longpath,0)==-SE_NAMETOOLONG,
             "over-long mount point rejected");
    MG_CHECK(vfs_mount(d->device,"/x",VFS_SB_RDONLY)==0,"read-only mount accepted");
    struct vfs_statfs s;
    MG_CHECK(vfs_statfs("/x",&s)==0 && (s.flags&VFS_SB_RDONLY)!=0,
             "read-only mount honoured");
    struct vfs_file *f;
    MG_CHECK(vfs_open(&mg_root,"/x/dir/file",VFS_O_RDONLY,0,&f)==0,
             "read-only mount still serves reads");
    vfs_file_put(f);
    MG_CHECK(vfs_mkdir(&mg_root,"/x/denied",0755)==-SE_ROFS,
             "read-only mount refuses writes");
    MG_CHECK(vfs_unmount("/x",0)==0,"read-only unmount");
    MG_CHECK(mg_restore(d)==0,"mount policy restore");
    /* Special-file policy: the only inode types that can exist are regular
     * files and directories. Type bits in a create mode or a chmod request
     * are ignored, directories cannot be hard-linked, and every visible
     * inode reports REG or DIR. */
    MG_CHECK(vfs_mount(d->device,"/x",0)==0,"policy mount");
    struct vfs_stat st;
    MG_CHECK(vfs_mkdir(&mg_root,"/x/devdir",0xF755)==0,"mkdir device-mode");
    MG_CHECK(vfs_stat(&mg_root,"/x/devdir",&st)==0 && VFS_S_ISDIR(st.mode),
             "mkdir type stays directory");
    MG_CHECK(vfs_open(&mg_root,"/x/devfile",VFS_O_CREAT|VFS_O_WRONLY,0x2644,&f)==0,
             "open device-mode");
    vfs_file_put(f);
    MG_CHECK(vfs_stat(&mg_root,"/x/devfile",&st)==0 && VFS_S_ISREG(st.mode),
             "created type stays regular");
    MG_CHECK(vfs_chmod(&mg_root,"/x/devfile",0xA777)==0,"chmod with type bits");
    MG_CHECK(vfs_stat(&mg_root,"/x/devfile",&st)==0 && VFS_S_ISREG(st.mode),
             "chmod keeps the regular type");
    MG_CHECK(vfs_link(&mg_root,"/x/devdir","/x/devdir-link")==-SE_PERM,
             "directory hard link refused");
    struct vfs_file *dirf;
    MG_CHECK(vfs_open(&mg_root,"/x",VFS_O_RDONLY|VFS_O_DIRECTORY,0,&dirf)==0,
             "open policy root");
    struct vfs_dirent de;
    int bad=0;
    uint32_t entries=0;
    while (vfs_readdir(dirf,&de)==1) {
        if ((de.name_len==1 && de.name[0]=='.') ||
            (de.name_len==2 && de.name[0]=='.' && de.name[1]=='.'))
            continue;
        char path[300];
        if (de.name_len+4U>=sizeof(path)) {
            bad=1;
            continue;
        }
        ksnprintf(path,sizeof(path),"/x/%s",de.name);
        struct vfs_stat cst;
        if (vfs_stat(&mg_root,path,&cst)!=0 ||
            (!VFS_S_ISREG(cst.mode) && !VFS_S_ISDIR(cst.mode)))
            bad=1;
        ++entries;
    }
    vfs_file_put(dirf);
    MG_CHECK(!bad && entries>=3U,"all visible inodes are regular or directory");
    MG_CHECK(vfs_unlink(&mg_root,"/x/devfile")==0 &&
             vfs_rmdir(&mg_root,"/x/devdir")==0,"policy cleanup");
    MG_CHECK(vfs_unmount("/x",0)==0,"policy unmount");
    MG_CHECK(mg_restore(d)==0,"policy restore");
    return 0;
}

/* -------------------------------------------------- path parsing fuzzing */

static int mg_path_cases(struct mg_disk *d) {
    MG_CHECK(vfs_mount(d->device,"/x",0)==0,"path mount");
    struct vfs_stat st;
    char path[320];
    static const char alphabet[8]={'/','/','.', '.', 'a', 'b', (char)0x80U, (char)0xffU};
    uint32_t x=0x9e3779b9U;
    int bad=0;
    for (uint32_t round=0; round<300U; ++round) {
        x^=x<<13; x^=x>>17; x^=x<<5;
        uint32_t length=1U+(x%300U);
        if (length>=sizeof(path))
            length=(uint32_t)sizeof(path)-1U;
        path[0]='/';
        for (uint32_t i=1; i<length; ++i) {
            x^=x<<13; x^=x>>17; x^=x<<5;
            path[i]=alphabet[x%8U];
        }
        path[length]=0;
        if (vfs_stat(&mg_root,path,&st)>0)
            bad=1;
    }
    MG_CHECK(!bad,"fuzzed paths return 0 or a negative errno");
    MG_CHECK(vfs_stat(&mg_root,0,&st)==-SE_INVAL,"NULL path rejected");
    for (uint32_t i=0; i<257U; ++i)
        path[i]='a';
    path[0]='/';
    path[257]=0;
    MG_CHECK(vfs_stat(&mg_root,path,&st)==-SE_NAMETOOLONG,
             "257-byte path rejected with ENAMETOOLONG");
    MG_CHECK(vfs_stat(&mg_root,"/x/../../../../etc",&st)==-SE_NOENT,
             "dotdot never escapes the mount root");
    MG_CHECK(vfs_stat(&mg_root,"/x/dir/..",&st)==0 && VFS_S_ISDIR(st.mode),
             "dotdot resolves inside the mount");
    MG_CHECK(vfs_stat(&mg_root,"/x/dir////file",&st)==0 && st.size==200U,
             "repeated slashes collapse");
    MG_CHECK(vfs_stat(&mg_root,"x/dir/file",&st)==-SE_INVAL,
             "relative path rejected");
    MG_CHECK(vfs_unmount("/x",0)==0,"path unmount");
    MG_CHECK(mg_restore(d)==0,"path restore");
    return 0;
}

/* ------------------------------------------------- fatal fsck fail-closed */

/* D-58: when fsck finds unrepairable structural damage (a cross-linked or
 * unreadable inode), the check return code must report it and the ERROR
 * flag must stay sticky, so the next mount is read-only instead of serving
 * writes on top of corrupt metadata. */
static int mg_fatal_fsck_case(struct mg_disk *d) {
    uint8_t *work=mg_page(d,MG_WORK);
    struct zj_check_report rep;
    /* (a) Unreadable inode: fsck reports it as fatal, the sticky ERROR flag
     * survives the repair attempt, and the next read-write mount is therefore
     * read-only instead of writing on top of corrupt metadata. The huge-file
     * inode is used rather than a directory: its blocks are still reachable
     * from /x/dir, so the repair cannot move other inodes into lost+found and
     * mutate blocks outside this test's snapshot. */
    memcpy(work,mg_page(d,MG_ITABLE),ZJ_BLOCK_SIZE);
    struct zj_dinode *big=(struct zj_dinode *)(work+
        ((d->big_ino%ZJ_INODES_PER_BLOCK)*ZJ_INODE_SIZE));
    big->checksum^=0xFFU;               /* unrepairable: the record is gone */
    MG_CHECK(mg_write_block(d,d->inode_table_start,work)==0,"fatal fsck inode patch");
    MG_CHECK(zjfs_check(d->device,1,&rep)==-SE_UCLEAN,
             "repair of fatal inode damage fails closed (D-58)");
    MG_CHECK(rep.fatal>0,"fsck reports the damaged inode as fatal");
    /* ERROR stays set in the superblock, so a mount that can load its root is
     * forced read-only instead of serving writes over corrupt metadata. */
    MG_CHECK(mg_read_block(d,0,work)==0,"read superblock after fatal repair");
    MG_CHECK((((struct zj_super *)work)->state&ZJ_STATE_ERROR)!=0,
             "fatal repair leaves ERROR sticky in the superblock");
    struct vfs_statfs s;
    MG_CHECK(vfs_mount(d->device,"/x",0)==0,"ERROR-flagged image still mounts");
    MG_CHECK(vfs_statfs("/x",&s)==0 && (s.flags&VFS_SB_RDONLY)!=0,
             "fatal repair leaves ERROR sticky: mount is read-only");
    MG_CHECK(vfs_unmount("/x",0)==0,"ERROR-flagged fatal unmount");
    MG_CHECK(mg_restore(d)==0,"fatal fsck restore");

    /* (b) Unreadable root inode: a read-only scan still fails closed, and the
     * mount cannot load the root at all, so it is refused outright — strictly
     * stronger than the read-only mount above. The read-only scan is used on
     * purpose: a repair would move the now-unreachable inodes into lost+found
     * and mutate blocks outside this test's snapshot. */
    memcpy(work,mg_page(d,MG_ITABLE),ZJ_BLOCK_SIZE);
    struct zj_dinode *root=(struct zj_dinode *)(work+
        ((d->root_ino%ZJ_INODES_PER_BLOCK)*ZJ_INODE_SIZE));
    root->checksum^=0xFFU;
    MG_CHECK(mg_write_block(d,d->inode_table_start,work)==0,"fatal fsck root patch");
    MG_CHECK(zjfs_check(d->device,0,&rep)==-SE_UCLEAN,
             "read-only scan of a damaged root inode fails closed (D-58)");
    MG_CHECK(rep.fatal>0,"fsck reports the damaged root inode as fatal");
    MG_CHECK(vfs_mount(d->device,"/x",0)!=0,
             "damaged root inode refuses the mount entirely");
    MG_CHECK(mg_restore(d)==0,"fatal fsck root restore");

    /* The restored pristine image mounts read-write again. */
    MG_CHECK(vfs_mount(d->device,"/x",0)==0,"restored image mounts again");
    MG_CHECK(vfs_statfs("/x",&s)==0 && (s.flags&VFS_SB_RDONLY)==0,
             "restored image mounts read-write");
    MG_CHECK(vfs_unmount("/x",0)==0,"restored image unmount");
    return 0;
}

int storage_selftest_malicious(void) {
    /* Reuses the functional-test ramdisk: the ramdisk pool is bounded. */
    struct block_device *device=block_find("ramfs0");
    if (!device)
        return -1;
    static struct mg_disk disk;
    memset(&disk,0,sizeof(disk));
    if (mg_setup(&disk,device)!=0) {
        mg_free_pages(&disk);
        return -1;
    }
    int rc=0;
#define MG_RUN(call, what) do { if (!rc) rc=(call); \
    if (!rc) klog("ZEROOS: storage malicious-image case %s passed.", what); } while (0)
    MG_RUN(mg_policy_cases(&disk),"mount-special-file-policy");
    MG_RUN(mg_superblock_cases(&disk),"superblock-validation");
    MG_RUN(mg_error_state_case(&disk),"error-state");
    MG_RUN(mg_dinode_cases(&disk),"dinode-validation");
    MG_RUN(mg_pointer_cases(&disk),"block-pointer-validation");
    MG_RUN(mg_cross_link_case(&disk),"cross-link-detection");
    MG_RUN(mg_directory_cases(&disk),"directory-record-validation");
    MG_RUN(mg_journal_cases(&disk),"journal-validation");
    MG_RUN(mg_path_cases(&disk),"path-parsing");
    MG_RUN(mg_fatal_fsck_case(&disk),"fatal-fsck-fail-closed");
#undef MG_RUN
    (void)mg_restore(&disk);
    mg_free_pages(&disk);
    if (rc==0)
        klog("ZEROOS: storage malicious-image metadata self-test passed.");
    return rc;
}
