/* V22: kernel/task.c (scheduler core) deep drive on host.
 *
 * Real task.c runs unmodified; context_switch_ex is emulated with POSIX
 * ucontext (swapcontext) while honouring the handoff protocol, and the
 * privileged instructions (cli/sti/hlt) are skip-emulated via a SIGSEGV
 * decoder so task_irq_save/idle-loop code paths execute as written.
 * Covers: init markers, create/publish/lookup, priority+age pick order,
 * per-CPU aging (D-67), two-phase block/wake, timed sleep, exit->reap->
 * slot reuse, affinity/priority rejections, invariant validator throughout. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <ucontext.h>
#include <signal.h>
#include <sys/mman.h>
#include "task.h"
#include "cpu.h"

/* ---- check framework ---- */
static long fails=0, checks=0;
static const char *fm[64]; static long fv[64]; static int fn=0;
static void bfail(const char *m){ fails++; for(int i=0;i<fn;i++) if(fm[i]==m){fv[i]++;return;} if(fn<64){fm[fn]=m;fv[fn]=1;fn++;} }
#define CHECK(c,msg) do{ checks++; if(!(c)) bfail(msg); }while(0)

/* ---- host state ---- */
static uint64_t g_ticks=1000;
static uint64_t g_id_stx=0;
static uint32_t g_cpu_id=0;
static int g_markers=0, g_panic_seen=0;
static unsigned long g_fault_skips=0, g_page_frees=0;
static char g_log[256]; static int g_logn=0;
static void logc(char c){ if(g_logn<255) g_log[g_logn++]=c; g_log[g_logn]=0; }

static ucontext_t g_uctx[ZEROOS_MAX_TASKS];
static char g_ctx_live[ZEROOS_MAX_TASKS];
static uint64_t g_ctx_stack[ZEROOS_MAX_TASKS];
static uint64_t g_ctx_id[ZEROOS_MAX_TASKS];
static uint64_t g_running_slot=0;
static uint64_t g_pending_top=0;
static struct task *g_pending_task=0;
static uintptr_t g_task_base=0;

/* ---- fault skip handler (cli/sti/hlt are privileged) ---- */
static void fault_handler(int sig, siginfo_t *si, void *vuc){
    (void)sig;(void)si;
    ucontext_t *uc=(ucontext_t *)vuc;
    unsigned char *ip=(unsigned char *)(uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
    if(*ip==0xFA || *ip==0xFB || *ip==0xF4){        /* cli / sti / hlt */
        if(++g_fault_skips>20000000UL){
            fprintf(stderr,"V22: fault-skip budget exhausted\n"); _exit(3);
        }
        uc->uc_mcontext.gregs[REG_RIP]+=1;
        return;
    }
    fprintf(stderr,"V22: HOST FAULT sig=%d rip=%p byte=0x%02x\n",sig,(void*)ip,*ip);
    _exit(2);
}

/* ---- slot mapping ---- */
static uint64_t slot_of_task(const struct task *t){
    uintptr_t p=(uintptr_t)t;
    if(!g_task_base) return ~0ULL;
    if(p<g_task_base || p>=g_task_base+ZEROOS_MAX_TASKS*sizeof(struct task)) return ~0ULL;
    uint64_t s=(p-g_task_base)/sizeof(struct task);
    if(g_task_base+s*sizeof(struct task)!=p) return ~0ULL;
    return s;
}

/* ---- kernel stubs ---- */
void serial_write_public(const char *t){
    if(strstr(t,"PANIC")){
        g_panic_seen=1;
        fputs(t,stderr);
        fprintf(stderr,"V22: kernel PANIC observed -> abort\n");
        _exit(1);
    }
    if(!strncmp(t,"ZEROOS: scheduler",17)) ++g_markers;
    fputs(t,stdout);
}
uint64_t timer_ticks(void){ return g_ticks; }
uint32_t cpu_current_id(void){ return g_cpu_id; }
uint32_t cpu_online_count(void){ return 1; }
static struct cpu_local g_locals[ZEROOS_MAX_CPUS];
struct cpu_local *cpu_local_for_id(uint32_t id){ return id<ZEROOS_MAX_CPUS ? &g_locals[id] : 0; }
const struct cpu_local *cpu_local(void){ return &g_locals[0]; }
void cpu_relax(void){ __asm__ volatile("rep nop" ::: "memory"); }
void *page_alloc_contiguous(uint64_t pages){
    void *p=aligned_alloc(4096,(size_t)pages*4096ULL); if(p) memset(p,0,(size_t)pages*4096ULL); return p; }
void page_free_contiguous(void *p, uint64_t pages){ (void)pages; ++g_page_frees; free(p); }
uint64_t memory_max_physical(void){ return 1ULL<<50; }
uint64_t gdt_kernel_stack(void){
    static __attribute__((aligned(16))) uint64_t dummy[512];
    return (uint64_t)&dummy[256]; }
int gdt_set_kernel_stack(uint64_t top){
    g_pending_top=top;
    g_pending_task=g_locals[g_cpu_id].scheduler_current;  /* dispatch published target here */
    return 0; }
int apic_send_ipi(uint32_t apic, uint32_t vec){ (void)apic;(void)vec; return 0; }
const struct smp_cpu_record *smp_cpu_record(uint32_t cpu){ (void)cpu; return 0; }
uint64_t smp_bootstrap_stack(uint32_t cpu){ (void)cpu; return 0; }
uint32_t smp_online_count(void){ return 1; }
int smp_mark_cpu_offline(uint32_t cpu){ (void)cpu; return 0; }
int cpu_mark_offline(uint32_t cpu){ (void)cpu; return 0; }
int tlb_cpu_is_online(uint32_t cpu){ (void)cpu; return 1; }
int tlb_unregister_current_cpu(uint32_t cpu){ (void)cpu; return 0; }
struct thread *thread_address_space(struct thread *t){ (void)t; return 0; }
int vmm_space_activate(struct vmm_space *s){ (void)s; return 0; }
int vmm_activate_kernel(void){ return 0; }
void spinlock_init(struct spinlock *l){ (void)l; }
void spin_lock(struct spinlock *l){ (void)l; }
void spin_unlock(struct spinlock *l){ (void)l; }
uint64_t spin_lock_irqsave(struct spinlock *l){ (void)l; return 0; }
void spin_unlock_irqrestore(struct spinlock *l, uint64_t f){ (void)l;(void)f; }

/* ---- ucontext-based context_switch_ex ---- */
void task_trampoline(void);            /* provided below */
void context_switch_ex(uint64_t *old_sp, const uint64_t *new_sp,
                       struct interrupt_frame *frame){
    (void)old_sp;(void)new_sp;(void)frame;
    uint64_t my=g_running_slot;
    if(!g_pending_top || !g_pending_task){ fprintf(stderr,"V22: switch without pending target\n"); _exit(4); }
    struct task *target=g_pending_task;
    uint64_t in=slot_of_task(target);
    if(in==~0ULL || target->kernel_stack_top!=g_pending_top){
        fprintf(stderr,"V22: target slot unmappable or stack mismatch\n"); _exit(4); }
    g_pending_top=0; g_pending_task=0;
    if(in==~0ULL){ fprintf(stderr,"V22: target slot unmappable\n"); _exit(4); }
    if(!g_ctx_live[in] || g_ctx_id[in]!=target->id){  /* slot reuse: rebuild */
        if(getcontext(&g_uctx[in])!=0){ perror("getcontext"); _exit(4); }
        uint64_t sb=target->stack_base;
        /* Keep the fabricated saved_context frame (top 64 bytes) intact:
         * task_saved_context_ok reads *(saved_stack+48) after every switch. */
        g_uctx[in].uc_stack.ss_sp=(void *)(uintptr_t)(sb+16);   /* skip guard word */
        g_uctx[in].uc_stack.ss_size=ZEROOS_TASK_STACK_SIZE-16-256;
        g_uctx[in].uc_link=0;
        makecontext(&g_uctx[in],task_trampoline,0);
        g_ctx_live[in]=1; g_ctx_stack[in]=target->stack_base; g_ctx_id[in]=target->id;
    }
    if(swapcontext(&g_uctx[my],&g_uctx[in])!=0){ perror("swapcontext"); _exit(4); }
    /* resumed: we are back in the task that initiated this switch */
    g_running_slot=my;
}
void task_trampoline(void){
    g_running_slot=slot_of_task(task_current());
    task_trampoline_body();
}

/* ---- test entries ---- */
static void entry_a(void *arg){ (void)arg; logc('a'); task_exit(); }
static void entry_h(void *arg){ (void)arg; logc('H'); task_exit(); }
static void entry_l(void *arg){ (void)arg; logc('L'); task_exit(); }
static void entry_t(void *arg){ (void)arg; logc('t'); task_exit(); }
static void entry_blk(void *arg){
    (void)arg; logc('b');
    if(task_prepare_block()!=0){ logc('!'); task_exit(); }
    if(task_block()!=0){ logc('?'); task_exit(); }
    logc('B'); task_exit();
}
static void entry_slp(void *arg){
    (void)arg; logc('s');
    if(task_sleep_until(timer_ticks()+50)!=0){ logc('!'); task_exit(); }
    logc('S'); task_exit();
}
static void entry_ext(void *arg){ (void)arg; logc('x'); task_exit(); }
static void entry_reuse(void *arg){ (void)arg; logc('r'); task_exit(); }
static void entry_drv(void *arg);

int main(void){
    setvbuf(stdout,0,_IONBF,0);
    struct sigaction sa; memset(&sa,0,sizeof sa);
    sa.sa_sigaction=fault_handler; sa.sa_flags=SA_SIGINFO|SA_NODEFER;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV,&sa,0); sigaction(SIGILL,&sa,0); sigaction(SIGBUS,&sa,0);
    g_locals[0].online=1; g_locals[0].cpu_id=0;

    /* ---- pre-scheduler tests ---- */
    CHECK(task_system_init()==0,"system_init");
    g_task_base=(uintptr_t)task_current();   /* current == &tasks[0] post-init */
    CHECK(g_markers==3,"three scheduler self-test markers");
    CHECK(task_count()==2,"bootstrap+idle");
    CHECK(task_debug_validate()==0,"validate after init");
    CHECK(task_scheduler_ready()==0,"not ready before publish");

    uint64_t id_drv=0;
    CHECK(task_create(entry_drv,0,&id_drv)==0 && id_drv>=2,"create driver");
    CHECK(task_create_owned_staged(entry_t,0,0,&g_id_stx)==0 && g_id_stx>=2,"staged create");
    struct task *stx=task_lookup(g_id_stx);
    CHECK(stx && stx->state==TASK_BLOCKED,"staged is BLOCKED, not queued");
    CHECK(task_debug_validate()==0,"validate staged");
    CHECK(task_publish_staged(g_id_stx)==0,"publish staged");
    stx=task_lookup(g_id_stx);
    CHECK(stx && stx->state==TASK_RUNNABLE,"published is RUNNABLE");
    CHECK(task_debug_validate()==0,"validate published");

    struct task *drv=task_lookup(id_drv);
    CHECK(drv && task_priority(drv)==ZEROOS_TASK_PRIORITY_DEFAULT,"default priority");
    CHECK(task_set_priority(drv,200)==-1,"priority > MAX rejected");
    CHECK(task_set_affinity(drv,0)==-1,"affinity 0 rejected");
    CHECK(task_set_affinity(drv,2ULL)==-1,"affinity without online CPU rejected");
    CHECK(task_set_priority(drv,18)==0 && task_priority(drv)==18,"set priority 18");
    CHECK(task_set_priority(drv,ZEROOS_TASK_PRIORITY_DEFAULT)==0,"restore default");
    CHECK(task_cpu_offline(1)==-13,"offline with 1 CPU rejected");
    CHECK(task_stack_high_water(drv)>0,"stack paint intact pre-run");
    CHECK(task_debug_validate()==0,"final pre-start validate");

    printf("V22: entering scheduler (bootstrap blocks forever)\n");
    task_start_first();
    /* unreachable */
    fprintf(stderr,"V22: bootstrap resumed unexpectedly\n");
    return 9;
}

static void entry_drv(void *arg){
    (void)arg;
    CHECK(task_debug_validate()==0,"driver validates");

    /* D-67: runnable_age increments once per scheduler-tick CALLER.
     * Four simulated CPU ticks in one global tick period age the queued
     * task by 4 (UP hardware would age it by 1). */
    uint64_t id_qa=0,id_ql=0,id_qh=0,id_blk=0,id_slp=0,id_ext=0,id_ru=0;
    CHECK(task_create(entry_a,0,&id_qa)==0,"create QA");
    struct task *qa=task_lookup(id_qa);
    CHECK(qa && qa->runnable_age==0,"QA age starts 0");
    task_scheduler_tick(); task_scheduler_tick();
    task_scheduler_tick(); task_scheduler_tick();   /* 4 CPUs' worth of ticks */
    qa=task_lookup(id_qa);
    CHECK(qa && qa->runnable_age==4,"D-67: age += 4 after one4-CPU tick period (UP=1)");

    /* priority pick order */
    CHECK(task_create(entry_l,0,&id_ql)==0,"create QLOW");
    CHECK(task_create(entry_h,0,&id_qh)==0,"create QHIGH");
    struct task *qh=task_lookup(id_qh);
    CHECK(qh && task_set_priority(qh,20)==0,"QHIGH priority 20");
    g_logn=0; g_log[0]=0;
    task_yield();                       /* run the queued pool */
    /* after all pool tasks ran/exited, driver resumes */
    CHECK(strcmp(g_log,"HtaL")==0,"pick order H,t,a,L (priority then age/queue)");
    struct task *stx2=task_lookup(g_id_stx);
    CHECK(stx2 && task_stack_high_water(stx2)>0,"STX stack still painted (zombie)");
    CHECK(task_debug_validate()==0,"validate after pool ran");

    /* two-phase block + remote wake */
    CHECK(task_create(entry_blk,0,&id_blk)==0,"create BLK");
    g_logn=0; g_log[0]=0;
    task_yield();                       /* BLK runs, blocks, driver resumes */
    CHECK(strcmp(g_log,"b")==0,"BLK logged b1 and blocked");
    struct task *bk=task_lookup(id_blk);
    CHECK(bk && bk->state==TASK_BLOCKED,"BLK is BLOCKED (not queued)");
    CHECK(task_debug_validate()==0,"validate while BLK blocked");
    CHECK(task_wake(bk)==0,"wake BLK");
    CHECK(task_wake(bk)==-1,"double wake rejected");
    task_yield();                       /* BLK resumes past task_block */
    CHECK(strcmp(g_log,"bB")==0,"BLK resumed after wake (b1..b2)");
    CHECK(task_debug_validate()==0,"validate after wake cycle");

    /* timed sleep */
    CHECK(task_create(entry_slp,0,&id_slp)==0,"create SLP");
    g_logn=0; g_log[0]=0;
    task_yield();                       /* SLP runs, sleeps */
    CHECK(strcmp(g_log,"s")==0,"SLP logged s0 and slept");
    struct task *sl=task_lookup(id_slp);
    CHECK(sl && sl->state==TASK_BLOCKED && sl->sleep_armed,"SLP on sleep queue");
    g_ticks=1060;                      /* pass the 1050 deadline */
    task_scheduler_tick();              /* wake expired */
    sl=task_lookup(id_slp);
    CHECK(sl && sl->state==TASK_RUNNABLE,"SLP woken by tick");
    task_yield();                       /* SLP resumes */
    CHECK(strcmp(g_log,"sS")==0,"SLP resumed after deadline");
    CHECK(task_debug_validate()==0,"validate after sleep cycle");

    /* exit -> reap -> slot reuse */
    task_scheduler_tick();               /* clear any zombie left by earlier stages */
    CHECK(task_create(entry_ext,0,&id_ext)==0,"create EXT");
    uint64_t before_reuse=task_count();
    g_logn=0; g_log[0]=0;
    task_yield();                       /* EXT runs and exits */
    CHECK(strcmp(g_log,"x")==0,"EXT ran");
    struct task *ex=task_lookup(id_ext);
    CHECK(ex && ex->state==TASK_ZOMBIE,"EXT is ZOMBIE after exit");
    unsigned long frees_before=g_page_frees;
    task_scheduler_tick();              /* reap */
    CHECK(g_page_frees==frees_before+1,"zombie stack freed");
    CHECK(task_lookup(id_ext)==0,"reaped slot lookup empty");
    CHECK(task_count()==before_reuse-1,"count dropped after reap");
    CHECK(task_create(entry_reuse,0,&id_ru)==0 && id_ru>=2,"slot+id reuse after reap");
    g_logn=0; g_log[0]=0;
    task_yield();                       /* REUSE runs */
    CHECK(strcmp(g_log,"r")==0,"reused slot task ran");
    CHECK(task_debug_validate()==0,"final validate");
    CHECK(g_markers==3,"markers unchanged (no extra scheduler lines)");

    printf("V22 summary: checks=%ld fails=%ld fault_skips=%lu page_frees=%lu log-final=%s\n",
        checks,fails,g_fault_skips,g_page_frees,g_log);
    for(int i=0;i<fn;i++) printf("  FAIL-TYPE %s : %ld\n", fm[i], fv[i]);
    printf("audit_v22_task_test: checks=%ld fails=%ld -> %s\n",
        checks,fails,fails?"FAIL":"ALL PASSED");
    exit(fails?1:0);
}
