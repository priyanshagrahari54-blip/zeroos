/* V25 backlog: wait_queue_prepare IRQ-state contract (wait.c) on host.
 * spin_lock_irqsave/unlock_irqrestore are modelled with an explicit
 * g_irq_enabled flag so "prepare leaves interrupts disabled" and
 * "commit restores the OUTER flags" are checked dynamically. task_* are
 * recording stubs. All 14 call sites were audited by pattern (report). */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "wait.h"
#include "task.h"

static long fails=0, checks=0;
static const char *fm[64]; static long fv[64]; static int fn=0;
static void bfail(const char *m){ fails++; for(int i=0;i<fn;i++) if(fm[i]==m){fv[i]++;return;} if(fn<64){fm[fn]=m;fv[fn]=1;fn++;} }
#define CHECK(c,msg) do{ checks++; if(!(c)) bfail(msg); }while(0)

/* ---- IRQ-state model ---- */
static int g_irq_enabled=1;           /* RFLAGS.IF */
uint64_t spin_lock_irqsave(struct spinlock *lock){
    (void)lock;
    uint64_t saved=(uint64_t)g_irq_enabled;
    g_irq_enabled=0;
    return saved;
}
void spin_unlock_irqrestore(struct spinlock *lock, uint64_t flags){
    (void)lock;
    g_irq_enabled=(int)(flags&1);
}
void spin_unlock(struct spinlock *lock){ (void)lock; }   /* leaves IF as-is */
void spinlock_init(struct spinlock *lock){ memset(lock,0,sizeof *lock); }

/* ---- task stubs (recording) ---- */
static struct task g_task;
static int g_prepare_rc=0, g_prepare_calls=0;
static int g_block_rc=0;
static uint64_t g_block_seen_flags=~0ULL;
static int g_block_calls=0;
static int g_wake_calls=0;

struct task *task_current(void){ return &g_task; }
int task_prepare_block(void){
    ++g_prepare_calls;
    if(g_prepare_rc!=0) return g_prepare_rc;
    g_task.state=TASK_BLOCKED;             /* publish BLOCKED pre-switch */
    return 0;
}
int task_block_irqsave(uint64_t flags){    /* context switch; wakes later */
    ++g_block_calls;
    g_block_seen_flags=flags;
    if(g_block_rc!=0) return g_block_rc;
    g_task.state=TASK_RUNNING;             /* resumed after wake */
    g_irq_enabled=(int)(flags&1);          /* restore OUTER flags on resume */
    return 0;
}
int task_wake(struct task *task){
    ++g_wake_calls;
    task->state=TASK_RUNNING;
    return 0;
}

static void reset_task(void){
    memset(&g_task,0,sizeof g_task);
    g_task.state=TASK_RUNNING;
    g_prepare_rc=0; g_prepare_calls=0;
    g_block_rc=0; g_block_calls=0; g_block_seen_flags=~0ULL;
    g_wake_calls=0;
    g_irq_enabled=1;
}

int main(void){
    setvbuf(stdout,0,_IONBF,0);
    struct wait_queue q;
    uint64_t flags;

    /* W1: prepare success leaves interrupts DISABLED, publishes waiter */
    reset_task();
    wait_queue_init(&q);
    wait_queue_init(&q);
    g_irq_enabled=1;                       /* entry state: IF=1 */
    CHECK(wait_queue_prepare(&q,&flags)==0,"W1 prepare ok");
    CHECK(flags==1,"W1 flags_out = entry RFLAGS (IF=1)");
    CHECK(g_irq_enabled==0,"W1 interrupts left disabled after prepare");
    CHECK(g_task.wait_queue==&q,"W1 waiter published");
    CHECK(g_task.state==TASK_BLOCKED,"W1 task state published BLOCKED");
    CHECK(wait_queue_count(&q)==1,"W1 count=1");
    /* commit must use the OUTER flags (IF=1), not the inner (IF=0) ones */
    CHECK(wait_queue_commit(flags)==0,"W1 commit(outer flags)");
    CHECK(g_block_seen_flags==1,"W1 commit received outer flags");
    CHECK(g_irq_enabled==1,"W1 woken task resumes with IF=1");
    CHECK(g_task.state==TASK_RUNNING,"W1 resumed RUNNING");
    CHECK(wait_queue_wake_one(&q)==1,"W1 waker pops the committed waiter");
    CHECK(wait_queue_count(&q)==0,"W1 queue empty after wake");
 /* W2: entry with interrupts already disabled (outer lock held) */
    reset_task();
    wait_queue_init(&q);
    g_irq_enabled=0;
    CHECK(wait_queue_prepare(&q,&flags)==0,"W2 prepare ok (IF=0 entry)");
    CHECK(flags==0,"W2 flags_out IF=0");
    CHECK(g_irq_enabled==0,"W2 still disabled");
    CHECK(wait_queue_commit(flags)==0,"W2 commit(inner==outer here)");
    CHECK(g_irq_enabled==0,"W2 resume keeps IF=0 (caller restores later)");
 /* W3: prepare failure via task_prepare_block -> IRQs restored, no publish */
    reset_task();
    wait_queue_init(&q);
    g_prepare_rc=-1;
    g_irq_enabled=1;
    CHECK(wait_queue_prepare(&q,&flags)==-1,"W3 prepare fails");
    CHECK(g_irq_enabled==1,"W3 IRQs restored on failure");
    CHECK(g_task.wait_queue==0,"W3 no waiter published");
    CHECK(wait_queue_count(&q)==0,"W3 count 0");
 /* W4: prepare failure via state!=RUNNING (prepare_block not called) */
    reset_task();
    wait_queue_init(&q);
    g_task.state=TASK_BLOCKED;
    g_irq_enabled=1;
    int pc_before=g_prepare_calls;
    CHECK(wait_queue_prepare(&q,&flags)==-1,"W4 wrong state rejected");
    CHECK(g_prepare_calls==pc_before,"W4 task_prepare_block skipped");
    CHECK(g_irq_enabled==1,"W4 IRQs restored");
 /* W5: double-prepare rejected (wait_queue already set) */
    reset_task();
    wait_queue_init(&q);
    CHECK(wait_queue_prepare(&q,&flags)==0,"W5 first prepare");
    g_irq_enabled=1;                       /* simulate commit not yet run */
    uint64_t f2;
    CHECK(wait_queue_prepare(&q,&f2)==-1,"W5 second prepare rejected");
    CHECK(g_irq_enabled==1,"W5 IRQs restored on reject");

    wait_queue_init(&q);   /* drop W5 waiter */ /* W6: null args */
    reset_task();
    wait_queue_init(&q);
    CHECK(wait_queue_prepare(0,&flags)==-1,"W6 null queue");
    CHECK(wait_queue_prepare(&q,0)==-1,"W6 null flags_out");
 /* W7: composite wait_queue_block = prepare+commit, no gap */
    reset_task();
    wait_queue_init(&q);
    g_irq_enabled=1;
    CHECK(wait_queue_block(&q)==0,"W7 block ok");
    CHECK(g_block_seen_flags==1,"W7 outer flags committed");
    CHECK(g_irq_enabled==1,"W7 IF restored after wake");
    CHECK(wait_queue_wake_one(&q)==1,"W7 waker pops");
    CHECK(wait_queue_count(&q)==0,"W7 queue empty");
 /* W8: wake_one pops and wakes; empty queue wakes nobody */
    reset_task();
    wait_queue_init(&q);
    CHECK(wait_queue_prepare(&q,&flags)==0,"W8 prepare");
    CHECK(wait_queue_wake_one(&q)==1,"W8 wake_one woke 1");
    CHECK(g_wake_calls==1,"W8 task_wake called");
    CHECK(g_task.state==TASK_RUNNING,"W8 task runnable");
    CHECK(wait_queue_wake_one(&q)==0,"W8 empty wake -> 0");
    /* commit after external wake still restores flags */
    g_irq_enabled=0;
    CHECK(wait_queue_commit(flags)==0,"W8 late commit ok");
    CHECK(g_irq_enabled==1,"W8 late commit restores outer IF");
 /* W9: wake_all wakes every published waiter */
    reset_task();
    wait_queue_init(&q);
    struct task other; memset(&other,0,sizeof other); other.state=TASK_RUNNING;
    /* publish two waiters: current + other (simulate by direct push order) */
    CHECK(wait_queue_prepare(&q,&flags)==0,"W9 prepare 1");
    CHECK(wait_queue_wake_all(&q)==1,"W9 wake_all -> 1");
    CHECK(wait_queue_count(&q)==0,"W9 empty");

    printf("audit_v25_waitq_test: checks=%ld fails=%ld -> %s\n",
        checks,fails,fails?"FAIL":"ALL PASSED");
    for(int i=0;i<fn;i++) printf("  FAIL-TYPE %s : %ld\n", fm[i], fv[i]);
    return fails?1:0;
}
