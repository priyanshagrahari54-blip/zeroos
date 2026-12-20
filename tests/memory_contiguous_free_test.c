#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <sys/mman.h>

#include "memory.h"

#define TEST_PAGE_SIZE 4096ULL
#define TEST_MBI_ADDRESS 0x10000000ULL

struct test_mmap_info {
    uint32_t total_size;
    uint32_t reserved;
    uint32_t mmap_type;
    uint32_t mmap_size;
    uint32_t entry_size;
    uint32_t entry_version;
    uint64_t available_start;
    uint64_t available_length;
    uint32_t available_type;
    uint32_t available_reserved;
    uint32_t end_type;
    uint32_t end_size;
};

char __kernel_start;
char __kernel_end;

extern void memory_host_test_set_references(uint64_t physical,
                                            uint32_t references);

void serial_write_public(const char *text) {
    (void)text;
}

void spinlock_init(struct spinlock *lock) {
    __atomic_store_n(&lock->value,0,__ATOMIC_RELEASE);
    lock->contention=0;
}

void spinlock_init_rank(struct spinlock *lock, uint32_t rank) {
    spinlock_init(lock);
    lock->rank=(uint16_t)rank;
}

uint64_t spin_lock_irqsave(struct spinlock *lock) {
    while (__atomic_exchange_n(&lock->value,1,__ATOMIC_ACQUIRE)) {}
    return 0;
}

void spin_unlock_irqrestore(struct spinlock *lock, uint64_t flags) {
    (void)flags;
    __atomic_store_n(&lock->value,0,__ATOMIC_RELEASE);
}

static int check(int condition, const char *message) {
    if (condition)
        return 1;
    fprintf(stderr,"memory_contiguous_free_test: FAIL: %s\n",message);
    return 0;
}

#define CHECK(condition, message) \
    do { if (!check((condition),(message))) return 1; } while (0)

static int run_invalid_extent_tests(uint64_t managed_limit) {
    void *low=page_alloc();
    if (!check((uint64_t)(uintptr_t)low==TEST_PAGE_SIZE,
               "lowest usable managed frame was not selected"))
        return 0;
    uint64_t physical=(uint64_t)(uintptr_t)low;
    uint64_t free_before=memory_free_pages();

    page_free_contiguous((void *)0,1);
    page_free_contiguous(low,0);
    page_free_contiguous((void *)(uintptr_t)(physical+1ULL),1);
    page_free_contiguous(low,managed_limit/TEST_PAGE_SIZE+1ULL);
    page_free_contiguous(low,~0ULL/TEST_PAGE_SIZE+1ULL);
    page_free_contiguous((void *)(uintptr_t)(~0ULL&~(TEST_PAGE_SIZE-1ULL)),2);
    page_free_contiguous((void *)(uintptr_t)(managed_limit-TEST_PAGE_SIZE),2);

    if (!check(memory_free_pages()==free_before &&
               memory_page_is_allocated(physical) &&
               memory_page_references(physical)==1,
               "malformed range changed the lowest allocated frame"))
        return 0;
    page_free_contiguous(low,1);
    if (!check(memory_page_references(physical)==0 &&
               !memory_page_is_allocated(physical),
               "valid one-page contiguous release did not free its frame"))
        return 0;
    return 1;
}

static int run_high_end_tests(uint64_t managed_limit) {
    void *high=page_alloc_contiguous(2);
    if (!check((uint64_t)(uintptr_t)high==managed_limit-2ULL*TEST_PAGE_SIZE,
               "contiguous allocation did not reach the highest managed pages"))
        return 0;
    uint64_t base=(uint64_t)(uintptr_t)high;
    uint64_t free_before=memory_free_pages();

    /* The first frame is valid and allocated, but this extent crosses the
     * end-exclusive managed ceiling. Reject the whole range without freeing
     * its valid prefix. */
    page_free_contiguous((void *)(uintptr_t)(base+TEST_PAGE_SIZE),2);
    if (!check(memory_free_pages()==free_before &&
               memory_page_is_allocated(base) &&
               memory_page_is_allocated(base+TEST_PAGE_SIZE) &&
               memory_page_references(base)==1 &&
               memory_page_references(base+TEST_PAGE_SIZE)==1,
               "past-ceiling range changed a valid high frame"))
        return 0;

    page_free_contiguous(high,2);
    if (!check(memory_free_pages()==free_before+2ULL &&
               !memory_page_is_allocated(base) &&
               !memory_page_is_allocated(base+TEST_PAGE_SIZE) &&
               memory_page_references(base)==0 &&
               memory_page_references(base+TEST_PAGE_SIZE)==0,
               "valid highest-page extent did not release exactly two frames"))
        return 0;
    return 1;
}

static int run_unallocated_hole_test(void) {
    uint64_t baseline=memory_free_pages();
    void *run=page_alloc_contiguous(3);
    if (!check(run && memory_free_pages()==baseline-3ULL,
               "could not allocate a three-page run for the hole test"))
        return 0;
    uint64_t base=(uint64_t)(uintptr_t)run;
    uint64_t middle=base+TEST_PAGE_SIZE;

    if (!check(memory_page_release(middle)==0 &&
               memory_free_pages()==baseline-2ULL,
               "could not create an unallocated middle-page hole"))
        return 0;
    uint64_t rejected_free=memory_free_pages();
    page_free_contiguous(run,3);
    if (!check(memory_free_pages()==rejected_free &&
               memory_page_is_allocated(base) &&
               !memory_page_is_allocated(middle) &&
               memory_page_is_allocated(base+2ULL*TEST_PAGE_SIZE) &&
               memory_page_references(base)==1 &&
               memory_page_references(middle)==0 &&
               memory_page_references(base+2ULL*TEST_PAGE_SIZE)==1,
               "unallocated middle page allowed a partial prefix release"))
        return 0;

    if (!check(memory_page_release(base)==0 &&
               memory_page_release(base+2ULL*TEST_PAGE_SIZE)==0 &&
               memory_free_pages()==baseline,
               "hole-test frames did not clean up to the original count"))
        return 0;
    return 1;
}

static int run_invalid_reference_test(void) {
    uint64_t baseline=memory_free_pages();
    void *run=page_alloc_contiguous(3);
    if (!check(run && memory_free_pages()==baseline-3ULL,
               "could not allocate a three-page run for refcount test"))
        return 0;
    uint64_t base=(uint64_t)(uintptr_t)run;
    uint64_t middle=base+TEST_PAGE_SIZE;

    memory_host_test_set_references(middle,0);
    uint64_t rejected_free=memory_free_pages();
    page_free_contiguous(run,3);
    if (!check(memory_free_pages()==rejected_free &&
               memory_page_is_allocated(base) &&
               memory_page_is_allocated(middle) &&
               memory_page_is_allocated(base+2ULL*TEST_PAGE_SIZE) &&
               memory_page_references(base)==1 &&
               memory_page_references(middle)==0 &&
               memory_page_references(base+2ULL*TEST_PAGE_SIZE)==1,
               "zero-reference allocated frame allowed a partial release"))
        return 0;

    memory_host_test_set_references(middle,1);
    page_free_contiguous(run,3);
    if (!check(memory_free_pages()==baseline &&
               !memory_page_is_allocated(base) &&
               !memory_page_is_allocated(middle) &&
               !memory_page_is_allocated(base+2ULL*TEST_PAGE_SIZE),
               "restored three-page extent did not release atomically"))
        return 0;
    return 1;
}

static int run_shared_reference_test(void) {
    uint64_t baseline=memory_free_pages();
    void *run=page_alloc_contiguous(3);
    if (!check(run && memory_free_pages()==baseline-3ULL,
               "could not allocate a three-page shared-reference run"))
        return 0;
    uint64_t base=(uint64_t)(uintptr_t)run;
    uint64_t middle=base+TEST_PAGE_SIZE;
    if (!check(memory_page_retain(middle)==0 &&
               memory_page_references(middle)==2,
               "could not acquire the middle-page shared reference"))
        return 0;

    page_free_contiguous(run,3);
    if (!check(memory_free_pages()==baseline-1ULL &&
               !memory_page_is_allocated(base) &&
               memory_page_is_allocated(middle) &&
               !memory_page_is_allocated(base+2ULL*TEST_PAGE_SIZE) &&
               memory_page_references(middle)==1,
               "contiguous release did not drop exactly one ref per frame"))
        return 0;
    if (!check(memory_page_release(middle)==0 &&
               memory_free_pages()==baseline &&
               memory_page_references(middle)==0,
               "shared middle frame did not free after its final release"))
        return 0;
    return 1;
}

int main(void) {
    void *mbi=mmap((void *)(uintptr_t)TEST_MBI_ADDRESS,TEST_PAGE_SIZE,
                   PROT_READ|PROT_WRITE,
                   MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE,-1,0);
    if (mbi==MAP_FAILED) {
        perror("memory_contiguous_free_test: mmap Multiboot fixture");
        return 1;
    }
    if (!check((uint64_t)(uintptr_t)mbi==TEST_MBI_ADDRESS,
               "Multiboot fixture was not mapped at its synthetic physical address"))
        return 1;

    struct test_mmap_info *info=(struct test_mmap_info *)mbi;
    info->total_size=sizeof(*info);
    info->reserved=0;
    info->mmap_type=6;
    info->mmap_size=40;
    info->entry_size=24;
    info->entry_version=0;
    info->available_start=0;
    info->available_length=512ULL*1024ULL*1024ULL;
    info->available_type=1;
    info->available_reserved=0;
    info->end_type=0;
    info->end_size=8;

    memory_init((uint64_t)(uintptr_t)mbi);
    uint64_t limit=memory_max_physical();
    if (!check(memory_total_pages()!=0 && memory_free_pages()>0,
               "synthetic Multiboot map did not initialize allocator"))
        return 1;

    if (!run_invalid_extent_tests(limit) ||
        !run_high_end_tests(limit) ||
        !run_unallocated_hole_test() ||
        !run_invalid_reference_test() ||
        !run_shared_reference_test())
        return 1;

    fprintf(stdout,"memory_contiguous_free_test: PASS\n");
    return 0;
}
