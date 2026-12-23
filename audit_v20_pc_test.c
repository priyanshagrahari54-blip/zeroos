/* V20: kernel/storage/pagecache.c deep drive on host.
 * Working block backend (with synchronous done-callback = async semantics),
 * full stub surface, then: refcount/dirty/writeback/invalidate/eviction
 * invariants + a fork-based probe for the failed-fill livelock (D-63). */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdarg.h>
#include <unistd.h>
#include <sys/wait.h>
#include <signal.h>
#include <time.h>
#include "pagecache.h"
#include "block.h"
#include "errno.h"

static long fails=0, checks=0;
static const char *fm[64]; static long fv[64]; static int fn=0;
static void bfail(const char *m){ fails++; for(int i=0;i<fn;i++) if(fm[i]==m){fv[i]++;return;} if(fn<64){fm[fn]=m;fv[fn]=1;fn++;} }
#define CHECK(c,msg) do{ checks++; if(!(c)) bfail(msg); }while(0)

/* ---- image + block backend (done-callback aware, fail injection) ---- */
#define IMG_BYTES (32U*1024U*1024U)
static uint8_t image[IMG_BYTES];
static struct block_device dev;
static int g_fail_write_blocks[16]; static int g_nfailw=0;
static int g_fail_reads=0;
int g_reenter=0; static struct pc_mapping *g_reent_m; static uint64_t g_reent_i;
struct pc_page *g_waiter_ref=0;

struct block_device *block_root(struct block_device *d){ return d; }
int block_rw(struct block_device *d, uint32_t op, uint64_t lba, void *buf, uint64_t bytes, uint8_t prio){
    (void)prio;
    uint64_t off=lba*d->sector_size;
    if(!d||!buf||off+bytes>IMG_BYTES) return -1;
    if(op==BLOCK_OP_READ){
        if(g_reenter){ g_reenter=0; g_waiter_ref=pc_find(g_reent_m,g_reent_i); }
        if(g_fail_reads>0){ --g_fail_reads; return -1; }
        memcpy(buf,image+off,bytes);
    } else if(op==BLOCK_OP_WRITE){
        for(int i=0;i<g_nfailw;i++) if(g_fail_write_blocks[i]==(int)(lba/8)) return -1;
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
    if(r->done) r->done(r);          /* synchronous completion == async contract */
}
int block_wait(struct block_request *r){ return r?r->status:-1; }

/* ---- kernel stubs ---- */
void spinlock_init(struct spinlock *l){ (void)l; }
void spin_unlock(struct spinlock *l){ (void)l; }
uint64_t spin_lock_irqsave(struct spinlock *l){ (void)l; return 0; }
void spin_unlock_irqrestore(struct spinlock *l, uint64_t f){ (void)l;(void)f; }
void wait_queue_init(struct wait_queue *q){ (void)q; }
int wait_queue_prepare(struct wait_queue *q, uint64_t *f){ (void)q; if(f)*f=0; return 0; }
int wait_queue_commit(uint64_t f){ (void)f; return 0; }
uint64_t wait_queue_wake_all(struct wait_queue *q){ (void)q; return 0; }
struct kcompletion;
void kcompletion_init(struct kcompletion *c){ (void)c; }
void kcompletion_reset(struct kcompletion *c){ (void)c; }
void kcompletion_signal(struct kcompletion *c){ (void)c; }
void kcompletion_wait(struct kcompletion *c){ (void)c; }
typedef void (*task_entry_t)(void *);
int task_create(task_entry_t e, void *a, uint64_t *id){ (void)e;(void)a; if(id)*id=1; return -1; } /* flusher off */
int task_sleep_ticks(uint64_t t){ (void)t; return 0; }
void task_yield(void){ }
static uint64_t ticks=0;
uint64_t timer_ticks(void){ return ++ticks; }
uint64_t memory_free_pages(void){ return 65536; }
void *page_alloc(void){ void *p=aligned_alloc(4096,4096); if(p) memset(p,0,4096); return p; }
void page_free(void *p){ free(p); }
void serial_write_public(const char *t){ fputs(t,stdout); }

int main(void){
    memset(&dev,0,sizeof dev);
    strcpy(dev.name,"pc0");
    dev.sector_size=512;
    dev.sectors=IMG_BYTES/512;

    CHECK(pc_init()==0,"pc_init");
    CHECK(pc_init()==0,"pc_init idempotent");

    static struct pc_mapping m1,m2;
    pc_mapping_init(&m1,&dev,(void*)0x1);
    pc_mapping_init(&m2,&dev,(void*)0x2);
    CHECK(m1.in_use && m1.sectors_per_block==8,"mapping init (spb=8)");

    struct pc_stats st;
    /* T1: fill0 new page is zeroed + valid */
    struct pc_page *p=0;
    CHECK(pc_get(&m1,0,10,0,BLOCK_PRIO_NORMAL,&p)==0 && p,"get new fill0");
    CHECK(((uint8_t *)(uintptr_t)p->physical)[0]==0 &&
          ((uint8_t *)(uintptr_t)p->physical)[4095]==0,"zero-filled");
    CHECK(p->flags&PC_VALID,"VALID set");
    pc_put(p);
    pc_stats_snapshot(&st);
    CHECK(st.pages==1 && st.dirty==0,"stats:1 clean page");

    /* T2: disk roundtrip via fill1 */
    memset(image+11*4096,0x5A,4096);
    CHECK(pc_get(&m1,1,11,1,BLOCK_PRIO_NORMAL,&p)==0,"get fill1");
    CHECK(((uint8_t *)(uintptr_t)p->physical)[0]==0x5A,"disk content read");
    pc_put(p);

    /* T3: find + put balance, hit path */
    struct pc_page *q=pc_find(&m1,0);
    CHECK(q!=0,"pc_find returns page");
    if(q) pc_put(q);
    CHECK(pc_get(&m1,1,11,1,BLOCK_PRIO_NORMAL,&p)==0 && p,"hit path via pc_get");
    pc_put(p);
    pc_stats_snapshot(&st);
    CHECK(st.hits>=1,"hit counter (pc_get hit path)");

    /* T4: dirty -> writeback -> image updated, counters drain */
    CHECK(pc_get(&m1,0,10,0,BLOCK_PRIO_NORMAL,&p)==0,"get for dirty");
    memset((void *)(uintptr_t)p->physical,0xAB,4096);
    pc_mark_dirty(p,10);
    pc_put(p);
    pc_stats_snapshot(&st);
    CHECK(st.dirty==1,"dirty counted");
    CHECK(pc_writeback_mapping(&m1,1,BLOCK_PRIO_NORMAL)==0,"writeback ok");
    CHECK(image[10*4096]==0xAB && image[10*4096+4095]==0xAB,"writeback hit disk");
    pc_stats_snapshot(&st);
    CHECK(st.dirty==0 && st.writeback==0 && st.writebacks>=1,"counters drained");

    /* T5: two mappings independent */
    CHECK(pc_get(&m2,0,20,0,BLOCK_PRIO_NORMAL,&p)==0,"m2 page");
    pc_put(p);
    CHECK(pc_invalidate(&m1,0)==0,"m1 invalidate all");
    pc_stats_snapshot(&st);
    CHECK(m1.nrpages==0 && m2.nrpages==1,"per-mapping independence");

    /* T6: pin -> invalidate refuses -SE_BUSY */
    CHECK(pc_get(&m2,1,21,0,BLOCK_PRIO_NORMAL,&p)==0,"m2 p1");
    pc_pin(p); pc_put(p);
    CHECK(pc_invalidate(&m2,1)==-SE_BUSY,"pinned -> BUSY");
    pc_unpin(p);
    CHECK(pc_invalidate(&m2,1)==0,"unpinned -> invalidated");

    /* T7: writeback failure -> error surfaced, page re-dirtied (retry) */
    CHECK(pc_get(&m2,2,22,0,BLOCK_PRIO_NORMAL,&p)==0,"m2 p2");
    memset((void *)(uintptr_t)p->physical,0xCD,4096);
    pc_mark_dirty(p,22); pc_put(p);
    g_fail_write_blocks[g_nfailw++]=22;
    int rc=pc_writeback_mapping(&m2,1,BLOCK_PRIO_NORMAL);
    CHECK(rc==-SE_IO,"writeback error surfaced");
    pc_stats_snapshot(&st);
    CHECK(st.dirty==1 && st.writeback_errors>=1,"failed page re-dirtied");
    CHECK(m2.error_seq>=1,"error_seq bumped");
    /* retry succeeds after clearing injection */
    g_nfailw=0;
    CHECK(pc_writeback_mapping(&m2,1,BLOCK_PRIO_NORMAL)==0,"retry writeback ok");
    pc_stats_snapshot(&st);
    CHECK(st.dirty==0,"clean after retry");

    /* T8: drop-after-errors: 3 failures -> page no longer dirty (dropped) */
    CHECK(pc_get(&m2,3,23,0,BLOCK_PRIO_NORMAL,&p)==0,"m2 p3");
    pc_mark_dirty(p,23); pc_put(p);
    g_fail_write_blocks[g_nfailw++]=23;
    (void)pc_writeback_mapping(&m2,1,BLOCK_PRIO_NORMAL); /* retries1 */
    (void)pc_writeback_mapping(&m2,1,BLOCK_PRIO_NORMAL); /* retries2 */
    (void)pc_writeback_mapping(&m2,1,BLOCK_PRIO_NORMAL); /* retries3 -> drop */
    pc_stats_snapshot(&st);
    CHECK(st.dirty==0,"dropped after PC_WB_RETRIES failures");
    CHECK(st.dropped_after_errors>=1,"dropped_after_errors counted");
    g_nfailw=0;

    /* T9: dirty page with block==0 never submitted (bug guard) */
    CHECK(pc_get(&m2,4,0,0,BLOCK_PRIO_NORMAL,&p)==0,"m2 p4 hole");
    pc_mark_dirty(p,0); pc_put(p);
    CHECK(pc_writeback_mapping(&m2,1,BLOCK_PRIO_NORMAL)==0,"hole writeback no-op");
    pc_stats_snapshot(&st);
    CHECK(st.dirty==1,"block0 stays dirty (guard)");
    CHECK(pc_invalidate(&m2,4)==0,"drop hole page");

    /* T10: shrink evicts clean, keeps dirty */
    CHECK(pc_get(&m2,5,25,0,BLOCK_PRIO_NORMAL,&p)==0,"clean page A");
    pc_put(p);
    CHECK(pc_get(&m2,6,26,0,BLOCK_PRIO_NORMAL,&p)==0,"clean page B");
    memset((void *)(uintptr_t)p->physical,0x11,4096);
    pc_mark_dirty(p,26); pc_put(p);           /* B dirty */
    uint64_t rel=pc_shrink(1);
    pc_stats_snapshot(&st);
    CHECK(rel>=1,"shrink released clean pages");
    CHECK(pc_find(&m2,5)==0,"clean A evicted");
    struct pc_page *db=pc_find(&m2,6);
    CHECK(db!=0,"dirty B survived shrink");
    if(db) pc_put(db);
    CHECK(pc_writeback_mapping(&m2,1,BLOCK_PRIO_NORMAL)==0,"flush B");
    CHECK(pc_invalidate(&m2,0)==0,"final m2 clean");

    /* T11: sync_all error propagation */
    CHECK(pc_get(&m1,7,27,0,BLOCK_PRIO_NORMAL,&p)==0,"m1 p7");
    pc_mark_dirty(p,27); pc_put(p);
    g_fail_write_blocks[g_nfailw++]=27;
    CHECK(pc_sync_all(BLOCK_PRIO_NORMAL)==-SE_IO,"sync_all surfaces error");
    g_nfailw=0;
    (void)pc_writeback_mapping(&m1,1,BLOCK_PRIO_NORMAL);
    CHECK(pc_sync_all(BLOCK_PRIO_NORMAL)==0,"sync_all clean");
    CHECK(pc_invalidate(&m1,0)==0,"m1 drained");

    /* ---- D-63 probe: failed-fill livelock (lock-held spin, no yield) ----
     * Setup: page in LOCKED fill; a second reference exists (stands in for a
     * concurrent waiter that incremented refcount); the fill then FAILS.
     * Creator path: clears LOCKED, puts (refcount 2->1), returns error.
     * Next pc_get on the same key hits the invalid branch:
     *   --refcount(1->0? no: ++ then -- net0, never reaches0 from ONE holder
     *   because its own ++ keeps it >=1) -> `continue` under the SAME lock,
     *   with no unlock/yield point -> livelock (UP: also blocks creator's put).
     * Parent forks a child to run the probe so the suite can report it. */
    printf("PROBE: setting up failed-fill page...\n");
    memset(image+30*4096,0x77,4096);
    g_fail_reads=1;                       /* next READ fails */
    /* reentrant find during fill = concurrent waiter's reference */
    /* drive the fill; block_rw hook captures the reference via g_fail path:
     * pc_get releases the lock during I/O, so we grab pc_find here by doing
     * the get in a wrapper: simpler = get with injection, then add ref via
     * reentrant call inside block_rw. Implement hook: */
    /* (hook wired below through g_reenter flag) */
    g_reent_m=&m1; g_reent_i=8;
    g_reenter=1;
    rc=pc_get(&m1,8,30,1,BLOCK_PRIO_NORMAL,&p);
    g_reenter=0;
    CHECK(rc==-1,"failed fill propagates block_rw rc verbatim (stub -1; real backend returns SE_*)");
    printf("PROBE: failed-fill page created, waiter-ref held=%d\n", g_waiter_ref?1:0);
    CHECK(g_waiter_ref!=0,"waiter reference captured during fill");

    pid_t child=fork();
    if(child==0){
        /* child: hit the invalid branch -> must NOT return */
        struct pc_page *p2=0;
        (void)pc_get(&m1,8,30,1,BLOCK_PRIO_NORMAL,&p2);
        _exit(42);                        /* reached only if bug fixed */
    }
    int status=0; int timed_out=0;
    for(int i=0;i<30;i++){
        struct timespec ts={0,100000000L};
        nanosleep(&ts,0);
        pid_t w=waitpid(child,&status,WNOHANG);
        if(w==child) break;
        if(i==29){ timed_out=1; kill(child,SIGKILL); waitpid(child,&status,0); }
    }
    if(!timed_out && WIFEXITED(status) && WEXITSTATUS(status)==42){
        printf("INFO D-63: child returned -> livelock FIXED (not present)\n");
        CHECK(0,"D-63: probe expected hang (bug present) — if this fires the bug was fixed; update harness");
    } else {
        printf("INFO D-63: child hung in pc_get invalid-fill loop (killed) -> livelock CONFIRMED\n");
        CHECK(timed_out==1,"D-63: failed-fill livelock reproduced (lock-held spin)");
    }

    pc_put(g_waiter_ref);   /* ERROR page + refcount0 -> auto-dropped by pc_put */
    CHECK(pc_invalidate(&m1,0)==0,"m1 drained after probe");
    pc_stats_snapshot(&st);
    printf("final stats: pages=%llu dirty=%llu writeback=%llu hits=%llu misses=%llu evictions=%llu\n",
        (unsigned long long)st.pages,(unsigned long long)st.dirty,(unsigned long long)st.writeback,
        (unsigned long long)st.hits,(unsigned long long)st.misses,(unsigned long long)st.evictions);

    for(int i=0;i<fn;i++) printf("  FAIL-TYPE %s : %ld\n", fm[i], fv[i]);
    printf("audit_v20_pc_test: checks=%ld fails=%ld -> %s\n", checks, fails, fails?"FAIL":"ALL PASSED");
    return fails?1:0;
}
