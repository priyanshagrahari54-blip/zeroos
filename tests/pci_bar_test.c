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

int main(void) {
    const uint64_t page=4096ULL;
    const uint64_t max_address=~(uint64_t)0;
    uint64_t aligned=0,offset=0,pages=0,next=0;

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
