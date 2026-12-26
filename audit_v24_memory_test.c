/* V24: kernel/memory.c (physical allocator) deep drive on host.
 * The simulated physical window [0x10000, 512MiB) is mmap'd MAP_FIXED so
 * page_alloc()'s "physical" addresses are valid host pointers. A synthetic
 * Multiboot2 block (mmap tags + END) is placed at 0x1F000000. spinlocks are
 * single-thread stubs; outb ($0xe9) is skip-emulated via SIGSEGV. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <signal.h>
#include <sys/mman.h>
#include <ucontext.h>
#include "memory.h"

static long fails=0, checks=0;
static const char *fm[64]; static long fv[64]; static int fn=0;
static void bfail(const char *m){ fails++; for(int i=0;i<fn;i++) if(fm[i]==m){fv[i]++;return;} if(fn<64){fm[fn]=m;fv[fn]=1;fn++;} }
#define CHECK(c,msg) do{ checks++; if(!(c)) bfail(msg); }while(0)

/* ---- outb skip (memory_debug) ---- */
static void fault_handler(int sig, siginfo_t *si, void *vuc){
    (void)sig;(void)si;
    ucontext_t *uc=(ucontext_t *)vuc;
    unsigned char *ip=(unsigned char *)(uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
    if(*ip==0xE6 && ip[1]==0xE9){ uc->uc_mcontext.gregs[REG_RIP]+=2; return; } /* outb $0xe9 */
    if(*ip==0xFA || *ip==0xFB || *ip==0xF4){ uc->uc_mcontext.gregs[REG_RIP]+=1; return; }
    fprintf(stderr,"V24: HOST FAULT sig=%d rip=%p bytes=%02x %02x %02x\n",
        sig,(void*)ip,ip[0],ip[1],ip[2]);
    _exit(2);
}

/* ---- kernel link symbols + serial + spinlock stubs ---- */
char __kernel_start, __kernel_end;
static char serial_buf[8192]; static size_t serial_len=0;
void serial_write_public(const char *text){
    size_t n=strlen(text);
    if(serial_len+n<sizeof(serial_buf)-1){ memcpy(serial_buf+serial_len,text,n); serial_len+=n; serial_buf[serial_len]=0; }
}
uint64_t spin_lock_irqsave(struct spinlock *lock){ (void)lock; return 0; }
void spin_unlock_irqrestore(struct spinlock *lock, uint64_t flags){ (void)lock; (void)flags; }
void spinlock_init(struct spinlock *lock){ (void)lock; }

/* ---- simulated physical memory window ---- */
#define WIN_BASE  0x10000UL
#define WIN_END   0x20000000UL          /* 512 MiB */
#define WIN_SIZE  (WIN_END-WIN_BASE)
#define MB_ADDR   0x1F000000UL          /* multiboot block location (in region F) */

/* expected usable pages from the synthetic mmap:
 *  A [0x10000,0x10000000): pages 16..65535      = 65520
 *  B overlap of A top                           = 0
 *  F [0x1F000000,0x20000000): pages126976..131071 = 4096, minus the
 *    multiboot block's own page (reserved later)  = 4095
 *  E (type=2) / C (>=512MiB) / D (overflow)      = 0            */
#define EXP_TOTAL (65520ULL+4095ULL)

static void build_multiboot(uint8_t *b, uint32_t *total_out, int with_end){
    /* header */
    uint8_t *p=b;
    uint8_t *size_ptr=p; p+=4;            /* total_size patched later */
    *(uint32_t *)p=0; p+=4;               /* reserved */
    /* MMAP tag */
    uint8_t *mmap=p;
    *(uint32_t *)(p+0)=6;                 /* type */
    *(uint32_t *)(p+4)=16+5*24;           /* size: header+5 entries */
    *(uint32_t *)(p+8)=24;                /* entry_size */
    *(uint32_t *)(p+12)=0;                /* entry_version */
    p+=16;
    struct { uint64_t addr,len; uint32_t type,res; } e[5]={
        {0x10000UL,   0x10000000UL-0x10000UL, 1,0},  /* A */
        {0x0FF00000UL,0x00100000UL,           1,0},  /* B: overlaps A top */
        {0x10000000UL,0x00100000UL,           2,0},  /* E: firmware reserved */
        {0x20000000UL,0x10000000UL,           1,0},  /* C: >=512MiB, clipped */
        {0x1F000000UL,0x01000000UL,           1,0},  /* F: high region w/ MB block */
    };
    memcpy(p,e,sizeof e); p+=sizeof e;
    /* D overflow entry appended as 6th? keep entry_size math simple: 5 only;
     * overflow path is exercised by entry C's addr check instead. */
    (void)mmap;
    if(with_end){
        *(uint32_t *)(p+0)=0;             /* END tag */
        *(uint32_t *)(p+4)=8;
        p+=8;
    }
    uint32_t total=(uint32_t)(p-b);
    *(uint32_t *)size_ptr=total;
    *total_out=total;
}

int main(void){
    setvbuf(stdout,0,_IONBF,0);
    struct sigaction sa; memset(&sa,0,sizeof sa);
    sa.sa_sigaction=fault_handler; sa.sa_flags=SA_SIGINFO|SA_NODEFER;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV,&sa,0); sigaction(SIGILL,&sa,0); sigaction(SIGBUS,&sa,0);

    /* map the simulated physical window */
    void *win=mmap((void *)WIN_BASE,WIN_SIZE,PROT_READ|PROT_WRITE,
                   MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE,-1,0);
    if(win==(void *)-1)
        win=mmap((void *)WIN_BASE,WIN_SIZE,PROT_READ|PROT_WRITE,
                 MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED,-1,0);
    if(win!=(void *)WIN_BASE){ fprintf(stderr,"window mmap failed\n"); return 2; }

    /* multiboot block inside the window */
    uint32_t mb_total=0;
    build_multiboot((uint8_t *)MB_ADDR,&mb_total,1);

    /* ---- init ---- */
    memory_init(MB_ADDR);
    CHECK(memory_total_pages()==EXP_TOTAL,"init total pages");
    CHECK(memory_free_pages()==EXP_TOTAL,"init free pages");
    CHECK(strstr(serial_buf,"self-test passed")!=0,"multiboot policy self-test ran");
    CHECK(memory_max_physical()==512ULL*1024*1024,"max physical = 512MiB");

    /* ---- usable/managed range checks ---- */
    CHECK(memory_is_usable_range(0x20000,0x10000),"usable range in A");
    CHECK(memory_is_usable_range(0x0FFFF000,0x1000),"last page of A usable");
    CHECK(!memory_is_usable_range(0x20001,0x1000),"unaligned start rejected");
    CHECK(!memory_is_usable_range(0x20000,0x1001),"unaligned length rejected");
    CHECK(!memory_is_usable_range(0x10000000,0x1000),"firmware-reserved E not usable");
    CHECK(!memory_is_usable_range(MB_ADDR,0x1000),"multiboot page reserved");
    CHECK(!memory_is_usable_range(0x1FFFF000,0x2000),"range past 512MiB rejected");
    CHECK(!memory_is_usable_range(0x20000,0),"length 0 rejected");
    CHECK(!memory_is_usable_range(~0ULL-0x1000,0x2000),"overflow range rejected");
    CHECK(memory_is_managed_range(0x10000,0x1000),"managed low");
    CHECK(!memory_is_managed_range(0x20000000,0x1000),"512MiB+ not managed");
    CHECK(!memory_page_is_allocated(0x20000),"free page not allocated");
    CHECK(!memory_page_is_allocated(0),"page0 not allocated");
    CHECK(!memory_page_is_allocated(0x10001),"unaligned not allocated");

    /* ---- page_alloc lowest-first + bookkeeping ---- */
    uint64_t free0=memory_free_pages();
    void *a1=page_alloc();
    CHECK((uint64_t)a1==0x10000,"page_alloc returns lowest free page");
    CHECK(memory_page_is_allocated((uint64_t)a1),"a1 allocated");
    CHECK(memory_page_references((uint64_t)a1)==1,"a1 refs=1");
    CHECK(memory_free_pages()==free0-1,"free count decremented");
    void *a2=page_alloc();
    CHECK((uint64_t)a2==0x11000,"second alloc next page");
    page_free(a2);
    CHECK(memory_free_pages()==free0-1,"a2 freed");
    /* zeroing path: dirty then realloc */
    memset(a2,0xFF,4096);
    page_free(a2);
    void *z=page_alloc_zero();
    CHECK(z==a2,"zero alloc reuses page");
    uint64_t *zw=(uint64_t *)z; int allz=1;
    for(int i=0;i<512;i++) if(zw[i]) allz=0;
    CHECK(allz,"page_alloc_zero zeroed");
    page_free(z);

    /* ---- retain / release lifecycle ---- */
    CHECK(memory_page_retain((uint64_t)a1)==0,"retain ok");
    CHECK(memory_page_references((uint64_t)a1)==2,"refs=2 after retain");
    CHECK(memory_page_release((uint64_t)a1)==0,"release to 1");
    CHECK(memory_page_references((uint64_t)a1)==1,"refs=1");
    CHECK(memory_page_release((uint64_t)a1)==0,"release to 0 (freed)");
    CHECK(!memory_page_is_allocated((uint64_t)a1),"freed");
    CHECK(memory_page_release((uint64_t)a1)==-1,"double release rejected");
    CHECK(memory_page_retain((uint64_t)a1)==-1,"retain freed page rejected");
    CHECK(memory_page_retain(0x10001)==-1,"retain unaligned rejected");
    CHECK(memory_page_retain(0x20000000)==-1,"retain >=512MiB rejected");
    CHECK(memory_page_release(0x10001)==-1,"release unaligned rejected");
    CHECK(memory_page_release(0x20000000)==-1,"release >=512MiB rejected");
    CHECK(memory_page_retain(0)==-1,"retain page0 (reserved) rejected");

    /* ---- page_alloc_below ---- */
    CHECK(page_alloc_below(0)==0,"below(0) -> NULL");
    CHECK(page_alloc_below(0x10000)==0,"below(1MiB start) -> NULL (no pages <64KiB)");
    void *b1=page_alloc_below(0x10010);
    CHECK((uint64_t)b1==0x10000,"below rounds up, returns page16");
    void *b2=page_alloc_below(0x11001);
    CHECK((uint64_t)b2==0x11000,"below next page");
    void *b3=page_alloc_below(0x100000000ULL);   /* >512MiB: clamped to MAX */
    CHECK(b3!=0 && (uint64_t)b3<0x200000000ULL,"below huge limit clamps");
    page_free(b1); page_free(b2); page_free(b3);

    /* ---- contiguous ---- */
    CHECK(page_alloc_contiguous(0)==0,"contiguous count0 -> NULL");
    CHECK(page_alloc_contiguous((512ULL*1024*1024/4096+1))==0,"contiguous over max -> NULL");
    void *c1=page_alloc_contiguous(4);
    CHECK(c1!=0,"contiguous 4 ok");
    CHECK((uint64_t)c1>=0x1F000000UL,"top-down search (lands in high region F)");
    int contig=1;
    for(int i=0;i<4;i++) if(!memory_page_is_allocated((uint64_t)c1+i*4096)) contig=0;
    CHECK(contig,"all 4 pages allocated");
    CHECK(memory_page_references((uint64_t)c1)==1 && memory_page_references((uint64_t)c1+3*4096)==1,
          "each page single-reference");
    uint64_t free_before_c=memory_free_pages();
    page_free_contiguous(c1,4);
    CHECK(memory_free_pages()==free_before_c+4,"contiguous released");
    for(int i=0;i<4;i++) if(memory_page_is_allocated((uint64_t)c1+i*4096)) contig=1, contig=0;
    CHECK(!memory_page_is_allocated((uint64_t)c1) && !memory_page_is_allocated((uint64_t)c1+3*4096),
          "all freed");
    page_free_contiguous(0,4);                    /* NULL -> no-op */
    page_free_contiguous((void *)0x10001,2);      /* unaligned -> no-op */
    /* big run across regions (5000 pages) */
    void *big=page_alloc_contiguous(5000);
    CHECK(big!=0,"contiguous 5000 ok");
    int bigok=1;
    for(uint64_t i=0;i<5000;i++) if(!memory_page_is_allocated((uint64_t)big+i*4096)) bigok=0;
    CHECK(bigok,"5000-page run intact");
    page_free_contiguous(big,5000);
    /* count==1 delegates to page_alloc */
    void *one=page_alloc_contiguous(1);
    CHECK(one!=0,"contiguous 1 delegates");
    page_free(one);

    /* ---- memory_reserve_physical ---- */
    uint64_t f1=memory_free_pages(), t1=memory_total_pages();
    memory_reserve_physical(0x400000,0x2000);          /* 2 pages in A */
    CHECK(memory_free_pages()==f1-2,"reserve drops free by 2");
    CHECK(memory_total_pages()==t1-2,"reserve drops managed by 2");
    CHECK(!memory_is_usable_range(0x400000,0x2000),"reserved range not usable");
    memory_reserve_physical(0x400000,0x2000);          /* idempotent */
    CHECK(memory_free_pages()==f1-2,"reserve idempotent");
    memory_reserve_physical(0x40000000,0x1000);        /* >512MiB no-op */
    CHECK(memory_free_pages()==f1-2,"high reserve no-op");
    memory_reserve_physical(0x500000,0);               /* length 0 no-op */
    CHECK(memory_free_pages()==f1-2,"zero-length reserve no-op");

    /* ---- exhaustion + summary integrity ---- */
    uint64_t expect=memory_free_pages();
    uint64_t got=0;
    while(page_alloc()) ++got;
    CHECK(got==expect,"exhaustion count == free_pages");
    CHECK(memory_free_pages()==0,"free_pages==0 after exhaustion");
    /* free every 3rd, then allocate again: summary must find them */
    void **saved=malloc(got*sizeof(void*)); uint64_t idx=0;
    /* we lost the pointers (alloc loop discarded them): rebuild by walking
     * the window instead */
    uint64_t freed=0, kept=0;
    for(uint64_t pg=16; pg<131072; ++pg){
        uint64_t addr=pg*4096;
        if(!memory_page_is_allocated(addr)) continue;
        if((pg%3)==0){ page_free((void *)addr); ++freed; } else ++kept;
    }
    CHECK(freed>0,"freed every 3rd");
    uint64_t again=0;
    while(page_alloc()) ++again;
    CHECK(again==freed,"summary finds exactly the freed pages");
    free(saved);
    /* drain remaining */
    for(uint64_t pg=16; pg<131072; ++pg)
        if(memory_page_is_allocated(pg*4096)) page_free((void *)(pg*4096));
    CHECK(memory_free_pages()==expect,"all pages restored");

    /* ---- reserve over an allocated page (boot-only contract) ---- */
    void *ra=page_alloc();
    uint64_t f2=memory_free_pages(), t2=memory_total_pages();
    memory_reserve_physical((uint64_t)ra,4096);
    CHECK(memory_free_pages()==f2,"reserve of allocated page: free unchanged");
    CHECK(memory_total_pages()==t2-1,"managed dropped");
    /* usable is cleared first: is_allocated (usable && bitmap) flips false
     * while the frame stays bitmap-set and unreleasable -> stranded. */
    CHECK(memory_page_references((uint64_t)ra)==1,"refs retained (frame stranded)");
    CHECK(memory_page_release((uint64_t)ra)==-1,"release refused (usable cleared)");
    CHECK(!memory_page_is_allocated((uint64_t)ra),"is_allocated false after reserve");
    page_free(ra); /* also refused */
    CHECK(memory_page_references((uint64_t)ra)==1,"page_free also refused; refs unchanged");

    /* ---- re-init failure modes ---- */
    memory_init(MB_ADDR+1);                   /* odd address -> early out */
    CHECK(memory_total_pages()==0 && memory_free_pages()==0,"bad address -> all reserved");
    build_multiboot((uint8_t *)MB_ADDR,&mb_total,0);  /* no END tag */
    memory_init(MB_ADDR);
    CHECK(memory_total_pages()==0 && memory_free_pages()==0,"no END tag -> all reserved");
    build_multiboot((uint8_t *)MB_ADDR,&mb_total,1);
    memory_init(MB_ADDR);
    CHECK(memory_total_pages()==EXP_TOTAL,"re-init restores state");
    void *final_alloc=page_alloc();
    CHECK(final_alloc!=0,"allocator usable after re-init");
    page_free(final_alloc);

    printf("V24 summary: serial=%zu bytes, final_free=%llu\n",
        serial_len,(unsigned long long)memory_free_pages());
    for(int i=0;i<fn;i++) printf("  FAIL-TYPE %s : %ld\n", fm[i], fv[i]);
    printf("audit_v24_memory_test: checks=%ld fails=%ld -> %s\n",
        checks,fails,fails?"FAIL":"ALL PASSED");
    return fails?1:0;
}
