/* V16: host-drive of kernel/shmem.c (map/grant/revoke lifecycle, D-49 area).
 * Fake vaddr->page table with fail-injection; page tracking for leaks;
 * shmem_debug_validate() after every operation. */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>
#include "shmem.h"
#include "process.h"
#include "sync.h"
#include "vmm.h"
#include "syscall.h"

static long fails=0, checks=0;
static const char *fm[96]; static long fv[96]; static int fn=0;
static void bfail(const char *m){ for(int i=0;i<fn;i++) if(fm[i]==m){fv[i]++;return;} if(fn<96){fm[fn]=m;fv[fn]=1;fn++;} }
#define CHECK(c,msg) do{ checks++; if(!(c)){ fails++; bfail(msg); } }while(0)
#define VALID(msg) CHECK(shmem_debug_validate()==0,msg)

/* ---- page tracking ---- */
#define MAXP 4096
static void *pages_live[MAXP]; static int np_live=0;
void *page_alloc_zero(void){
    void *p=aligned_alloc(4096,4096); if(!p) return 0; memset(p,0,4096);
    if(np_live<MAXP) pages_live[np_live++]=p;
    return p;
}
void page_free(void *p){
    for(int i=0;i<np_live;i++) if(pages_live[i]==p){ pages_live[i]=pages_live[--np_live]; return; }
    bfail("page_free of unknown/double-free page");
}
int memory_page_is_allocated(void *p){
    for(int i=0;i<np_live;i++) if(pages_live[i]==p) return 1; return 0;
}

/* ---- fake address space ---- */
#define MAXM 512
static struct { uint64_t vaddr; void *page; } vtable[MAXM]; static int nv=0;
static int map_fail_at=-1, map_calls=0;   /* fail the Nth process_address_space_map_page */
static int unmap_mismatch=0;              /* force unmap_range mismatch (EBUSY path) */
static int vmm_lookup(uint64_t va, void **page){
    for(int i=0;i<nv;i++) if(vtable[i].vaddr==va){ *page=vtable[i].page; return 1; } return 0;
}
static int vtable_del(uint64_t va){
    for(int i=0;i<nv;i++) if(vtable[i].vaddr==va){ vtable[i]=vtable[--nv]; return 0; } return-1;
}
int process_address_space_map_page(struct process *p, uint64_t va, uint64_t phys, uint64_t flags){
    (void)p;(void)flags; map_calls++;
    if(map_fail_at>=0 && map_calls==map_fail_at) return -1;   /* inject */
    void *dup; if(vmm_lookup(va,&dup)) return -1;             /* EEXIST */
    if(nv>=MAXM) return -1;
    vtable[nv].vaddr=va; vtable[nv].page=(void*)phys; nv++;
    p->resident_pages++;
    return 0;
}
int process_address_space_unmap_range(struct process *p, uint64_t va, const uint64_t *pages, uint64_t count){
    (void)pages;
    if(unmap_mismatch){ unmap_mismatch=0; return -1; }
    for(uint64_t i=0;i<count;i++){
        void *cur;
        if(!vmm_lookup(va+i*VMM_PAGE_SIZE,&cur)) return -1;
        if(p->resident_pages==0) return -1;
        vtable_del(va+i*VMM_PAGE_SIZE);
        p->resident_pages--;
    }
    return 0;
}
uint64_t vmm_space_translate(const struct vmm_space *s, uint64_t va){
    (void)s; void *pg; return vmm_lookup(va,&pg)?(uint64_t)pg:0;
}
int vmm_space_unmap_page(struct vmm_space *s, uint64_t va){
    (void)s; return vtable_del(va)==0?0:-1;
}

/* ---- process/spin stubs ---- */
static struct process procs[3];
int process_acquire_live(process_id_t pid, struct process **out){
    if(pid<1||pid>3) return -1;
    struct process *p=&procs[pid-1];
    if(p->state==PROCESS_UNUSED||p->state==PROCESS_ZOMBIE) return -1;
    *out=p; return 0;
}
int process_release_live(struct process *p){ (void)p; return 0; }
void spinlock_init(struct spinlock *l){ (void)l; }
uint64_t spin_lock_irqsave(struct spinlock *l){ (void)l; return 0; }
void spin_unlock_irqrestore(struct spinlock *l, uint64_t f){ (void)l;(void)f; }

int main(void){
    memset(procs,0,sizeof procs);
    for(int i=0;i<3;i++) procs[i].state=PROCESS_RUNNING;
    struct process *P=&procs[0];
    CHECK(shmem_system_init()==0,"init"); VALID("init");

    /*1: size validation */
    zeroos_shmem_handle_t h=0;
    CHECK(shmem_create(P,0,0,&h)==-ZEROOS_EINVAL,"size0");
    CHECK(shmem_create(P,ZEROOS_SHMEM_MAX_SIZE+1,0,&h)==-ZEROOS_EINVAL,"over max");
    CHECK(shmem_create(P,~0ULL,0,&h)==-ZEROOS_EINVAL,"~0");
    CHECK(shmem_create(P,4096,1,&h)==-ZEROOS_EINVAL,"bad flags");
    CHECK(shmem_create(P,4096,0,&h)==0 && h!=0,"create4k"); VALID("created");

    printf("PHASE end-test1\n");
    /*2: map validation */
    uint64_t mapped=0;
    CHECK(shmem_map(P,h,0,0,&mapped)==-ZEROOS_EINVAL,"vaddr0");
    CHECK(shmem_map(P,h,0x1234,0,&mapped)==-ZEROOS_EINVAL,"unaligned");
    CHECK(shmem_map(P,h,0x800000000000ULL,0,&mapped)==-ZEROOS_EINVAL,"outside user39-bit group");
    CHECK(shmem_map(P,h,1ULL<<40,0,&mapped)==-ZEROOS_EINVAL,"bad flag bit");
    uint64_t base=0x00007f0000000000ULL;   /* ZEROOS_USER_BASE */
    CHECK(shmem_map(P,h,base,0,&mapped)==0 && mapped==base,"map ok"); VALID("mapped");
    CHECK(P->resident_pages==1,"resident=1");
    /* double-map same vaddr -> EEXIST in vmm -> rollback path */
    map_fail_at=-1; map_calls=0;
    CHECK(shmem_map(P,h,base,0,&mapped)==-ZEROOS_EBUSY,"double-map rollback"); VALID("rollback clean");
    CHECK(P->resident_pages==1,"resident restored after rollback");
    CHECK(nv==1,"exactly1 fake pte");
    /* injected failure at page2 (object has2 pages? size4096=1page) -> use2-page object */
    zeroos_shmem_handle_t h2=0;
    CHECK(shmem_create(P,8192,0,&h2)==0,"create8k=2pages"); VALID("h2");
    map_fail_at=2; map_calls=0;
    CHECK(shmem_map(P,h2,0x00007f0000100000ULL,0,&mapped)==-ZEROOS_EBUSY,"fail at page2 -> rollback"); VALID("2page rollback");
    CHECK(P->resident_pages==1 && nv==1,"no leak after partial rollback");
    map_fail_at=-1;
    CHECK(shmem_map(P,h2,0x00007f0000100000ULL,0,&mapped)==0,"map h2"); VALID("h2 mapped");
    CHECK(P->resident_pages==3,"resident=1+2");

    printf("PHASE end-test2\n");
    /*3: unmap */
    CHECK(shmem_unmap(P,h2,0x00007f0000100800ULL)==-ZEROOS_EINVAL,"unaligned unmap");
    CHECK(shmem_unmap(P,h,0x00007f0000200000ULL)==-ZEROOS_EINVAL,"wrong vaddr");
    unmap_mismatch=1;
    CHECK(shmem_unmap(P,h2,0x00007f0000100000ULL)==-ZEROOS_EBUSY,"unmap_range mismatch -> EBUSY (mapping kept)"); VALID("mismatch kept");
    CHECK(P->resident_pages==3,"resident unchanged on EBUSY");
    CHECK(shmem_unmap(P,h2,0x00007f0000100000ULL)==0,"unmap h2"); VALID("h2 unmapped");
    CHECK(P->resident_pages==1 && nv==1,"resident back to1");

    printf("PHASE end-test3\n");
    /*4: close while mapped -> EBUSY; unmap then close */
    CHECK(shmem_close(P,h)==-ZEROOS_EBUSY,"close while mapped");
    CHECK(shmem_unmap(P,h,base)==0,"unmap h"); VALID("all unmapped");
    CHECK(P->resident_pages==0 && nv==0,"resident0");

    printf("PHASE end-test4\n");
    /*5: grant rights semantics (mask vs error) */
    zeroos_shmem_handle_t g=0;
    CHECK(shmem_grant(P,h,2,ZEROOS_SHMEM_RIGHT_MAP|ZEROOS_SHMEM_RIGHT_GRANT|ZEROOS_SHMEM_RIGHT_CLOSE,&g)==0,"grant MAP|GRANT|CLOSE"); VALID("granted");
    CHECK(shmem_grant(P,h,2,0,&g)==-ZEROOS_EINVAL,"rights0");
    CHECK(shmem_grant(P,h,0,ZEROOS_SHMEM_RIGHT_MAP,&g)==-ZEROOS_EINVAL,"pid0");
    CHECK(shmem_grant(P,h,99,ZEROOS_SHMEM_RIGHT_MAP,&g)==-ZEROOS_ENOENT,"pid99");
    /* target asks for WRITE but source-cap granted only MAP -> mask -> EPERM */
    zeroos_shmem_handle_t g2=0;
    struct process *T=&procs[1];
    CHECK(shmem_grant(T,g,3,ZEROOS_SHMEM_RIGHT_WRITE,&g2)==-ZEROOS_EPERM,"mask-to-zero -> EPERM");
    /* partial overlap: source MAP, ask MAP|WRITE -> silently reduced to MAP (documented behavior check) */
    zeroos_shmem_handle_t g3=0;
    int rc=shmem_grant(T,g,2,ZEROOS_SHMEM_RIGHT_MAP|ZEROOS_SHMEM_RIGHT_WRITE|ZEROOS_SHMEM_RIGHT_CLOSE,&g3);
    printf("INFO grant partial-overlap rc=%d (0=masked-downscope, %d=EPERM)\n",rc,-ZEROOS_EPERM);
    CHECK(rc==0||rc==-ZEROOS_EPERM,"partial grant either contract");
    /* target (only MAP right) cannot map with WRITE flag */
    if(rc==0){
        CHECK(shmem_map(T,g3,0x00007f0000300000ULL,ZEROOS_SHMEM_MAP_WRITE,&mapped)==-ZEROOS_EPERM,"MAP-only + WRITE flag -> EPERM");
        CHECK(shmem_map(T,g3,0x00007f0000300000ULL,0,&mapped)==0,"MAP-only read-map ok"); VALID("t-map");
        CHECK(shmem_unmap(T,g3,0x00007f0000300000ULL)==0,"t-unmap"); 
        int cg3=shmem_close(T,g3); CHECK(cg3==0,"close g3 with CLOSE right");
    }

    int cg=shmem_close(T,g); printf("INFO close(T,g) with CLOSE right = %d\n",cg); CHECK(cg==0,"close with CLOSE right succeeds");
    printf("PHASE end-test5\n");
    /*7: full revoke (clean): unmaps, drops caps, destroys objects, frees pages */
    printf("DEBUG before revoke: h=%llu h2=%llu\n",(unsigned long long)h,(unsigned long long)h2);
    printf("np_live=%d\n",np_live);
    int n=shmem_process_revoke(P);
    printf("INFO D-56: revoke dropped caps (see np_live drop) but returned n=%d\n",n);
    CHECK(n==0,"D-56: shmem_process_revoke always returns 0 (no count)");
    printf("DEBUG post-revoke np_live=%d nv=%d\n",np_live,nv); VALID("revoked");
    CHECK(P->resident_pages==0 && nv==0,"all unmapped");
    CHECK(np_live==0,"all object pages freed (no leak)");
    CHECK(shmem_map(P,h,base,0,&mapped)==-ZEROOS_EBADF,"stale handle after revoke");
    CHECK(shmem_close(P,h)==-ZEROOS_EBADF,"close stale");
    CHECK(shmem_process_revoke(NULL)==-ZEROOS_EINVAL,"revoke null");

    /*8: object exhaustion + generation reuse */
    zeroos_shmem_handle_t hs[16]; int created=0;
    for(int i=0;i<16;i++){ if(shmem_create(P,4096,0,&hs[i])==0) created++; else break; }
    printf("DEBUG created=%d\n",created); CHECK(created==16,"16 objects (MAX)");
    zeroos_shmem_handle_t extra=0;
    CHECK(shmem_create(P,4096,0,&extra)==-ZEROOS_ENOMEM,"17th -> ENOMEM (object table full)"); VALID("objs full");
    for(int i=0;i<created;i++) shmem_close(P,hs[i]);
    VALID("closed all objs");
    CHECK(np_live==0,"pages freed after close");
    CHECK(shmem_create(P,4096,0,&extra)==0,"recreate after close"); VALID("recreate");
    shmem_close(P,extra);
    /* caps exhaustion:64 caps */
    zeroos_shmem_handle_t capobjs[4]; int c2=0;
    for(int i=0;i<4;i++) if(shmem_create(P,4096,0,&capobjs[i])==0) c2++;
    zeroos_shmem_handle_t more[60]; int mc=0;
    for(int i=0;i<60;i++) if(shmem_create(P,4096,0,&more[i])==0) mc++;
    zeroos_shmem_handle_t fail=0;
    int frc=shmem_create(P,4096,0,&fail);
    printf("INFO caps:4obj+%d extra created, next rc=%d\n",mc,frc);
    CHECK(frc!=0,"cap pool exhausted fails");
    VALID("caps exhausted");
    for(int i=0;i<c2;i++) shmem_close(P,capobjs[i]);
    for(int i=0;i<mc;i++) shmem_close(P,more[i]);
    VALID("final");
    CHECK(np_live==0,"final: zero pages leaked");

    /*9: D-49 dynamic proof (LAST — it wedges the subsystem by design of the bug):
     * revoke checks resident_pages==0 AFTER vmm_space_unmap_page already ran,
     * so the EBUSY bail leaves the PTE gone + mapping record live -> retry
     * hits translate-mismatch EBUSY forever (capability/object leak). */
    {
        zeroos_shmem_handle_t wh=0;
        CHECK(shmem_create(P,4096,0,&wh)==0,"wedge: create");
        CHECK(shmem_map(P,wh,0x00007f0000400000ULL,0,&mapped)==0,"wedge: map"); VALID("wedge mapped");
        uint64_t sv=P->resident_pages; P->resident_pages=0;
        CHECK(shmem_process_revoke(P)==-ZEROOS_EBUSY,"D-49: guard fires AFTER unmap_page side effect");
        P->resident_pages=sv;
        int rc2=shmem_process_revoke(P);
        CHECK(rc2==-ZEROOS_EBUSY,"D-49 IMPACT: retry still EBUSY forever (PTE gone, record live) -> WEDGED");
        void *pg; 
        printf("D-49 state: pte_present=%d mapping_leaked=%d (both confirm wedge)\n",
               vmm_lookup(0x00007f0000400000ULL,&pg), nv>0);
        CHECK(vmm_lookup(0x00007f0000400000ULL,&pg)==0,"PTE already removed by failed revoke");
        printf("INFO D-49: mapping record still live in shmem (retry-wedge above is its dynamic proof)\n");
    }
    VALID("wedge validate (state consistent but stuck)");

    for(int i=0;i<fn;i++) printf("  FAIL-TYPE %s : %ld\n", fm[i], fv[i]);
    printf("audit_v16_shmem_test: checks=%ld fails=%ld -> %s\n", checks, fails, fails?"FAIL":"ALL PASSED");
    return fails?1:0;
}
