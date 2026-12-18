/* Block-layer self-tests on ramdisks (no hardware dependency). */
#include "block.h"
#include "ramdisk.h"
#include "storage.h"
#include "../kstring.h"
#include "../memory.h"
#include "../task.h"
#include "../timer.h"

#define TB_CHECK(cond, what) do { if (!(cond)) { \
    klog("ZEROOS: storage block test FAILED: %s (line %d).", what, __LINE__); \
    return -1; } } while (0)

static struct block_request *tb_async(struct block_device *device, uint32_t op,
                                      uint64_t lba, void *buffer, uint32_t bytes,
                                      uint8_t priority) {
    struct block_request *request=block_request_alloc(device,priority,1);
    if (!request)
        return 0;
    request->op=(uint8_t)op;
    request->lba=lba;
    if (op!=BLOCK_OP_FLUSH &&
        block_request_add_buffer(request,(uint64_t)buffer,bytes)!=0) {
        block_request_free(request);
        return 0;
    }
    block_submit(device,request);
    return request;
}

static int tb_finish(struct block_request *request) {
    int rc=block_wait(request);
    block_request_free(request);
    return rc;
}

static void tb_fill(uint8_t *buffer, uint64_t length, uint32_t seed) {
    for (uint64_t i=0; i<length; ++i)
        buffer[i]=(uint8_t)((i*31U)^(seed*131U)^(i>>9));
}

static int tb_basic(struct block_device *disk, uint8_t *a, uint8_t *b) {
    tb_fill(a,65536,1);
    TB_CHECK(block_rw(disk,BLOCK_OP_WRITE,64,a,65536,BLOCK_PRIO_FOREGROUND)==0,
             "64 KiB write");
    memset(b,0,65536);
    TB_CHECK(block_rw(disk,BLOCK_OP_READ,64,b,65536,BLOCK_PRIO_FOREGROUND)==0,
             "64 KiB read");
    TB_CHECK(memcmp(a,b,65536)==0,"read-back matches");
    TB_CHECK(block_rw(disk,BLOCK_OP_READ,disk->sectors-1,b,1024,
                      BLOCK_PRIO_FOREGROUND)==-SE_INVAL,"out-of-range rejected");
    TB_CHECK(block_rw(disk,BLOCK_OP_READ,0,b,100,BLOCK_PRIO_FOREGROUND)==-SE_INVAL,
             "partial sector rejected");
    TB_CHECK(block_flush(disk,BLOCK_PRIO_FOREGROUND)==0,"flush");
    return 0;
}

/* Sequential 4 KiB writes queued behind a stalled head are back-merged.
 * (Pool of a depth-1 device is 8 requests: 1 in flight + 7 queued.) */
static int tb_merge(struct block_device *disk, uint8_t *a, uint8_t *b) {
    struct block_request *r[8];
    struct block_stats before, after;
    block_stats_snapshot(disk,&before,0,0);
    tb_fill(a,7*4096,7);
    ramdisk_pause(disk,1);
    ramdisk_trace_reset(disk);
    r[0]=tb_async(disk,BLOCK_OP_WRITE,4096,b,4096,BLOCK_PRIO_NORMAL);
    for (uint32_t i=1; i<8; ++i)
        r[i]=tb_async(disk,BLOCK_OP_WRITE,2048+(i-1)*8,a+(i-1)*4096,4096,
                      BLOCK_PRIO_NORMAL);
    ramdisk_pause(disk,0);
    for (uint32_t i=0; i<8; ++i)
        TB_CHECK(r[i] && tb_finish(r[i])==0,"merged write completes");
    block_stats_snapshot(disk,&after,0,0);
    TB_CHECK(after.merges-before.merges==6,"6 back-merges");
    struct ramdisk_info info;
    ramdisk_info(disk,&info);
    TB_CHECK(info.trace_count==2 && info.trace[1]==2048,"one merged dispatch");
    memset(b,0,7*4096);
    TB_CHECK(block_rw(disk,BLOCK_OP_READ,2048,b,7*4096,BLOCK_PRIO_NORMAL)==0,
             "merged read-back");
    TB_CHECK(memcmp(a,b,7*4096)==0,"merged data intact");
    return 0;
}

/* HDD media: C-SCAN from the head position, wrapping to the lowest LBA. */
static int tb_cscan(struct block_device *hdd, uint8_t *buffer) {
    static const uint64_t lbas[5]={800,100,500,300,900};
    static const uint64_t expected[6]={600,800,900,100,300,500};
    struct block_request *r[6];
    ramdisk_pause(hdd,1);
    ramdisk_trace_reset(hdd);
    r[0]=tb_async(hdd,BLOCK_OP_READ,600,buffer,512,BLOCK_PRIO_NORMAL);
    for (uint32_t i=0; i<5; ++i)
        r[i+1]=tb_async(hdd,BLOCK_OP_READ,lbas[i],buffer+512*(i+1),512,
                        BLOCK_PRIO_NORMAL);
    ramdisk_pause(hdd,0);
    for (uint32_t i=0; i<6; ++i)
        TB_CHECK(r[i] && tb_finish(r[i])==0,"elevator read");
    struct ramdisk_info info;
    ramdisk_info(hdd,&info);
    TB_CHECK(info.trace_count==6,"elevator dispatch count");
    for (uint32_t i=0; i<6; ++i)
        TB_CHECK(info.trace[i]==expected[i],"C-SCAN order");
    return 0;
}

/* Foreground overtakes queued background; background aging promotes. */
static int tb_priority(struct block_device *disk, uint8_t *buffer) {
    struct block_request *r[5];
    ramdisk_pause(disk,1);
    ramdisk_trace_reset(disk);
    r[0]=tb_async(disk,BLOCK_OP_READ,10,buffer,512,BLOCK_PRIO_NORMAL);
    r[1]=tb_async(disk,BLOCK_OP_READ,1000,buffer+512,512,BLOCK_PRIO_BACKGROUND);
    r[2]=tb_async(disk,BLOCK_OP_READ,2000,buffer+1024,512,BLOCK_PRIO_BACKGROUND);
    r[3]=tb_async(disk,BLOCK_OP_READ,3000,buffer+1536,512,BLOCK_PRIO_FOREGROUND);
    r[4]=tb_async(disk,BLOCK_OP_READ,4000,buffer+2048,512,BLOCK_PRIO_NORMAL);
    ramdisk_pause(disk,0);
    for (uint32_t i=0; i<5; ++i)
        TB_CHECK(r[i] && tb_finish(r[i])==0,"priority read");
    struct ramdisk_info info;
    ramdisk_info(disk,&info);
    TB_CHECK(info.trace_count==5 && info.trace[1]==3000 && info.trace[2]==4000 &&
             info.trace[3]==1000 && info.trace[4]==2000,"FG > NORMAL > BG order");

    /* Aging: with a 2-tick threshold an old background request is promoted
     * ahead of newer foreground work. */
    struct block_stats before, after;
    block_stats_snapshot(disk,&before,0,0);
    uint32_t saved_aging=disk->aging_ticks;
    disk->aging_ticks=2;
    ramdisk_pause(disk,1);
    ramdisk_trace_reset(disk);
    r[0]=tb_async(disk,BLOCK_OP_READ,10,buffer,512,BLOCK_PRIO_NORMAL);
    r[1]=tb_async(disk,BLOCK_OP_READ,5000,buffer+512,512,BLOCK_PRIO_BACKGROUND);
    task_sleep_ticks(6);
    r[2]=tb_async(disk,BLOCK_OP_READ,6000,buffer+1024,512,BLOCK_PRIO_FOREGROUND);
    ramdisk_pause(disk,0);
    for (uint32_t i=0; i<3; ++i)
        TB_CHECK(r[i] && tb_finish(r[i])==0,"aging read");
    disk->aging_ticks=saved_aging;
    ramdisk_info(disk,&info);
    block_stats_snapshot(disk,&after,0,0);
    TB_CHECK(info.trace_count==3 && info.trace[1]==5000,"aged BG promoted");
    TB_CHECK(after.aging_promotions>before.aging_promotions,"aging accounted");
    return 0;
}

/* A flush is a barrier: W1 completes before FLUSH, W2 waits for FLUSH. */
static int tb_barrier(struct block_device *disk, uint8_t *buffer) {
    struct block_request *r[3];
    struct block_fault fault;
    struct ramdisk_info info;
    uint32_t saved_depth=disk->queue_depth;
    uint32_t saved_timeout=disk->timeout_ticks;
    disk->queue_depth=4;
    disk->timeout_ticks=100000;

    /* A pending barrier holds later work until all earlier I/O completes. */
    ramdisk_pause(disk,1);
    ramdisk_trace_reset(disk);
    r[0]=tb_async(disk,BLOCK_OP_WRITE,100,buffer,512,BLOCK_PRIO_NORMAL);
    r[1]=tb_async(disk,BLOCK_OP_FLUSH,0,0,0,BLOCK_PRIO_NORMAL);
    r[2]=tb_async(disk,BLOCK_OP_WRITE,200,buffer,512,BLOCK_PRIO_FOREGROUND);
    ramdisk_info(disk,&info);
    TB_CHECK(info.trace_count==1,"barrier holds later write");
    ramdisk_pause(disk,0);
    for (uint32_t i=0; i<3; ++i)
        TB_CHECK(r[i] && tb_finish(r[i])==0,"barrier requests complete");
    ramdisk_info(disk,&info);
    TB_CHECK(info.trace_count==3 && info.trace[0]==100 && info.trace[1]==~0ULL &&
             info.trace[2]==200,"W1, FLUSH, W2 order");

    /* Once dispatched, FLUSH is removed from flush_waiting but must remain
     * the active sequence barrier until block_complete() retires it. A
     * one-shot STALL leaves it in-flight long enough to inspect the queue. */
    memset(&fault,0,sizeof(fault));
    fault.mode=BLOCK_FAULT_STALL;
    fault.op_mask=1U<<BLOCK_OP_FLUSH;
    fault.remaining=1;
    block_fault_set(disk,&fault);
    ramdisk_pause(disk,1);
    ramdisk_trace_reset(disk);
    r[0]=tb_async(disk,BLOCK_OP_WRITE,300,buffer,512,BLOCK_PRIO_NORMAL);
    r[1]=tb_async(disk,BLOCK_OP_FLUSH,0,0,0,BLOCK_PRIO_NORMAL);
    r[2]=tb_async(disk,BLOCK_OP_WRITE,400,buffer,512,BLOCK_PRIO_FOREGROUND);
    ramdisk_pause(disk,0);
    ramdisk_info(disk,&info);
    TB_CHECK(r[1] && r[1]->state==BLOCK_REQ_DISPATCHED,
             "stalled flush remains in-flight");
    TB_CHECK(r[2] && r[2]->state==BLOCK_REQ_QUEUED,
             "post-flush write remains queued behind in-flight barrier");
    TB_CHECK(info.trace_count==1 && info.trace[0]==300,
             "post-flush write not submitted before flush completion");

    block_fault_clear(disk);
    /* The fault shim owns no hardware request; complete its in-flight slot
     * explicitly to exercise the normal barrier-release path. */
    block_complete(r[1],0);
    for (uint32_t i=0; i<3; ++i)
        TB_CHECK(r[i] && tb_finish(r[i])==0,"in-flight barrier requests complete");
    ramdisk_info(disk,&info);
    TB_CHECK(info.trace_count==2 && info.trace[0]==300 && info.trace[1]==400,
             "post-flush write dispatches after flush completion");
    TB_CHECK(block_idle(disk),"flush barrier test drains queue");
    klog("ZEROOS: storage block in-flight flush barrier passed.");

    disk->queue_depth=saved_depth;
    disk->timeout_ticks=saved_timeout;
    return 0;
}


/* A stale driver callback may observe a request object after it has already
 * been unlinked from the in-flight list. Recreate that state explicitly:
 * state still says DISPATCHED, but the device no longer owns the request. */
static int tb_duplicate_completion(struct block_device *disk, uint8_t *buffer) {
    uint32_t free_before=disk->pool_free_count;
    struct block_request *request=tb_async(disk,BLOCK_OP_READ,32,buffer,512,
                                            BLOCK_PRIO_NORMAL);
    struct block_stats before,after;
    uint32_t inflight=0;

    TB_CHECK(request!=0,"duplicate completion request allocated");
    TB_CHECK(block_wait(request)==0,"first completion succeeds");
    block_stats_snapshot(disk,&before,0,&inflight);
    TB_CHECK(inflight==0,"first completion removed in-flight request");

    request->state=BLOCK_REQ_DISPATCHED;
    block_complete(request,0);
    block_stats_snapshot(disk,&after,0,&inflight);
    TB_CHECK(inflight==0 && block_idle(disk),
             "stale duplicate does not underflow in-flight accounting");
    TB_CHECK(after.completed[BLOCK_OP_READ]==before.completed[BLOCK_OP_READ] &&
             after.errors[BLOCK_OP_READ]==before.errors[BLOCK_OP_READ],
             "stale duplicate is not accounted twice");
    /* The DISPATCHED state above is synthetic: the request has already
     * completed and is no longer on the in-flight list. Restore its terminal
     * state so the lifecycle-checked free returns this slot to the pool. */
    request->state=BLOCK_REQ_COMPLETE;
    block_request_free(request);
    TB_CHECK(disk->pool_free_count==free_before,
             "duplicate-completion probe returns request slot");
    klog("ZEROOS: block duplicate completion ignored.\n");
    return 0;
}

/* A watchdog scan may retain a request pointer after dropping the
 * device lock. If the request completes, is freed, and the pool reuses that
 * slot before the scan claims it, the old pointer must not time out the new
 * submission. */
static int tb_watchdog_reuse_aba(struct block_device *disk, uint8_t *buffer) {
    struct block_fault fault;
    struct block_request *first,*second;
    struct block_stats before,after;
    uint64_t stale_sequence;
    uint32_t inflight=0;
    uint32_t saved_timeout=disk->timeout_ticks;
    disk->timeout_ticks=0xffffffffU;

    memset(&fault,0,sizeof(fault));
    fault.mode=BLOCK_FAULT_STALL;
    fault.op_mask=1U<<BLOCK_OP_READ;
    fault.remaining=1;
    block_fault_set(disk,&fault);
    first=tb_async(disk,BLOCK_OP_READ,80,buffer,512,BLOCK_PRIO_NORMAL);
    TB_CHECK(first && first->state==BLOCK_REQ_DISPATCHED,
             "first watchdog request stalled in flight");
    stale_sequence=first->sequence;

    block_fault_clear(disk);
    block_complete(first,0);
    TB_CHECK(block_wait(first)==0,"first request completed before stale timeout");
    block_request_free(first);

    fault.remaining=1;
    block_fault_set(disk,&fault);
    second=tb_async(disk,BLOCK_OP_READ,81,buffer,512,BLOCK_PRIO_NORMAL);
    TB_CHECK(second==first,"request pool reused the same slot");
    TB_CHECK(second->state==BLOCK_REQ_DISPATCHED &&
             second->sequence!=stale_sequence,
             "reused slot has a new in-flight submission identity");
    block_stats_snapshot(disk,&before,0,&inflight);
    TB_CHECK(inflight==1,"replacement request remains in flight");

    TB_CHECK(block_timeout_stalled_request(second,stale_sequence)==0,
             "stale watchdog snapshot cannot claim replacement request");
    block_stats_snapshot(disk,&after,0,&inflight);
    TB_CHECK(inflight==1 && second->state==BLOCK_REQ_DISPATCHED,
             "stale timeout leaves replacement request untouched");
    TB_CHECK(after.timeouts==before.timeouts,
             "stale watchdog snapshot does not increment timeout count");

    block_fault_clear(disk);
    block_complete(second,0);
    TB_CHECK(block_wait(second)==0,"replacement request completes normally");
    block_request_free(second);
    disk->timeout_ticks=saved_timeout;
    klog("ZEROOS: block watchdog stale timeout snapshot ignored after request reuse.");
    return 0;
}

static int tb_cancel(struct block_device *disk, uint8_t *buffer) {
    ramdisk_pause(disk,1);
    struct block_request *a=tb_async(disk,BLOCK_OP_READ,1,buffer,512,BLOCK_PRIO_NORMAL);
    struct block_request *b=tb_async(disk,BLOCK_OP_READ,3,buffer+512,512,BLOCK_PRIO_NORMAL);
    TB_CHECK(a && b,"cancel setup");
    TB_CHECK(block_cancel(a)==-SE_BUSY,"dispatched request not cancellable");
    TB_CHECK(block_cancel(b)==0,"queued request cancelled");
    TB_CHECK(tb_finish(b)==-SE_CANCELED,"cancelled status");
    ramdisk_pause(disk,0);
    TB_CHECK(tb_finish(a)==0,"survivor completes");
    return 0;
}

/* Request buffers are immutable after submit; duplicate submit is ignored. */
static int tb_request_lifecycle(struct block_device *disk, uint8_t *buffer) {
    struct block_request *request=block_request_alloc(disk,BLOCK_PRIO_NORMAL,0);
    TB_CHECK(request!=0,"lifecycle request allocated");
    request->op=BLOCK_OP_READ;
    request->lba=128;
    TB_CHECK(block_request_add_buffer(request,(uint64_t)buffer,512)==0,
             "buffer accepted before submit");
    ramdisk_pause(disk,1);
    block_submit(disk,request);
    uint8_t state_first=request->state;
    uint64_t sequence_first=request->sequence;
    block_request_free(request);
    uint8_t state_after_premature_free=request->state;
    uint16_t segments_first=request->segment_count;
    int late_add=block_request_add_buffer(request,(uint64_t)(buffer+512),512);
    uint16_t segments_after_late=request->segment_count;
    block_submit(disk,request);
    uint8_t state_second=request->state;
    uint64_t sequence_second=request->sequence;
    ramdisk_pause(disk,0);
    int status=block_wait(request);
    int post_complete_add=block_request_add_buffer(request,(uint64_t)(buffer+1024),512);
    TB_CHECK(state_first!=BLOCK_REQ_ALLOCATED,"first submit leaves ALLOCATED");
    TB_CHECK(state_after_premature_free==state_first,
             "queued or in-flight request cannot be returned to pool");
    TB_CHECK(late_add==-SE_INVAL && segments_first==1 &&
             segments_after_late==segments_first,
             "late buffer append rejected without DMA mutation");
    TB_CHECK(state_second==state_first && sequence_second==sequence_first,
             "duplicate submit leaves state and sequence unchanged");
    TB_CHECK(status==0,"original request completes");
    TB_CHECK(post_complete_add==-SE_INVAL,"completed request DMA program immutable");
    block_request_free(request);

    struct block_request *corrupt=block_request_alloc(disk,BLOCK_PRIO_NORMAL,0);
    TB_CHECK(corrupt!=0,"corrupt-count request allocated");
    corrupt->op=BLOCK_OP_READ;
    corrupt->lba=128;
    corrupt->segment_count=(uint16_t)(BLOCK_MAX_SEGMENTS+1U);
    block_submit(disk,corrupt);
    int corrupt_status=block_wait(corrupt);
    block_request_free(corrupt);
    TB_CHECK(corrupt_status==-SE_INVAL,
             "submit rejects segment count beyond fixed array capacity");

    struct block_request *invalid=block_request_alloc(disk,BLOCK_PRIO_NORMAL,0);
    struct block_stats before_invalid,after_invalid;
    TB_CHECK(invalid!=0,"invalid-op request allocated");
    TB_CHECK(block_idle(disk),"invalid-op test starts with drained queue");
    invalid->op=0xffU;
    invalid->lba=128;
    block_stats_snapshot(disk,&before_invalid,0,0);
    block_submit(disk,invalid);
    int invalid_status=block_wait(invalid);
    block_request_free(invalid);
    block_stats_snapshot(disk,&after_invalid,0,0);
    TB_CHECK(invalid_status==-SE_INVAL,"unknown block operation rejected");
    TB_CHECK(after_invalid.invalid_ops==before_invalid.invalid_ops+1ULL,
             "unknown operation counted without indexing per-op arrays");
    TB_CHECK(after_invalid.submitted[BLOCK_OP_READ]==before_invalid.submitted[BLOCK_OP_READ],
             "unknown operation is not misreported as a read submission");
    TB_CHECK(after_invalid.completed[BLOCK_OP_READ]==before_invalid.completed[BLOCK_OP_READ],
             "unknown operation is not misreported as a read completion");
    TB_CHECK(block_idle(disk),"invalid-op request leaves queue drained");
    klog("ZEROOS: invalid block operation rejected without statistics corruption.");
    TB_CHECK(block_request_alloc(disk,0xffU,0)==0,
             "allocator rejects an invalid priority");

    struct block_request *bad_priority=block_request_alloc(disk,BLOCK_PRIO_NORMAL,0);
    struct block_stats before_priority,after_priority;
    TB_CHECK(bad_priority!=0,"invalid-priority request allocated");
    TB_CHECK(block_idle(disk),"invalid-priority test starts with drained queue");
    bad_priority->op=BLOCK_OP_READ;
    bad_priority->lba=128;
    TB_CHECK(block_request_add_buffer(bad_priority,(uint64_t)buffer,512)==0,
             "invalid-priority request has a valid DMA buffer");
    /* Simulate corrupted kernel-visible request metadata after allocation. */
    bad_priority->priority=0xffU;
    block_stats_snapshot(disk,&before_priority,0,0);
    block_submit(disk,bad_priority);
    int bad_priority_status=block_wait(bad_priority);
    block_request_free(bad_priority);
    block_stats_snapshot(disk,&after_priority,0,0);
    TB_CHECK(bad_priority_status==-SE_INVAL,
             "submit rejects a corrupted request priority");
    TB_CHECK(after_priority.invalid_priorities==
             before_priority.invalid_priorities+1ULL,
             "invalid priority is counted without queue indexing");
    TB_CHECK(block_idle(disk),"invalid-priority request leaves queue drained");
    klog("ZEROOS: invalid block priority rejected before queue indexing.");
    klog("ZEROOS: block request mutation and duplicate submit rejected.");
    return 0;
}

/* Physical DMA segment ranges must not wrap the 64-bit address space. */

static int tb_buffer_range(struct block_device *disk) {
    struct block_request *request=block_request_alloc(disk,BLOCK_PRIO_NORMAL,0);
    TB_CHECK(request!=0,"buffer-range request allocated");
    TB_CHECK(block_request_add_buffer(0,0,4)==-SE_INVAL,
             "null request rejected");
    TB_CHECK(block_request_add_buffer(request,0xfffffffffffffffCULL,4)==-SE_INVAL,
             "physical end-exclusive address overflow rejected");
    TB_CHECK(request->segment_count==0,"overflow does not add a segment");

    /* Simulate invalid prior metadata: adjacency must not wrap either. */
    request->segment_count=1;
    request->segments[0].physical=0xfffffffffffffffCULL;
    request->segments[0].length=8;
    TB_CHECK(block_request_add_buffer(request,4,4)==-SE_INVAL,
             "overflowing prior segment rejected before coalescing");
    TB_CHECK(request->segments[0].length==8,
             "rejected coalesce leaves prior segment unchanged");

    request->segment_count=(uint8_t)(BLOCK_MAX_SEGMENTS+1U);
    TB_CHECK(block_request_add_buffer(request,0x2000,4)==-SE_INVAL,
             "segment count beyond capacity rejected before indexing");
    TB_CHECK(request->segment_count==BLOCK_MAX_SEGMENTS+1U,
             "out-of-range segment count left unchanged");
    request->segment_count=0;
    TB_CHECK(block_request_add_buffer(request,0x1000,4096)==0,
             "ordinary aligned buffer accepted");
    block_request_free(request);
    klog("ZEROOS: block DMA buffer range overflow rejected.");
    return 0;
}

/* A double return must not put one request slot on the free list twice.
 * Drain the whole pool afterward and prove every allocation is unique. */
static int tb_double_free(struct block_device *disk) {
    struct block_request *request;
    struct block_request *held[BLOCK_POOL_MAX];
    uint32_t free_before=disk->pool_free_count;
    uint32_t count=0;

    request=block_request_alloc(disk,BLOCK_PRIO_NORMAL,0);
    TB_CHECK(request!=0,"double-free request allocated");
    block_request_free(request);
    TB_CHECK(disk->pool_free_count==free_before,
             "first return restores the pool count");
    block_request_free(request);
    TB_CHECK(disk->pool_free_count==free_before,
             "duplicate return leaves pool count unchanged");

    while (count<free_before) {
        struct block_request *next=block_request_alloc(disk,BLOCK_PRIO_FOREGROUND,0);
        if (!next)
            break;
        for (uint32_t i=0; i<count; ++i)
            TB_CHECK(held[i]!=next,"free list contains no duplicate slot");
        held[count++]=next;
    }
    TB_CHECK(count==free_before,"double-free preserves available pool slots");
    TB_CHECK(!block_request_alloc(disk,BLOCK_PRIO_FOREGROUND,0),
             "pool remains bounded after double-free attempt");
    for (uint32_t i=0; i<count; ++i)
        block_request_free(held[i]);
    TB_CHECK(disk->pool_free_count==free_before,
             "pool count restored to initial available count after unique drain");
    klog("ZEROOS: block request double-free rejected without pool corruption.");
    return 0;
}

static int tb_pool(struct block_device *disk) {
    struct block_request *held[BLOCK_POOL_MAX];
    uint32_t count=0, background=0;
    while (count<BLOCK_POOL_MAX) {
        struct block_request *r=block_request_alloc(disk,BLOCK_PRIO_BACKGROUND,0);
        if (!r)
            break;
        held[count++]=r;
    }
    background=count;
    TB_CHECK(background==disk->pool_size-disk->pool_size/4U,
             "background admission reserve");
    while (count<BLOCK_POOL_MAX) {
        struct block_request *r=block_request_alloc(disk,BLOCK_PRIO_FOREGROUND,0);
        if (!r)
            break;
        held[count++]=r;
    }
    TB_CHECK(count==disk->pool_size,"foreground may use the reserve");
    TB_CHECK(!block_request_alloc(disk,BLOCK_PRIO_FOREGROUND,0),"pool bounded");
    for (uint32_t i=0; i<count; ++i)
        block_request_free(held[i]);
    return 0;
}

static int tb_faults(struct block_device *disk, uint8_t *a, uint8_t *b) {
    struct block_fault fault;
    struct block_stats before, after;

    /* Transient media error: succeeds on retry. */
    memset(&fault,0,sizeof(fault));
    fault.mode=BLOCK_FAULT_EIO;
    fault.op_mask=1U<<BLOCK_OP_READ;
    fault.lba_start=64;
    fault.lba_end=72;
    fault.remaining=1;
    block_stats_snapshot(disk,&before,0,0);
    block_fault_set(disk,&fault);
    TB_CHECK(block_rw(disk,BLOCK_OP_READ,64,b,4096,BLOCK_PRIO_NORMAL)==0,
             "transient EIO retried");
    block_stats_snapshot(disk,&after,0,0);
    TB_CHECK(after.retries==before.retries+1,"one retry");

    /* A clean FLUSH after the transient error restores OK health, so the
     * unmerge test below runs with merging enabled again. */
    TB_CHECK(block_flush(disk,BLOCK_PRIO_NORMAL)==0,"health restored by flush");
    TB_CHECK(block_device_health(disk)==BLOCK_HEALTH_OK,
             "transient error cleared by clean flush");

    /* Persistent error on one sector fails only that range; a neighbouring
     * merged request still succeeds (unmerge on error). */
    fault.remaining=0;
    fault.lba_start=5000;
    fault.lba_end=5001;
    block_fault_set(disk,&fault);
    TB_CHECK(block_rw(disk,BLOCK_OP_READ,5000,b,512,BLOCK_PRIO_NORMAL)==-SE_IO,
             "persistent EIO reported");
    ramdisk_pause(disk,1);
    struct block_request *h=tb_async(disk,BLOCK_OP_READ,0,b,512,BLOCK_PRIO_NORMAL);
    struct block_request *x=tb_async(disk,BLOCK_OP_READ,4992,b+512,4096,BLOCK_PRIO_NORMAL);
    struct block_request *y=tb_async(disk,BLOCK_OP_READ,5000,b+8192,512,BLOCK_PRIO_NORMAL);
    ramdisk_pause(disk,0);
    TB_CHECK(h && x && y,"unmerge setup");
    TB_CHECK(tb_finish(h)==0,"unmerge head");
    TB_CHECK(tb_finish(x)==0,"healthy neighbour survives unmerge");
    TB_CHECK(tb_finish(y)==-SE_IO,"bad sector isolated");
    block_fault_clear(disk);

    /* Write error: data not written, error surfaced. */
    tb_fill(a,4096,3);
    memset(&fault,0,sizeof(fault));
    fault.mode=BLOCK_FAULT_EIO;
    fault.op_mask=1U<<BLOCK_OP_WRITE;
    block_fault_set(disk,&fault);
    TB_CHECK(block_rw(disk,BLOCK_OP_WRITE,7000,a,4096,BLOCK_PRIO_NORMAL)==-SE_IO,
             "write EIO");
    fault.op_mask=1U<<BLOCK_OP_FLUSH;
    block_fault_set(disk,&fault);
    TB_CHECK(block_flush(disk,BLOCK_PRIO_NORMAL)==-SE_IO,"flush EIO not retried away");
    block_fault_clear(disk);

    /* Stalled command: watchdog timeout, retry succeeds. */
    uint32_t saved_timeout=disk->timeout_ticks;
    disk->timeout_ticks=5;
    memset(&fault,0,sizeof(fault));
    fault.mode=BLOCK_FAULT_STALL;
    fault.op_mask=1U<<BLOCK_OP_READ;
    fault.remaining=1;
    block_stats_snapshot(disk,&before,0,0);
    block_fault_set(disk,&fault);
    TB_CHECK(block_rw(disk,BLOCK_OP_READ,64,b,4096,BLOCK_PRIO_NORMAL)==0,
             "stalled read recovered by timeout+retry");
    block_stats_snapshot(disk,&after,0,0);
    TB_CHECK(after.timeouts>before.timeouts,"timeout accounted");
    /* Persistent stall: bounded retries then -ETIMEDOUT. */
    fault.remaining=0;
    block_fault_set(disk,&fault);
    TB_CHECK(block_rw(disk,BLOCK_OP_READ,64,b,512,BLOCK_PRIO_NORMAL)==-SE_TIMEDOUT,
             "persistent stall times out");
    block_fault_clear(disk);
    disk->timeout_ticks=saved_timeout;
    return 0;
}

static int tb_power(struct block_device *disk, uint8_t *a, uint8_t *b) {
    struct block_fault fault;
    tb_fill(a,4096,11);
    tb_fill(b,4096,12);
    ramdisk_set_cache_tracking(disk,1);
    TB_CHECK(block_rw(disk,BLOCK_OP_WRITE,9000,a,4096,BLOCK_PRIO_NORMAL)==0,"A");
    TB_CHECK(block_flush(disk,BLOCK_PRIO_NORMAL)==0,"flush A");
    TB_CHECK(block_rw(disk,BLOCK_OP_WRITE,9000,b,4096,BLOCK_PRIO_NORMAL)==0,"B");
    memset(&fault,0,sizeof(fault));
    fault.mode=BLOCK_FAULT_POWER_CUT;
    fault.op_mask=1U<<BLOCK_OP_READ;
    fault.power_policy=BLOCK_POWER_DROP_ALL;
    block_fault_set(disk,&fault);
    TB_CHECK(block_rw(disk,BLOCK_OP_READ,0,b,512,BLOCK_PRIO_NORMAL)==-SE_NODEV,
             "power cut fails I/O");
    TB_CHECK(block_rw(disk,BLOCK_OP_READ,0,b,512,BLOCK_PRIO_NORMAL)==-SE_NODEV,
             "powered-off device rejects I/O");
    ramdisk_power_on(disk);
    TB_CHECK(block_rw(disk,BLOCK_OP_READ,9000,b,4096,BLOCK_PRIO_NORMAL)==0,"reread");
    TB_CHECK(memcmp(a,b,4096)==0,"unflushed write dropped, flushed data kept");

    tb_fill(b,4096,13);
    TB_CHECK(block_rw(disk,BLOCK_OP_WRITE,9000,b,4096,BLOCK_PRIO_NORMAL)==0,"C");
    fault.power_policy=BLOCK_POWER_KEEP_ALL;
    block_fault_set(disk,&fault);
    (void)block_rw(disk,BLOCK_OP_READ,0,a,512,BLOCK_PRIO_NORMAL);
    ramdisk_power_on(disk);
    TB_CHECK(block_rw(disk,BLOCK_OP_READ,9000,a,4096,BLOCK_PRIO_NORMAL)==0,"reread 2");
    TB_CHECK(memcmp(a,b,4096)==0,"keep-all policy persists cached write");
    ramdisk_set_cache_tracking(disk,0);

    /* Surprise removal. */
    memset(&fault,0,sizeof(fault));
    fault.mode=BLOCK_FAULT_DISAPPEAR;
    fault.op_mask=1U<<BLOCK_OP_WRITE;
    block_fault_set(disk,&fault);
    TB_CHECK(block_rw(disk,BLOCK_OP_WRITE,0,a,512,BLOCK_PRIO_NORMAL)==-SE_NODEV,
             "device disappearance -> ENODEV");
    TB_CHECK(block_rw(disk,BLOCK_OP_READ,0,a,512,BLOCK_PRIO_NORMAL)==-SE_NODEV,
             "gone device rejects I/O");
    ramdisk_power_on(disk);
    return 0;
}

struct tb_worker {
    struct block_device *disk;
    uint32_t index;
    int result;
    struct kcompletion done;
};

static void tb_worker_main(void *argument) {
    struct tb_worker *w=(struct tb_worker *)argument;
    uint8_t *a=(uint8_t *)page_alloc_contiguous(2);
    uint8_t *b=(uint8_t *)page_alloc_contiguous(2);
    w->result=(a && b) ? 0 : -1;
    for (uint32_t round=0; round<16 && w->result==0; ++round) {
        uint64_t lba=12000+w->index*256+(round%4)*16;
        tb_fill(a,8192,w->index*100+round);
        uint8_t prio=(uint8_t)(w->index%BLOCK_PRIO_COUNT);
        if (block_rw(w->disk,BLOCK_OP_WRITE,lba,a,8192,prio)!=0 ||
            block_rw(w->disk,BLOCK_OP_READ,lba,b,8192,prio)!=0 ||
            memcmp(a,b,8192)!=0)
            w->result=-1;
    }
    if (a) page_free_contiguous(a,2);
    if (b) page_free_contiguous(b,2);
    kcompletion_signal(&w->done);
    task_exit();
}

static int tb_concurrency(struct block_device *disk) {
    static struct tb_worker workers[4];
    uint32_t saved=disk->queue_depth;
    disk->queue_depth=8;
    for (uint32_t i=0; i<4; ++i) {
        uint64_t id;
        workers[i].disk=disk;
        workers[i].index=i;
        workers[i].result=-1;
        kcompletion_init(&workers[i].done);
        TB_CHECK(task_create(tb_worker_main,&workers[i],&id)==0,"worker create");
    }
    int ok=1;
    for (uint32_t i=0; i<4; ++i) {
        kcompletion_wait(&workers[i].done);
        if (workers[i].result!=0)
            ok=0;
    }
    disk->queue_depth=saved;
    TB_CHECK(ok,"4 concurrent writers/readers verified");
    TB_CHECK(block_idle(disk),"queue drained");
    return 0;
}

/* Reliability policy exercised against the live block layer (gap closure
 * section M): media error -> DEGRADED, a clean FLUSH clears it, merging is
 * disabled while degraded, a failed FLUSH fails the writes queued behind it
 * instead of issuing them unbarriered, a FLUSH gets its own (longer)
 * timeout, and device disappearance is reported as -ENODEV with GONE health. */
static int tb_health(struct block_device *disk, uint8_t *buffer) {
    struct block_fault fault;
    struct block_stats before, after;
    struct ramdisk_info info;

    /* Clean device starts healthy. */
    block_fault_clear(disk);
    TB_CHECK(block_flush(disk,BLOCK_PRIO_NORMAL)==0,"health: initial flush");
    TB_CHECK(block_device_health(disk)==BLOCK_HEALTH_OK,"health: starts OK");

    /* One transient media error marks DEGRADED even though the retry
     * succeeds; an unrelated clean FLUSH proves the cache and clears it. */
    memset(&fault,0,sizeof(fault));
    fault.mode=BLOCK_FAULT_EIO;
    fault.op_mask=1U<<BLOCK_OP_READ;
    fault.remaining=1;
    block_fault_set(disk,&fault);
    block_stats_snapshot(disk,&before,0,0);
    TB_CHECK(block_rw(disk,BLOCK_OP_READ,64,buffer,4096,BLOCK_PRIO_NORMAL)==0,
             "health: transient error retried");
    block_stats_snapshot(disk,&after,0,0);
    TB_CHECK(after.media_errors==before.media_errors+1U,"health: media error counted");
    TB_CHECK(after.degraded_events==before.degraded_events+1U,"health: degraded counted");
    TB_CHECK(block_device_health(disk)==BLOCK_HEALTH_DEGRADED,"health: DEGRADED");
    /* Degraded: I/O still succeeds at every priority (availability is kept;
     * the failure is reported through health and stats, not by stopping). */
    ramdisk_pause(disk,1);
    ramdisk_trace_reset(disk);
    struct block_request *w0=tb_async(disk,BLOCK_OP_WRITE,600,buffer,4096,
                                      BLOCK_PRIO_BACKGROUND);
    struct block_request *w1=tb_async(disk,BLOCK_OP_WRITE,640,buffer,4096,
                                      BLOCK_PRIO_NORMAL);
    ramdisk_pause(disk,0);
    TB_CHECK(w0 && w1 && tb_finish(w0)==0 && tb_finish(w1)==0,
             "health: degraded writes complete");
    ramdisk_info(disk,&info);
    TB_CHECK(info.trace_count==2,"health: degraded device dispatches both writes");
    TB_CHECK(block_flush(disk,BLOCK_PRIO_NORMAL)==0,"health: flush ok");
    TB_CHECK(block_device_health(disk)==BLOCK_HEALTH_OK,
             "health: clean flush clears DEGRADED");

    /* Failed FLUSH barrier: writes queued behind it fail with the barrier's
     * error and are never dispatched. */
    memset(&fault,0,sizeof(fault));
    fault.mode=BLOCK_FAULT_EIO;
    fault.op_mask=1U<<BLOCK_OP_FLUSH;
    fault.remaining=1;
    block_stats_snapshot(disk,&before,0,0);
    block_fault_set(disk,&fault);
    ramdisk_pause(disk,1);
    ramdisk_trace_reset(disk);
    w0=tb_async(disk,BLOCK_OP_WRITE,700,buffer,4096,BLOCK_PRIO_FOREGROUND);
    struct block_request *f=tb_async(disk,BLOCK_OP_FLUSH,0,0,0,BLOCK_PRIO_FOREGROUND);
    w1=tb_async(disk,BLOCK_OP_WRITE,708,buffer,4096,BLOCK_PRIO_FOREGROUND);
    ramdisk_pause(disk,0);
    TB_CHECK(w0 && f && w1,"health: flush failure setup");
    TB_CHECK(tb_finish(w0)==0,"health: write before barrier completes");
    TB_CHECK(tb_finish(f)==-SE_IO,"health: flush failure reported");
    /* w1 was submitted after the barrier and must fail rather than run
     * unbarriered. */
    TB_CHECK(tb_finish(w1)==-SE_IO,"health: follower fails with barrier error");
    block_fault_clear(disk);
    block_stats_snapshot(disk,&after,0,0);
    TB_CHECK(after.flush_errors==before.flush_errors+1U,"health: flush error counted");
    TB_CHECK(after.followers_failed==before.followers_failed+1U,
             "health: follower failure counted");
    TB_CHECK(block_device_health(disk)==BLOCK_HEALTH_DEGRADED,
             "health: flush error leaves DEGRADED");
    TB_CHECK(block_flush(disk,BLOCK_PRIO_NORMAL)==0 &&
             block_device_health(disk)==BLOCK_HEALTH_OK,
             "health: recovery flush clears DEGRADED");

    /* FLUSH has its own timeout: a stalled flush times out on the flush
     * budget (2*timeout+1) and is not retried. A stalled read times out on
     * the plain device timeout. */
    uint32_t saved_timeout=disk->timeout_ticks;
    disk->timeout_ticks=4;
    block_stats_snapshot(disk,&before,0,0);
    memset(&fault,0,sizeof(fault));
    fault.mode=BLOCK_FAULT_STALL;
    fault.op_mask=1U<<BLOCK_OP_FLUSH;
    fault.remaining=1;
    block_fault_set(disk,&fault);
    TB_CHECK(block_flush(disk,BLOCK_PRIO_NORMAL)==-SE_TIMEDOUT,
             "health: stalled flush times out");
    block_stats_snapshot(disk,&after,0,0);
    TB_CHECK(after.flush_timeouts==before.flush_timeouts+1U,
             "health: flush timeout counted");
    TB_CHECK(after.retries==before.retries,"health: flush never retried");
    block_fault_clear(disk);
    disk->timeout_ticks=saved_timeout;
    TB_CHECK(block_flush(disk,BLOCK_PRIO_NORMAL)==0 &&
             block_device_health(disk)==BLOCK_HEALTH_OK,
             "health: flush after timeout");

    /* Device disappearance: -ENODEV and GONE health; an explicit return to
     * ONLINE restores OK. */
    memset(&fault,0,sizeof(fault));
    fault.mode=BLOCK_FAULT_DISAPPEAR;
    fault.op_mask=1U<<BLOCK_OP_READ;
    block_fault_set(disk,&fault);
    TB_CHECK(block_rw(disk,BLOCK_OP_READ,0,buffer,512,BLOCK_PRIO_NORMAL)==-SE_NODEV,
             "health: disappearance -> ENODEV");
    TB_CHECK(block_device_health(disk)==BLOCK_HEALTH_GONE,
             "health: disappearance -> GONE");
    block_fault_clear(disk);
    ramdisk_power_on(disk);
    TB_CHECK(block_device_health(disk)==BLOCK_HEALTH_OK,
             "health: online state change clears GONE");
    /* FAILED is a distinct state: all further I/O fails EIO. */
    block_device_set_state(disk,BLOCK_STATE_FAILED);
    TB_CHECK(block_device_health(disk)==BLOCK_HEALTH_FAILED,"health: FAILED");
    TB_CHECK(block_rw(disk,BLOCK_OP_READ,0,buffer,512,BLOCK_PRIO_NORMAL)==-SE_IO,
             "health: FAILED device -> EIO");
    block_device_set_state(disk,BLOCK_STATE_ONLINE);
    TB_CHECK(block_device_health(disk)==BLOCK_HEALTH_OK &&
             block_rw(disk,BLOCK_OP_READ,0,buffer,512,BLOCK_PRIO_NORMAL)==0,
             "health: explicit online restores service");
    klog("ZEROOS: storage block reliability health/degraded/flush-ordering passed.");
    return 0;
}

int storage_selftest_block(void) {
    struct block_device *disk=ramdisk_create("ramtest0",8U*1024U*1024U,
                                             BLOCK_MEDIA_SSD,1);
    struct block_device *hdd=ramdisk_create("ramhdd0",1024U*1024U,
                                            BLOCK_MEDIA_HDD,1);
    uint8_t *a=(uint8_t *)page_alloc_contiguous(16);
    uint8_t *b=(uint8_t *)page_alloc_contiguous(16);
    TB_CHECK(disk && hdd && a && b,"ramdisk setup");
    int rc=0;
#define TB_RUN(call, label) do { if (!rc) { rc=(call); \
        if (!rc) klog("ZEROOS: storage block test %s passed.", label); } } while (0)
    TB_RUN(tb_basic(disk,a,b),"basic-rw");
    TB_RUN(tb_merge(disk,a,b),"merge");
    TB_RUN(tb_cscan(hdd,b),"hdd-cscan");
    TB_RUN(tb_priority(disk,b),"priority-aging");
    TB_RUN(tb_barrier(disk,b),"flush-barrier");
    TB_RUN(tb_duplicate_completion(disk,b),"duplicate-completion");
    TB_RUN(tb_watchdog_reuse_aba(disk,b),"watchdog-reuse-aba");
    TB_RUN(tb_cancel(disk,b),"cancel");
    TB_RUN(tb_buffer_range(disk),"buffer-range-overflow");
    TB_RUN(tb_request_lifecycle(disk,b),"request-lifecycle");
    TB_RUN(tb_double_free(disk),"double-free-guard");
    TB_RUN(tb_pool(disk),"pool-backpressure");
    TB_RUN(tb_faults(disk,a,b),"eio-timeout-retry");
    TB_RUN(tb_power(disk,a,b),"power-cut-removal");
    TB_RUN(tb_concurrency(disk),"concurrency");
    TB_RUN(tb_health(disk,b),"reliability-health");
#undef TB_RUN
    if (!rc) {
        block_report(disk);
        block_report(hdd);
    }
    page_free_contiguous(a,16);
    page_free_contiguous(b,16);
    return rc;
}
