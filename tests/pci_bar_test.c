#include <stdint.h>
#include <stdio.h>
#include "pci_bar_math.h"

static unsigned checks;
static unsigned failures;

#define CHECK(condition) do { \
    ++checks; \
    if (!(condition)) { \
        ++failures; \
        fprintf(stderr,"FAIL %s:%d: %s\n",__FILE__,__LINE__,#condition); \
    } \
} while (0)

static void test_memory_bar_decode(void) {
    uint64_t base=0,size=0;
    int is_64=0;

    CHECK(pci_bar_decode_memory(0x80000000U,0xfffff000U,0,0,0,
                                &base,&size,&is_64)==0);
    CHECK(base==0x80000000ULL && size==0x1000ULL && is_64==0);

    CHECK(pci_bar_decode_memory(0x00080002U,0x000ff002U,0,0,0,
                                &base,&size,&is_64)==0);
    CHECK(base==0x00080000ULL && size==0x1000ULL && is_64==0);

    CHECK(pci_bar_decode_memory(0x34566004U,0xffffe004U,0x12U,0xffffffffU,1,
                                &base,&size,&is_64)==0);
    CHECK(base==0x1234566000ULL && size==0x2000ULL && is_64==1);

    base=0x11ULL; size=0x22ULL; is_64=7;
    CHECK(pci_bar_decode_memory(0x80000006U,0xfffff006U,0,0,0,
                                &base,&size,&is_64)!=0);
    CHECK(base==0x11ULL && size==0x22ULL && is_64==7);

    CHECK(pci_bar_decode_memory(0x34566004U,0xffffe004U,0x12U,0xffffffffU,0,
                                &base,&size,&is_64)!=0);
    CHECK(pci_bar_decode_memory(0x00180002U,0x000ff002U,0,0,0,
                                &base,&size,&is_64)!=0);
    CHECK(pci_bar_decode_memory(0x80000000U,0xffffd000U,0,0,0,
                                &base,&size,&is_64)!=0);
    CHECK(pci_bar_decode_memory(0x80001000U,0xffffe000U,0,0,0,
                                &base,&size,&is_64)!=0);
    CHECK(pci_bar_decode_memory(0xffffe004U,0xffffe004U,0xffffffffU,
                                0xffffffffU,1,&base,&size,&is_64)!=0);
}

int main(void) {
    const uint64_t page=4096ULL;
    const uint64_t max_address=~(uint64_t)0;
    uint64_t aligned=0,offset=0,pages=0,next=0;

    test_memory_bar_decode();

    CHECK(pci_bar_mapping_span(0xfee00003ULL,0x2000ULL,0,page,
                               &aligned,&offset,&pages)==0);
    CHECK(aligned==0xfee00000ULL && offset==3ULL && pages==3ULL);

    CHECK(pci_bar_mapping_span(0x1000ULL,0x4000ULL,0x1000ULL,page,
                               &aligned,&offset,&pages)==0);
    CHECK(aligned==0x1000ULL && offset==0 && pages==1ULL);

    CHECK(pci_bar_mapping_span(0x1003ULL,0x1000ULL,0x2000ULL,page,
                               &aligned,&offset,&pages)==0);
    CHECK(aligned==0x1000ULL && offset==3ULL && pages==2ULL);

    CHECK(pci_bar_mapping_span(0x1000ULL,0,0,page,
                               &aligned,&offset,&pages)!=0);
    CHECK(pci_bar_mapping_span(0x1000ULL,0x1000ULL,0,0,
                               &aligned,&offset,&pages)!=0);
    CHECK(pci_bar_mapping_span(0x1000ULL,0x1000ULL,0,3000ULL,
                               &aligned,&offset,&pages)!=0);
    CHECK(pci_bar_mapping_span(max_address-0xfffULL,0x1000ULL,0,page,
                               &aligned,&offset,&pages)!=0);

    aligned=0x11ULL;
    offset=0x22ULL;
    pages=0x33ULL;
    CHECK(pci_bar_mapping_span(max_address-0xfffULL,0xfffULL,0,page,
                               &aligned,&offset,&pages)!=0);
    CHECK(aligned==0x11ULL && offset==0x22ULL && pages==0x33ULL);

    CHECK(pci_bar_window_advance(0x100000ULL,0x104000ULL,3ULL,page,
                                 &next)==0);
    CHECK(next==0x104000ULL);
    CHECK(pci_bar_window_advance(0x100000ULL,0x104000ULL,4ULL,page,
                                 &next)!=0);
    CHECK(pci_bar_window_advance(0x104000ULL,0x104000ULL,1ULL,page,
                                 &next)!=0);
    CHECK(pci_bar_window_advance(0x100001ULL,0x104000ULL,1ULL,page,
                                 &next)!=0);
    CHECK(pci_bar_window_advance(0x100000ULL,0x103fffULL,1ULL,page,
                                 &next)!=0);
    CHECK(pci_bar_window_advance(0x100000ULL,0x104000ULL,0,page,
                                 &next)!=0);
    CHECK(pci_bar_window_advance(0x104000ULL,0x100000ULL,1ULL,page,
                                 &next)!=0);

    next=0;
    CHECK(pci_bar_window_advance(0x200000ULL,0x204000ULL,1ULL,page,
                                 &next)==0);
    CHECK(next==0x202000ULL);
    CHECK(pci_bar_window_advance(next,0x204000ULL,1ULL,page,
                                 &next)==0);
    CHECK(next==0x204000ULL);

    printf("pci-bar-test: %u checks, %u failures\n",checks,failures);
    return failures ? 1 : 0;
}
