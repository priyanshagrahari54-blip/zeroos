#include <stdint.h>
#include <stdio.h>
#include "intel_ironlake_core.h"

static unsigned checks,failures;
#define CHECK(expr) do { \
    ++checks; \
    if (!(expr)) { \
        ++failures; \
        printf("FAIL %s:%d: %s\n",__FILE__,__LINE__,#expr); \
    } \
} while (0)

int main(void) {
    uint64_t physical=0;
    uint32_t index=0;
    uint32_t pages=0;
    uint32_t pte;
    uint32_t table[3]={0x00123001U,0,0x00456001U};
    uint32_t first_pte=0,valid_pages=0;
    CHECK(ironlake_gtt_size_bytes(IRONLAKE_PGETBL_SIZE_512K)==512U*1024U);
    CHECK(ironlake_gtt_size_bytes(IRONLAKE_PGETBL_SIZE_256K)==256U*1024U);
    CHECK(ironlake_gtt_size_bytes(IRONLAKE_PGETBL_SIZE_128K)==128U*1024U);
    CHECK(ironlake_gtt_size_bytes(IRONLAKE_PGETBL_SIZE_1M)==1024U*1024U);
    CHECK(ironlake_gtt_size_bytes(IRONLAKE_PGETBL_SIZE_2M)==2048U*1024U);
    CHECK(ironlake_gtt_size_bytes(IRONLAKE_PGETBL_SIZE_1536K)==1536U*1024U);
    CHECK(ironlake_gtt_size_bytes(0x0cU)==0U);

    pte=(uint32_t)(0xA12345000ULL&IRONLAKE_GTT_PTE_ADDR_MASK)|
        (uint32_t)((0xA12345000ULL>>28)&IRONLAKE_GTT_PTE_ADDR_EXT)|
        IRONLAKE_GTT_PTE_VALID;
    CHECK(ironlake_gtt_decode_pte(pte,&physical)==0);
    CHECK(physical==0xA12345000ULL);
    CHECK(ironlake_gtt_decode_pte(pte&~IRONLAKE_GTT_PTE_VALID,&physical)==-1);
    CHECK(ironlake_gtt_decode_pte(pte,0)==-1);

    CHECK(ironlake_gtt_surface_index(0x0007f000U,512U*1024U,&index)==0);
    CHECK(index==127U);
    CHECK(ironlake_gtt_surface_index(0x20000000U,512U*1024U,&index)==-1);
    CHECK(ironlake_gtt_surface_index(0x00001001U,512U*1024U,&index)==-1);
    CHECK(ironlake_gtt_surface_index(0x00001000U,0,&index)==-1);
    CHECK(ironlake_gtt_surface_index(0x00001000U,3U*1024U*1024U,&index)==-1);
    CHECK(ironlake_gtt_surface_span(0x0007f000U,4096U,1U,
                                    512U*1024U,&index,&pages)==0);
    CHECK(index==127U && pages==1U);
    CHECK(ironlake_gtt_surface_span(0x1ffff000U,8192U,1U,
                                    512U*1024U,&index,&pages)==-1);
    CHECK(ironlake_gtt_surface_span(0x00001000U,1366U*4U,768U,
                                    512U*1024U,&index,&pages)==0);
    CHECK(pages==1025U);
    CHECK(ironlake_gtt_surface_span(0x00001000U,0,768U,
                                    512U*1024U,&index,&pages)==-1);
    CHECK(ironlake_gtt_surface_span(0x00001000U,4096U,0,
                                    512U*1024U,&index,&pages)==-1);
    CHECK(ironlake_gtt_scan_surface(table,0,8192U,1U,
                                    sizeof(table),&first_pte,&physical,
                                    &pages,&valid_pages)==0);
    CHECK(first_pte==table[0] && physical==0x00123000ULL);
    CHECK(pages==2U && valid_pages==1U);
    table[1]=0x00234001U;
    CHECK(ironlake_gtt_scan_surface(table,0,8192U,1U,
                                    sizeof(table),&first_pte,&physical,
                                    &pages,&valid_pages)==0);
    CHECK(pages==2U && valid_pages==2U);
    table[0]=0;
    CHECK(ironlake_gtt_scan_surface(table,0,8192U,1U,
                                    sizeof(table),&first_pte,&physical,
                                    &pages,&valid_pages)==0);
    CHECK(first_pte==0U && physical==0U && valid_pages==1U);

    printf("checks=%u failures=%u\n",checks,failures);
    return failures ? 1 : 0;
}
