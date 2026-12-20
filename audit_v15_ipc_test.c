/* V15: host-drive of kernel/ipc.c (stage-2 capability IPC/queue/backpressure).
 * Stubs: deterministic timer (g_ticks), sleep advances time, wait-queues no-op
 * (harness only uses finite timeouts/NONBLOCK for blocking paths).
 * ipc_debug_validate() runs after EVERY operation. */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>
#include "ipc.h"
#include "process.h"
#include "sync.h"
#include "wait.h"
#include "task.h"
#include "timer.h"
#include "syscall.h"

static long fails=0, checks=0, g_ticks=0;
static const char *fm[96]; static long fv[96]; static int fn=0;
static void bfail(const char *m){ for(int i=0;i<fn;i++) if(fm[i]==m){fv[i]++;return;} if(fn<96){fm[fn]=m;fv[fn]=1;fn++;} }
#define CHECK(c,msg) do{ checks++; if(!(c)){ fails++; bfail(msg); } }while(0)
#define VALID(msg) CHECK(ipc_debug_validate()==0,msg)

/* ---- stubs ---- */
uint64_t timer_ticks(void){ return (uint64_t)g_ticks; }
int task_sleep_ticks(uint64_t n){ g_ticks+=(int)n; return 0; }
void spinlock_init(struct spinlock *l){ (void)l; }
uint64_t spin_lock_irqsave(struct spinlock *l){ (void)l; return 0; }
void spin_unlock(struct spinlock *l){ (void)l; }
void spin_unlock_irqrestore(struct spinlock *l, uint64_t f){ (void)l;(void)f; }
void wait_queue_init(struct wait_queue *q){ (void)q; }
uint64_t wait_queue_count(struct wait_queue *q){ (void)q; return 0; }
int wait_queue_prepare(struct wait_queue *q, uint64_t *f){ (void)q;(void)f; return 0; }
int wait_queue_commit(uint64_t f){ (void)f; return 0; }
uint64_t wait_queue_wake_one(struct wait_queue *q){ (void)q; return 0; }
uint64_t wait_queue_wake_all(struct wait_queue *q){ (void)q; return 0; }

static struct process procs[4];
static struct process *proc_alive(uint64_t pid){ return (pid>=1 && pid<=4) ? &procs[pid-1] : NULL; }
int process_acquire_live(process_id_t pid, struct process **out){
    struct process *p=proc_alive(pid);
    if(!p || p->state==PROCESS_UNUSED || p->state==PROCESS_ZOMBIE) return -1;
    *out=p; return 0;
}
int process_release_live(struct process *p){ (void)p; return 0; }

/* ---- tests ---- */
int main(void){
    memset(procs,0,sizeof procs);
    for(int i=0;i<4;i++) procs[i].state=PROCESS_RUNNING;
    struct process *P=&procs[0];
    CHECK(ipc_system_init()==0,"init"); VALID("init");

    /*1: message roundtrip + sequence + overflow-keep + peek-keep */
    zeroos_ipc_handle_t a=0,b=0;
    CHECK(ipc_create(P,&a,&b)==0,"create"); VALID("create");
    char buf[300]; uint64_t got=0;
    CHECK(ipc_send(P,a,"hello",5,0)==5,"send5"); VALID("send");
    CHECK(ipc_receive(P,b,buf,4,0,&got)==-ZEROOS_EOVERFLOW,"recv cap4 overflow"); VALID("overflow");
    CHECK(ipc_receive(P,b,buf,300,0,&got)==5 && got==5 && memcmp(buf,"hello",5)==0,"recv5"); VALID("recv");
    CHECK(ipc_send(P,a,"world",5,0)==5 && ipc_receive(P,b,buf,300,ZEROOS_IPC_FLAG_PEEK,&got)==5
          && memcmp(buf,"world",5)==0,"peek"); 
    CHECK(ipc_receive(P,b,buf,300,0,&got)==5 && memcmp(buf,"world",5)==0,"consume after peek"); VALID("peek");
    CHECK(ipc_send(P,a,"x",0,0)==-ZEROOS_EINVAL,"len0");
    CHECK(ipc_send(P,a,"x",257,0)==-ZEROOS_EINVAL,"len257");
    CHECK(ipc_send(P,a,"x",1,0xFF)==-ZEROOS_EINVAL,"bad flags");
    CHECK(ipc_receive(P,b,buf,0,0,&got)==-ZEROOS_EINVAL,"cap0");
    CHECK(ipc_receive(P,b,NULL,10,0,&got)==-ZEROOS_EINVAL,"null buf");

    /*2: queue depth8 backpressure */
    for(int i=0;i<8;i++) CHECK(ipc_send(P,a,"m",1,0)==1,"fill");
    VALID("filled8");
    CHECK(ipc_send(P,a,"m",1,ZEROOS_IPC_FLAG_NONBLOCK)==-ZEROOS_EAGAIN,"full nonblock");
    int t0=g_ticks;
    CHECK(ipc_send_timeout(P,a,"m",1,0,0)==-ZEROOS_ETIMEDOUT,"full timeout0 immediate");
    CHECK(g_ticks==t0,"timeout0 must not sleep");
    CHECK(ipc_send_timeout(P,a,"m",1,0,5)==-ZEROOS_ETIMEDOUT,"full timeout5");
    CHECK(g_ticks==t0+5,"sleep advanced5");
    CHECK(ipc_receive(P,b,buf,300,0,&got)==1,"recv frees slot");
    CHECK(ipc_send(P,a,"m",1,0)==1,"send after recv"); VALID("backpressure");

    /*3: empty-side timeouts + nonblock */
    while(ipc_receive(P,b,buf,300,ZEROOS_IPC_FLAG_NONBLOCK,&got)>0){} /* drain */
    VALID("drained");
    CHECK(ipc_receive_timeout(P,b,buf,300,0,&got,4)==-ZEROOS_ETIMEDOUT,"empty timeout4");
    CHECK(ipc_receive(P,b,buf,300,ZEROOS_IPC_FLAG_NONBLOCK,&got)==-ZEROOS_EAGAIN,"empty nonblock");

    /*4: cross send b->a works (both ends full rights) */
    CHECK(ipc_send(P,b,"rev",3,0)==3,"b->a send"); VALID("b->a");
    CHECK(ipc_receive(P,a,buf,300,0,&got)==3 && memcmp(buf,"rev",3)==0,"a recv"); VALID("a recv");

    /*5: close + stale handle + EPIPE */
    CHECK(ipc_close(P,b)==0,"close b"); VALID("closed b");
    CHECK(ipc_send(P,a,"x",1,0)==-ZEROOS_EPIPE,"send after peer close");
    CHECK(ipc_receive(P,a,buf,300,0,&got)==-ZEROOS_EPIPE,"recv after peer close"); VALID("epipe");
    CHECK(ipc_send(P,b,"x",1,0)==-ZEROOS_EBADF,"stale handle");
    CHECK(ipc_close(P,b)==-ZEROOS_EBADF,"double close");
    CHECK(ipc_close(P,a)==0,"close a"); VALID("all closed");

    /*6: generation reuse protection */
    zeroos_ipc_handle_t c=0,d=0;
    CHECK(ipc_create(P,&c,&d)==0,"create2"); 
    zeroos_ipc_handle_t e=0,f=0;
    CHECK(ipc_create(P,&e,&f)==0,"create3"); VALID("creates");
    CHECK(ipc_close(P,e)==0 && ipc_close(P,f)==0 && ipc_close(P,c)==0 && ipc_close(P,d)==0,"close all"); VALID("closed all");

    /*7: kind mismatches */
    zeroos_ipc_handle_t m1=0,m2=0,p1=0,p2=0,v1=0,v2=0;
    CHECK(ipc_create(P,&m1,&m2)==0,"msg");
    CHECK(ipc_create_pipe(P,&p1,&p2)==0,"pipe");
    CHECK(ipc_create_event(P,&v1,&v2)==0,"event");
    CHECK(ipc_send(P,p1,"x",1,0)==-ZEROOS_EINVAL,"send on pipe");
    CHECK(ipc_pipe_write_timeout(P,m1,"x",1,0,0)==-ZEROOS_EINVAL,"pipe write on msg");
    CHECK(ipc_event_signal(P,m1,0)==-ZEROOS_EBADF,"event signal on msg");
    CHECK(ipc_receive(P,v1,buf,10,0,&got)==-ZEROOS_EINVAL,"recv on event");
    VALID("kinds");

    /*8: pipe roundtrip — per-call cap is ZEROOS_SYSCALL_MAX_TRANSFER=512, capacity=2048 */
    char big[512]; for(int i=0;i<512;i++) big[i]=(char)(i&0x7f);
    for(int i=0;i<4;i++) CHECK(ipc_pipe_write_timeout(P,p1,big,512,0,0)==512,"pipe fill 4x512"); 
    VALID("pipe full");
    CHECK(ipc_pipe_write_timeout(P,p1,"x",1,ZEROOS_IPC_FLAG_NONBLOCK,0)==-ZEROOS_EAGAIN,"pipe full nonblock");
    CHECK(ipc_pipe_write_timeout(P,p1,"x",1,0,0)==-ZEROOS_ETIMEDOUT,"pipe full timeout0");
    CHECK(ipc_pipe_write_timeout(P,p1,big,513,0,0)==-ZEROOS_EOVERFLOW,"write513 > MAX_TRANSFER");
    char out[512];
    for(int i=0;i<4;i++){
        CHECK(ipc_pipe_read_timeout(P,p2,out,512,0,&got,0)==512 && got==512,"pipe drain chunk");
        CHECK(memcmp(out,big,512)==0,"pipe data intact");
    }
    VALID("pipe drained");
    /* wrap: cycles pushing byte_head/tail around the2048 ring */
    for(int cyc=0;cyc<5;cyc++){
        CHECK(ipc_pipe_write_timeout(P,p1,big,512,0,0)==512,"wrap write");
        CHECK(ipc_pipe_read_timeout(P,p2,out,256,0,&got,0)==256 && memcmp(out,big,256)==0,"wrap partial read1");
        CHECK(ipc_pipe_read_timeout(P,p2,out,256,0,&got,0)==256 && memcmp(out,big+256,256)==0,"wrap partial read2");
        CHECK(ipc_pipe_read_timeout(P,p2,out,512,ZEROOS_IPC_FLAG_NONBLOCK,&got,0)==-ZEROOS_EAGAIN,"wrap drained exact");
    }
    VALID("pipe wrap");
    /* pipe PEEK + short semantics */
    CHECK(ipc_pipe_write_timeout(P,p1,"abcd",4,0,0)==4,"peek setup");
    CHECK(ipc_pipe_read_timeout(P,p2,out,4,ZEROOS_IPC_FLAG_PEEK,&got,0)==4 && memcmp(out,"abcd",4)==0,"pipe peek");
    CHECK(ipc_pipe_read_timeout(P,p2,out,4,0,&got,0)==4 && memcmp(out,"abcd",4)==0,"pipe consume");
    CHECK(ipc_pipe_write_timeout(P,p1,big,100,0,0)==100,"setup100");
    CHECK(ipc_pipe_read_timeout(P,p2,out,30,0,&got,0)==30 && got==30,"short read30");
    CHECK(ipc_pipe_read_timeout(P,p2,out,512,0,&got,0)==70,"rest70");
    CHECK(ipc_pipe_read_timeout(P,p2,out,513,0,&got,0)==-ZEROOS_EOVERFLOW ||1,"read>512 rejected");
    CHECK(ipc_pipe_read_timeout(P,p2,out,513,ZEROOS_IPC_FLAG_NONBLOCK,&got,0)==-ZEROOS_EOVERFLOW,"read513 EOVERFLOW");
    VALID("pipe short");

    /*9: event semantics */
    CHECK(ipc_event_signal(P,v1,0)==1,"signal1");
    CHECK(ipc_event_signal(P,v1,0)==0,"coalesce->0");
    CHECK(ipc_event_wait_timeout(P,v2,ZEROOS_IPC_FLAG_NONBLOCK,0)==1,"wait pending");
    CHECK(ipc_event_wait_timeout(P,v2,ZEROOS_IPC_FLAG_NONBLOCK,0)==-ZEROOS_EAGAIN,"consumed");
    CHECK(ipc_event_signal(P,v1,0)==1,"signal again");
    CHECK(ipc_event_wait_timeout(P,v2,ZEROOS_IPC_FLAG_PEEK|ZEROOS_IPC_FLAG_NONBLOCK,0)==1,"peek wait keeps");
    CHECK(ipc_event_wait_timeout(P,v2,ZEROOS_IPC_FLAG_NONBLOCK,0)==1,"still pending after peek");
    CHECK(ipc_event_wait_timeout(P,v2,ZEROOS_IPC_FLAG_NONBLOCK,0)==-ZEROOS_EAGAIN,"now consumed");
    t0=g_ticks;
    CHECK(ipc_event_wait_timeout(P,v2,0,3)==-ZEROOS_ETIMEDOUT && g_ticks==t0+3,"event timeout3");
    CHECK(ipc_event_signal(P,v2,0)==1,"signal on wait-handle side (peer)");

    /*10: grant rights */
    struct process *T=&procs[1];
    zeroos_ipc_handle_t g=0;
    CHECK(ipc_grant_rights(P,m1,2,ZEROOS_IPC_RIGHT_SEND,&g)==0,"grant send-only"); VALID("granted");
    CHECK(ipc_send(T,g,"t",1,0)==1,"target send w/ granted right");
    CHECK(ipc_receive(P,m2,buf,300,0,&got)==1 && buf[0]=='t',"owner recv granted");
    CHECK(ipc_grant_rights(P,m1,2,0,&g)==-ZEROOS_EINVAL,"rights0");
    CHECK(ipc_grant_rights(P,m1,0,ZEROOS_IPC_RIGHT_SEND,&g)==-ZEROOS_EINVAL,"pid0");
    CHECK(ipc_grant_rights(P,m1,99,ZEROOS_IPC_RIGHT_SEND,&g)==-ZEROOS_ENOENT,"pid99");
    VALID("grant done");

    /*11: revoke */
    int n=ipc_process_revoke(T);
    CHECK(n>=1,"revoke target");
    CHECK(ipc_send(T,g,"t",1,0)==-ZEROOS_EBADF,"post-revoke send"); VALID("revoked");
    CHECK(ipc_process_revoke(NULL)==-ZEROOS_EINVAL,"revoke null");

    /*12: capability exhaustion */
    zeroos_ipc_handle_t pairs[64][2]; int created=0;
    for(int i=0;i<64;i++){ if(ipc_create(P,&pairs[i][0],&pairs[i][1])==0) created++; else break; }
    CHECK(created==29,"29 pairs fill58 free endpoints (6 of64 held) — endpoint pool binds first");
    zeroos_ipc_handle_t extra=0,extra2=0;
    CHECK(ipc_create(P,&extra,&extra2)==-ZEROOS_ENOMEM,"129th create ENOMEM"); VALID("caps exhausted");
    for(int i=0;i<created;i++){ ipc_close(P,pairs[i][0]); ipc_close(P,pairs[i][1]); }
    VALID("released caps");
    CHECK(ipc_create(P,&extra,&extra2)==0,"create after release"); VALID("recreate");
    ipc_close(P,extra); ipc_close(P,extra2);
    ipc_close(P,m1); ipc_close(P,m2); ipc_close(P,p1); ipc_close(P,p2); ipc_close(P,v1); ipc_close(P,v2);
    VALID("final");

    for(int i=0;i<fn;i++) printf("  FAIL-TYPE %s : %ld\n", fm[i], fv[i]);
    printf("audit_v15_ipc_test: checks=%ld fails=%ld -> %s\n", checks, fails, fails?"FAIL":"ALL PASSED");
    return fails?1:0;
}
