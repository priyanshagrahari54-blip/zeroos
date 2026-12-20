#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#include "memory.h"

#define TEST_PAGE_SIZE 4096ULL
#define TEST_MBI_ADDRESS 0x10000000ULL
#define TEST_MBI_BYTES 4096ULL
#define TEST_MMAP_TAG_TYPE 6U
#define TEST_MMAP_AVAILABLE 1U
#define TEST_MMAP_RESERVED 2U
#define TEST_TAG_END 0U

struct test_mbi_header {
    uint32_t total_size;
    uint32_t reserved;
};

struct test_mmap_tag {
    uint32_t type;
    uint32_t size;
    uint32_t entry_size;
    uint32_t entry_version;
};

struct test_mmap_entry {
    uint64_t address;
    uint64_t length;
    uint32_t type;
    uint32_t reserved;
};

struct test_end_tag {
    uint32_t type;
    uint32_t size;
};

_Static_assert(sizeof(struct test_mmap_entry)==24,
               "Multiboot2 mmap entry fixture must match the ABI");

char __kernel_start;
char __kernel_end;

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

static uint64_t align_up_8(uint64_t value) {
    return (value+7ULL)&~7ULL;
}

static uint8_t *fixture;

static int fixture_build(const struct test_mmap_entry *entries,
                         uint32_t entry_count,
                         uint32_t entry_version,
                         uint32_t trailing_payload_bytes,
                         uint32_t end_tag_size,
                         uint32_t bytes_after_end) {
    uint64_t mmap_size=sizeof(struct test_mmap_tag)+
                       (uint64_t)entry_count*sizeof(struct test_mmap_entry)+
                       trailing_payload_bytes;
    uint64_t end_offset=sizeof(struct test_mbi_header)+align_up_8(mmap_size);
    uint64_t total_size=end_offset+end_tag_size+bytes_after_end;
    if (!fixture || mmap_size>UINT32_MAX || total_size>TEST_MBI_BYTES ||
        total_size>UINT32_MAX || (total_size&7ULL)!=0)
        return -1;

    memset(fixture,0,(size_t)TEST_MBI_BYTES);
    struct test_mbi_header *info=(struct test_mbi_header *)fixture;
    info->total_size=(uint32_t)total_size;
    info->reserved=0;

    struct test_mmap_tag *mmap_tag=
        (struct test_mmap_tag *)(fixture+sizeof(*info));
    mmap_tag->type=TEST_MMAP_TAG_TYPE;
    mmap_tag->size=(uint32_t)mmap_size;
    mmap_tag->entry_size=sizeof(struct test_mmap_entry);
    mmap_tag->entry_version=entry_version;
    if (entry_count)
        memcpy((uint8_t *)mmap_tag+sizeof(*mmap_tag),entries,
               (size_t)entry_count*sizeof(*entries));

    struct test_end_tag *end_tag=(struct test_end_tag *)(fixture+end_offset);
    end_tag->type=TEST_TAG_END;
    end_tag->size=end_tag_size;
    return 0;
}

static int fail(const char *message) {
    fprintf(stderr,"multiboot_memory_map_test: FAIL: %s\n",message);
    return 1;
}

#define CHECK(condition, message) \
    do { if (!(condition)) return fail(message); } while (0)

static int test_reserved_overlap_precedence(void) {
    const struct test_mmap_entry available={
        .address=TEST_PAGE_SIZE,
        .length=16ULL*TEST_PAGE_SIZE,
        .type=TEST_MMAP_AVAILABLE,
    };
    const struct test_mmap_entry reserved={
        .address=5ULL*TEST_PAGE_SIZE+0x800ULL,
        .length=0x100ULL,
        .type=TEST_MMAP_RESERVED,
    };
    const struct test_mmap_entry orders[2][2]={
        {available,reserved},
        {reserved,available},
    };

    for (uint32_t order=0; order<2; ++order) {
        CHECK(fixture_build(orders[order],2,0,0,sizeof(struct test_end_tag),0)==0,
              "could not build overlapping mmap fixture");
        memory_init(TEST_MBI_ADDRESS);
        CHECK(memory_total_pages()==15 && memory_free_pages()==15,
              "overlapping reserved page was counted as usable");
        CHECK(!memory_is_usable_range(5ULL*TEST_PAGE_SIZE,TEST_PAGE_SIZE),
              "reserved sub-page overlap did not reserve its touched page");

        void *allocated[15];
        for (uint32_t i=0; i<15; ++i) {
            allocated[i]=page_alloc();
            CHECK(allocated[i]!=0,"valid usable frame allocation failed");
            CHECK((uint64_t)(uintptr_t)allocated[i]!=5ULL*TEST_PAGE_SIZE,
                  "page_alloc returned a frame overlapped by reserved memory");
        }
        CHECK(page_alloc()==0 && memory_free_pages()==0,
              "overlap fixture did not exhaust at its exact usable count");
        for (uint32_t i=0; i<15; ++i)
            CHECK(memory_page_release((uint64_t)(uintptr_t)allocated[i])==0,
                  "overlap fixture frame cleanup failed");
        CHECK(memory_free_pages()==15,
              "overlap fixture cleanup did not restore free-page accounting");
    }
    return 0;
}

static int test_duplicate_available_entries_are_idempotent(void) {
    const struct test_mmap_entry entries[]={
        {.address=TEST_PAGE_SIZE,.length=16ULL*TEST_PAGE_SIZE,
         .type=TEST_MMAP_AVAILABLE},
        {.address=TEST_PAGE_SIZE,.length=16ULL*TEST_PAGE_SIZE,
         .type=TEST_MMAP_AVAILABLE},
    };
    CHECK(fixture_build(entries,2,0,0,sizeof(struct test_end_tag),0)==0,
          "could not build duplicate-available fixture");
    memory_init(TEST_MBI_ADDRESS);
    CHECK(memory_total_pages()==16 && memory_free_pages()==16,
          "duplicate available entries double-counted physical pages");
    return 0;
}

static int expect_fail_closed(const struct test_mmap_entry *entries,
                              uint32_t entry_count,
                              uint32_t entry_version,
                              uint32_t trailing_payload_bytes,
                              uint32_t end_tag_size,
                              uint32_t bytes_after_end,
                              const char *message) {
    if (fixture_build(entries,entry_count,entry_version,
                      trailing_payload_bytes,end_tag_size,
                      bytes_after_end)!=0)
        return fail("could not build malformed mmap fixture");
    memory_init(TEST_MBI_ADDRESS);
    if (memory_total_pages()!=0 || memory_free_pages()!=0 || page_alloc()!=0)
        return fail(message);
    return 0;
}

static int test_reserved_fields_fail_closed(void) {
    const struct test_mmap_entry available={
        .address=TEST_PAGE_SIZE,
        .length=16ULL*TEST_PAGE_SIZE,
        .type=TEST_MMAP_AVAILABLE,
    };
    const struct test_mmap_entry nonzero_entry_reserved={
        .address=TEST_PAGE_SIZE,
        .length=16ULL*TEST_PAGE_SIZE,
        .type=TEST_MMAP_AVAILABLE,
        .reserved=1,
    };
    int failures=0;

    if (fixture_build(&available,1,0,0,sizeof(struct test_end_tag),0)!=0)
        return fail("could not build nonzero Multiboot header-reserved fixture");
    ((struct test_mbi_header *)fixture)->reserved=1;
    memory_init(TEST_MBI_ADDRESS);
    if (memory_total_pages()!=0 || memory_free_pages()!=0 || page_alloc()!=0)
        failures+=fail("nonzero Multiboot info reserved word was accepted");

    if (fixture_build(&nonzero_entry_reserved,1,0,0,
                      sizeof(struct test_end_tag),0)!=0)
        return fail("could not build nonzero mmap-entry-reserved fixture");
    memory_init(TEST_MBI_ADDRESS);
    if (memory_total_pages()!=0 || memory_free_pages()!=0 || page_alloc()!=0)
        failures+=fail("nonzero mmap entry reserved word was accepted");
    return failures;
}

static int test_malformed_metadata_fails_closed(void) {
    const struct test_mmap_entry available={

        .address=TEST_PAGE_SIZE,
        .length=16ULL*TEST_PAGE_SIZE,
        .type=TEST_MMAP_AVAILABLE,
    };
    const struct test_mmap_entry overflow_entries[]={
        available,
        {.address=2ULL*TEST_PAGE_SIZE,.length=~0ULL,
         .type=TEST_MMAP_RESERVED},
    };
    int failures=0;

    failures+=expect_fail_closed(&available,1,0,1,
                                 sizeof(struct test_end_tag),0,
                                 "partial mmap entry payload was accepted");
    failures+=expect_fail_closed(&available,1,1,0,
                                 sizeof(struct test_end_tag),0,
                                 "unsupported mmap entry version was accepted");
    failures+=expect_fail_closed(&available,1,0,0,
                                 sizeof(struct test_end_tag)-4U,4,
                                 "undersized END tag was accepted");
    failures+=expect_fail_closed(&available,1,0,0,
                                 sizeof(struct test_end_tag)+8U,0,
                                 "oversized END tag was accepted");
    failures+=expect_fail_closed(&available,1,0,0,
                                 sizeof(struct test_end_tag),8,
                                 "bytes after the END tag were accepted");
    failures+=expect_fail_closed(overflow_entries,2,0,0,
                                 sizeof(struct test_end_tag),0,
                                 "overflowing reserved mmap range was accepted");
    return failures;
}

int main(void) {
    fixture=mmap((void *)(uintptr_t)TEST_MBI_ADDRESS,TEST_MBI_BYTES,
                 PROT_READ|PROT_WRITE,
                 MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE,-1,0);
    if (fixture==MAP_FAILED) {
        perror("multiboot_memory_map_test: mmap fixture");
        return 1;
    }

    int failures=0;
    failures+=test_reserved_overlap_precedence();
    failures+=test_duplicate_available_entries_are_idempotent();
    failures+=test_reserved_fields_fail_closed();
    failures+=test_malformed_metadata_fails_closed();
    if (failures) {
        fprintf(stderr,"multiboot_memory_map_test: %d scenario(s) failed\n",
                failures);
        return 1;
    }

    puts("multiboot_memory_map_test: PASS (overlap precedence, duplicate entries, malformed-map fail-closed)");
    return 0;
}
