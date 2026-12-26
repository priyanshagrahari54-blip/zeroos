#ifndef ZEROOS_INTEL_IRONLAKE_CORE_H
#define ZEROOS_INTEL_IRONLAKE_CORE_H

#include "types.h"

/* Ironlake PGETBL_CTL size field values (PRM / i965 legacy GTT layout). */
#define IRONLAKE_PGETBL_ENABLE       (1U << 0)
#define IRONLAKE_PGETBL_SIZE_MASK    (7U << 1)
#define IRONLAKE_PGETBL_SIZE_512K    (0U << 1)
#define IRONLAKE_PGETBL_SIZE_256K    (1U << 1)
#define IRONLAKE_PGETBL_SIZE_128K    (2U << 1)
#define IRONLAKE_PGETBL_SIZE_1M      (3U << 1)
#define IRONLAKE_PGETBL_SIZE_2M      (4U << 1)
#define IRONLAKE_PGETBL_SIZE_1536K   (5U << 1)
#define IRONLAKE_GGTT_BAR_OFFSET     0x200000ULL
#define IRONLAKE_GGTT_MAX_BYTES      0x200000U
#define IRONLAKE_GTT_PTE_VALID       (1U << 0)
#define IRONLAKE_GTT_PTE_ADDR_MASK   0xfffff000U
#define IRONLAKE_GTT_PTE_ADDR_EXT    0x000000f0U

static inline uint32_t ironlake_gtt_size_bytes(uint32_t pgetbl_ctl) {
    switch (pgetbl_ctl&IRONLAKE_PGETBL_SIZE_MASK) {
    case IRONLAKE_PGETBL_SIZE_512K:  return 512U*1024U;
    case IRONLAKE_PGETBL_SIZE_256K:  return 256U*1024U;
    case IRONLAKE_PGETBL_SIZE_128K:  return 128U*1024U;
    case IRONLAKE_PGETBL_SIZE_1M:    return 1024U*1024U;
    case IRONLAKE_PGETBL_SIZE_2M:    return 2048U*1024U;
    case IRONLAKE_PGETBL_SIZE_1536K: return 1536U*1024U;
    default:                         return 0;
    }
}

/* Ironlake Gen5 uses 32-bit GGTT entries; bits 7:4 extend PA bits 35:32. */
static inline int ironlake_gtt_decode_pte(uint32_t pte, uint64_t *physical) {
    if (!physical || !(pte&IRONLAKE_GTT_PTE_VALID))
        return -1;
    *physical=(uint64_t)(pte&IRONLAKE_GTT_PTE_ADDR_MASK)|
              (((uint64_t)(pte&IRONLAKE_GTT_PTE_ADDR_EXT))<<28);
    return 0;
}

static inline int ironlake_gtt_surface_index(uint32_t surface,
                                             uint32_t table_bytes,
                                             uint32_t *index) {
    uint32_t page;
    if (!index || !table_bytes || table_bytes>IRONLAKE_GGTT_MAX_BYTES ||
        (surface&0xfffU))
        return -1;
    page=surface>>12;
    if (page>=table_bytes/sizeof(uint32_t))
        return -1;
    *index=page;
    return 0;
}

/* Resolve the page-table span used by a linear plane scanout, without reading
 * or changing any PTE. The GTT table contains one 32-bit PTE per 4 KiB. */
static inline int ironlake_gtt_surface_span(uint32_t surface, uint32_t stride,
                                            uint32_t height,
                                            uint32_t table_bytes,
                                            uint32_t *first_index,
                                            uint32_t *page_count) {
    uint64_t span_bytes,pages,first;
    if (!first_index || !page_count || !stride || !height ||
        ironlake_gtt_surface_index(surface,table_bytes,first_index)!=0)
        return -1;
    first=*first_index;
    span_bytes=(uint64_t)stride*(uint64_t)height;
    pages=(span_bytes+4095U)/4096U;
    if (!pages || pages>table_bytes/sizeof(uint32_t)-first)
        return -1;
    *page_count=(uint32_t)pages;
    return 0;
}

/* Scan a bounded linear plane mapping. Returns 0 with valid_pages counting
 * mapped entries; a hole is data, not an error. */
static inline int ironlake_gtt_scan_surface(
    const volatile uint32_t *entries, uint32_t surface, uint32_t stride,
    uint32_t height, uint32_t table_bytes, uint32_t *first_pte,
    uint64_t *first_physical, uint32_t *page_count, uint32_t *valid_pages) {
    uint32_t first_index,pages,i,valid=0;
    if (!entries || !first_pte || !first_physical || !page_count ||
        !valid_pages ||
        ironlake_gtt_surface_span(surface,stride,height,table_bytes,
                                  &first_index,&pages)!=0)
        return -1;
    *first_pte=entries[first_index];
    *first_physical=0;
    *page_count=pages;
    if (ironlake_gtt_decode_pte(*first_pte,first_physical)!=0)
        *first_physical=0;
    for (i=0;i<pages;++i) {
        uint64_t physical;
        if (ironlake_gtt_decode_pte(entries[first_index+i],&physical)==0)
            ++valid;
    }
    *valid_pages=valid;
    return 0;
}

#endif
