/* V23: kernel/vmm.c (page tables) deep drive on host.
 * Real vmm.c runs unmodified; write_cr3/cli are skip-emulated via SIGSEGV
 * decoding; the physical allocator is a registry over aligned_alloc pages.
 * Includes the D-68 reclaim-window probe: page_free() is hooked to walk the
 * space while the parent PDE still points at the table being freed. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <signal.h>
#include <ucontext.h>
#include "vmm.h"
#include "cpu.h"

static long fails=0, checks=0;
static const char *fm[64]; static long fv[64]; static int fn=0;
static void bfail(const char *m){ fails++; for(int i=0;i<fn;i++) if(fm[i]==m){fv[i]++;return;} if(fn<64){fm[fn]=m;fv[fn]=1;fn++;} }
#define CHECK(c,msg) do{ checks++; if(!(c)) bfail(msg); }while(0)

/* ---- privileged instruction skip (cli/sti/hlt + mov cr3) ---- */
static void fault_handler(int sig, siginfo_t *si, void *vuc){
    (void)sig;(void)si;
    ucontext_t *uc=(ucontext_t *)vuc;
    unsigned char *ip=(unsigned char *)(uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
    if(*ip==0xFA || *ip==0xFB || *ip==0xF4){                 /* cli/sti/hlt */
        uc->uc_mcontext.gregs[REG_RIP]+=1; return;
    }
    if(((*ip)&0xF8)==0x48 && ip[1]==0x0F && ip[2]==0x22){     /* mov %r64,%cr3 */
        uc->uc_mcontext.gregs[REG_RIP]+=4; return;
    }
    if(*ip==0x0F && ip[1]==0x22){                             /* mov %r32,%cr3 */
        uc->uc_mcontext.gregs[REG_RIP]+=3; return;
    }
    fprintf(stderr,"V23: HOST FAULT sig=%d rip=%p bytes=%02x %02x %02x\n",
        sig,(void*)ip,ip[0],ip[1],ip[2]);
    _exit(2);
}

/* ---- physical page registry (page_alloc == "physical" addresses) ---- */
#define REG_MAX 4096
static struct { void *ptr; uint64_t refs; int used; } reg[REG_MAX];
static int reg_n=0;
static unsigned long g_allocs=0, g_frees=0;
static int g_alloc_fail=0;

static int reg_find(void *p){ for(int i=0;i<reg_n;i++) if(reg[i].used&&reg[i].ptr==p) return i; return -1; }

void *page_alloc(void){
    if(g_alloc_fail){ g_alloc_fail=0; return 0; }
    void *p=aligned_alloc(4096,4096); if(!p) return 0;
    memset(p,0,4096);
    for(int i=0;i<REG_MAX;i++) if(!reg[i].used){ reg[i].ptr=p; reg[i].refs=1; reg[i].used=1; ++reg_n; ++g_allocs; return p; }
    free(p); return 0;
}
void *page_alloc_zero(void){ return page_alloc(); }

/* D-68 probe: called instead of a plain free while reclaiming a table */
static int g_probe_armed=0;
static struct vmm_space *g_probe_space=0;
static uint64_t g_probe_va=0;
static uint64_t g_probe_result=~0ULL;

void page_free(void *p){
    int idx=reg_find(p);
    if(g_probe_armed==2 && g_probe_space){
        /* D-68: this free is the reclaim of the (now empty) page table.
         * If the parent PDE is cleared BEFORE the free, the sibling walk
         * below must return 0; with free-then-clear it walks the table. */
        g_probe_armed=0;
        uint64_t *pt=(uint64_t *)p;
        uint64_t slot=(g_probe_va>>12)&0x1ff;
        pt[slot]=0x00000000abcde000ULL|VMM_PRESENT;
        g_probe_result=vmm_space_translate(g_probe_space,g_probe_va);
        pt[slot]=0;
    }
    if(idx>=0){
        if(reg[idx].refs>1){ --reg[idx].refs; return; }
        reg[idx].used=0; --reg_n;
    }
    ++g_frees;
    free(p);
}
int memory_page_retain(uint64_t pa){
    int idx=reg_find((void *)(uintptr_t)pa);
    if(idx<0) return -1;
    ++reg[idx].refs; return 0;
}
int memory_page_release(uint64_t pa){
    int idx=reg_find((void *)(uintptr_t)pa);
    if(idx<0 || reg[idx].refs==0) return -1;
    --reg[idx].refs;                 /* kernel release only drops the ref */
    return 0;
}
int memory_page_is_allocated(uint64_t pa){ return reg_find((void *)(uintptr_t)pa)>=0; }
int memory_is_usable_range(uint64_t pa, uint64_t len){
    if(!len) return 0;
    return reg_find((void *)(uintptr_t)pa)>=0;
}
uint64_t memory_max_physical(void){ return 512ULL*1024*1024; }   /* matches kernel */

/* ---- tlb / cpu stubs ---- */
int tlb_init(void){ return 0; }
int tlb_invalidate_page(uint64_t va){ (void)va; return 0; }
int tlb_flush_all(void){ return 0; }
uint32_t cpu_current_id(void){ return 0; }
int cpu_has(uint64_t feature){ (void)feature; return 1; }   /* NX present */

int main(void){
    setvbuf(stdout,0,_IONBF,0);
    struct sigaction sa; memset(&sa,0,sizeof sa);
    sa.sa_sigaction=fault_handler; sa.sa_flags=SA_SIGINFO|SA_NODEFER;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV,&sa,0); sigaction(SIGILL,&sa,0); sigaction(SIGBUS,&sa,0);

    /* ---- init + identity map ---- */
    CHECK(vmm_init()==0,"vmm_init");
    CHECK(vmm_root()!=0,"root physical");
    CHECK(vmm_translate(0x400000)==0x400000,"identity translate (2M huge)");
    CHECK(vmm_translate(0x603456)==0x603456,"identity translate with offset");
    CHECK(vmm_translate(0x200000000ULL)==0,"unmapped high va -> 0");

    /* ---- kernel map_page matrix ---- */
    void *pg=page_alloc();
    CHECK(pg!=0,"alloc page");
    const uint64_t VA=0x00007f0000000000ULL;          /* PML4 slot 254 */
    CHECK(vmm_map_page(VA+0x4000,(uint64_t)pg,VMM_WRITABLE)==-1,"W without NX rejected (W^X)");
    CHECK(vmm_map_page(VA,(uint64_t)pg,VMM_WRITABLE|VMM_NO_EXECUTE)==0,"map W+NX");
    CHECK(vmm_translate(VA)==(uint64_t)pg,"translate == mapped phys");
    CHECK(vmm_map_page(VA,(uint64_t)pg,VMM_WRITABLE|VMM_NO_EXECUTE)==-1,"double map rejected");
    CHECK(vmm_map_page(VA+8,(uint64_t)pg,VMM_WRITABLE|VMM_NO_EXECUTE)==-1,"unaligned va rejected");
    CHECK(vmm_map_page(VA,(uint64_t)pg+8,VMM_WRITABLE|VMM_NO_EXECUTE)==-1,"unaligned phys rejected");
    CHECK(vmm_map_page(VA,0x12345000,VMM_WRITABLE|VMM_NO_EXECUTE)==-1,"non-allocated phys rejected");
    CHECK(vmm_map_page(0x0000800000000000ULL,(uint64_t)pg,VMM_WRITABLE|VMM_NO_EXECUTE)==-1,"non-canonical va rejected");

    /* ---- protect + user-range ---- */
    CHECK(vmm_protect_page(VA,VMM_WRITABLE)==-1,"protect W without NX rejected");
    CHECK(vmm_protect_page(VA,VMM_USER|VMM_NO_EXECUTE)==0,"protect user+nx (drops W)");
    CHECK(vmm_is_user_range(VA,VMM_PAGE_SIZE,0)==1,"user readable");
    CHECK(vmm_is_user_range(VA,VMM_PAGE_SIZE,1)==0,"not user writable (W dropped)");
    CHECK(vmm_is_user_range(0x400000,VMM_PAGE_SIZE,0)==0,"identity range not user");
    CHECK(vmm_is_user_range(VA,0,0)==0,"length 0 -> false");
    CHECK(vmm_is_user_range(~0ULL-0x1000ULL,0x2000,0)==0,"overflow range -> false");

    /* ---- unmap ---- */
    CHECK(vmm_unmap_page(VA)==0,"unmap");
    CHECK(vmm_translate(VA)==0,"unmapped -> 0");
    CHECK(vmm_unmap_page(VA)==-1,"double unmap rejected");

    /* ---- map_range + rollback + overflow ---- */
    /* range mapping needs a physically CONTIGUOUS pair */
    void *blk=aligned_alloc(4096,8192);
    CHECK(blk!=0,"range block");
    void *r0=blk, *r1=(char *)blk+4096;
    for(int i=0;i<2;i++){                          /* register both halves */
        for(int j=0;j<REG_MAX;j++) if(!reg[j].used){
            reg[j].ptr=(char *)blk+i*4096; reg[j].refs=1; reg[j].used=1; ++reg_n; break;
        }
    }
    const uint64_t RVA=0x00007f0000100000ULL;
    CHECK(vmm_map_range(RVA,(uint64_t)r0,2,VMM_USER|VMM_WRITABLE|VMM_NO_EXECUTE)==0,"map_range 2");
    CHECK(vmm_translate(RVA)==(uint64_t)r0 && vmm_translate(RVA+4096)==(uint64_t)r1,"range translate");
    CHECK(vmm_is_user_range(RVA,8192,1)==1,"range user+writable");
    CHECK(vmm_unmap_range(RVA,2)==0,"unmap_range");
    CHECK(vmm_map_range(~0ULL-0x1000ULL,(uint64_t)r0,2,VMM_USER|VMM_NO_EXECUTE)==-1,"overflow range rejected");
    CHECK(vmm_map_range(RVA,(uint64_t)r0,0,VMM_USER|VMM_WRITABLE|VMM_NO_EXECUTE)==0,"count 0 noop");

    /* ---- 2M split (identity region, exercised via protect: map refuses
     * to overwrite the pre-existing identity leaf by design) ---- */
    void *sp=page_alloc();
    const uint64_t SVA=0x600000ULL;                    /* inside identity 2M page #3 */
    CHECK(vmm_protect_page(SVA,VMM_USER|VMM_NO_EXECUTE)==0,"protect splits huge page");
    CHECK(vmm_translate(SVA)==SVA,"split keeps identity phys for the page");
    CHECK(vmm_translate(SVA+0x1000)==SVA+0x1000,"split neighbour intact");
    CHECK(vmm_translate(SVA+0x1234)==SVA+0x1234,"split neighbour offset intact");
    CHECK(vmm_map_page(SVA,(uint64_t)sp,VMM_WRITABLE|VMM_NO_EXECUTE)==-1,
          "map refuses to overwrite existing (split) leaf");
    CHECK(vmm_is_user_range(SVA,VMM_PAGE_SIZE,0)==1,"split leaf promoted to user");
    CHECK(vmm_is_user_range(SVA,VMM_PAGE_SIZE,1)==0,"split leaf not writable (W dropped)");
    CHECK(vmm_unmap_page(SVA)==0,"unmap split leaf");
    CHECK(vmm_translate(SVA)==0,"split leaf gone after unmap");
    CHECK(vmm_translate(SVA+0x1000)==SVA+0x1000,"identity restored for neighbours");

    /* ---- MMIO map/unmap + table reclaim ---- */
    const uint64_t MVA=VMM_MMIO_BASE+0x200000000ULL;  /* MMIO PML4 slot */
    void *mmio_phys=page_alloc();                      /* stands in for device phys */
    CHECK(vmm_map_mmio_page(MVA,(uint64_t)mmio_phys,VMM_CACHE_DISABLE|VMM_NO_EXECUTE)==0,"mmio map");
    CHECK(vmm_map_mmio_page(MVA,(uint64_t)mmio_phys,VMM_CACHE_DISABLE)==-1,"mmio without NX rejected");
    CHECK(vmm_map_mmio_page(MVA,(uint64_t)mmio_phys,VMM_USER|VMM_CACHE_DISABLE|VMM_NO_EXECUTE)==-1,"mmio with USER rejected");
    CHECK(vmm_map_mmio_page(MVA,(uint64_t)mmio_phys,VMM_NO_EXECUTE)==-1,"mmio without CD rejected");
    CHECK(vmm_translate(MVA)==(uint64_t)mmio_phys,"mmio translate");
    CHECK(vmm_map_page(MVA,(uint64_t)mmio_phys,VMM_WRITABLE|VMM_NO_EXECUTE)==-1,"mmio leaf not OWNED -> normal map rejects? (present)");
    unsigned long frees_before=g_frees;
    CHECK(vmm_unmap_mmio_page(MVA)==0,"mmio unmap reclaims tables");
    CHECK(g_frees>frees_before,"empty pt freed");
    CHECK(vmm_translate(MVA)==0,"mmio gone");

    /* ---- D-68 probe: walk during table free (parent PDE still set) ---- */
    struct vmm_space space;
    memset(&space,0,sizeof space);
    CHECK(vmm_space_create(&space)==0,"space create");
    const uint64_t UVA=0x00007f0000000000ULL;
    void *up=page_alloc();
    CHECK(vmm_space_map_page(&space,UVA,(uint64_t)up,VMM_USER|VMM_WRITABLE|VMM_NO_EXECUTE)==0,"space map");
    CHECK(vmm_space_mapped_pages(&space)==1,"mapped_pages=1");
    CHECK(vmm_space_translate(&space,UVA)==(uint64_t)up,"space translate");
    /* arm: when the (now empty) pt page is freed, walk a sibling VA in the
     * same 2 MiB region: the parent PDE must already be cleared if fixed. */
    g_probe_space=&space; g_probe_va=UVA+0x1000; g_probe_armed=2;
    CHECK(vmm_space_unmap_page(&space,UVA)==0,"space unmap (reclaims pt)");
    /* probe result evaluated in page_free armed mode below */
    CHECK(g_probe_result==0x00000000abcde000ULL,
          "D-68: sibling walk during page_free hit the still-linked table");
    CHECK(vmm_space_translate(&space,UVA+0x1000)==0,"after reclaim: sibling unmapped (parent cleared)");
    CHECK(vmm_space_mapped_pages(&space)==0,"count back to 0");

    /* ---- space guards ---- */
    CHECK(vmm_space_map_page(&space,0x400000,(uint64_t)up,VMM_USER|VMM_WRITABLE|VMM_NO_EXECUTE)==-1,"no kernel-identity slot via space API");
    CHECK(vmm_space_map_page(&space,UVA,(uint64_t)up,VMM_WRITABLE|VMM_NO_EXECUTE)==-1,"space map requires USER");
    CHECK(vmm_space_set_page_limit(&space,1)==0,"limit 1");
    void *up2=page_alloc();
    CHECK(vmm_space_map_page(&space,UVA+0x1000,(uint64_t)up2,VMM_USER|VMM_WRITABLE|VMM_NO_EXECUTE)==0,"map within limit");
    CHECK(vmm_space_map_page(&space,UVA+0x2000,(uint64_t)up,VMM_USER|VMM_WRITABLE|VMM_NO_EXECUTE)==-1,"limit enforced");
    CHECK(vmm_space_set_page_limit(&space,0)==-1,"limit 0 rejected");
    CHECK(vmm_space_unmap_page(&space,UVA+0x1000)==0,"unmap within limit");
    /* remap UVA (the probe unmapped it) for the user/exec checks */
    CHECK(vmm_space_map_page(&space,UVA,(uint64_t)up,VMM_USER|VMM_WRITABLE|VMM_NO_EXECUTE)==0,"remap for user checks");
    /* user range + exec checks */
    CHECK(vmm_space_is_user_range(&space,UVA,4096,1)==1,"space user+writable");
    CHECK(vmm_space_is_user_range(&space,0x400000,4096,0)==0,"identity not user in space");
    CHECK(vmm_space_is_executable(&space,UVA,4096)==0,"NX leaf not executable");
    /* destroy lifecycle */
    CHECK(vmm_space_activate(&space)==0,"activate space (write_cr3 skipped)");
    CHECK(vmm_space_activate(&space)==0,"activate again (cache hit)");
    CHECK(vmm_space_destroy(&space)==-1,"destroy active space refused");
    CHECK(vmm_activate_kernel()==0,"back to kernel root");
    CHECK(vmm_space_destroy(&space)==0,"destroy inactive space");
    CHECK(vmm_space_destroy(&space)==-1,"double destroy refused");

    /* second space: destroy with a live mapping releases the page */
    struct vmm_space s2; memset(&s2,0,sizeof s2);
    CHECK(vmm_space_create(&s2)==0,"space2 create");
    void *p2=page_alloc();
    int idx2=reg_find(p2); uint64_t refs_before=(idx2>=0)?reg[idx2].refs:0;
    CHECK(vmm_space_map_page(&s2,UVA,(uint64_t)p2,VMM_USER|VMM_WRITABLE|VMM_NO_EXECUTE)==0,"s2 map");
    int idx2b=reg_find(p2); CHECK(idx2b>=0 && reg[idx2b].refs==refs_before+1,"retain on map");
    CHECK(vmm_space_destroy(&s2)==0,"destroy with mapping (releases)");
    int idx2c=reg_find(p2);
    CHECK(idx2c<0 || reg[idx2c].refs==refs_before,"release on destroy");

    /* alloc failure injection */
    struct vmm_space s3; memset(&s3,0,sizeof s3);
    CHECK(vmm_space_create(&s3)==0,"space3 create");
    void *pf=page_alloc();
    g_alloc_fail=1;
    CHECK(vmm_space_map_page(&s3,UVA,(uint64_t)pf,VMM_USER|VMM_WRITABLE|VMM_NO_EXECUTE)==-1,"map fails on table alloc");
    CHECK(vmm_space_destroy(&s3)==0,"cleanup s3");
    page_free(pf);

    printf("V23 summary: allocs=%lu frees=%lu probe=0x%llx\n",
        g_allocs,g_frees,(unsigned long long)g_probe_result);
    for(int i=0;i<fn;i++) printf("  FAIL-TYPE %s : %ld\n", fm[i], fv[i]);
    printf("audit_v23_vmm_test: checks=%ld fails=%ld -> %s\n",
        checks,fails,fails?"FAIL":"ALL PASSED");
    return fails?1:0;
}
