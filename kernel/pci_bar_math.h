#ifndef ZEROOS_PCI_BAR_MATH_H
#define ZEROOS_PCI_BAR_MATH_H

#include "types.h"

/*
 * Compute the page-rounded physical span needed to map a PCI memory BAR.
 * A zero or over-sized request preserves pci_map_bar()'s whole-BAR behavior.
 * Reject malformed sizes, wrapping BAR ranges, and rounded spans that would
 * wrap the physical address space. Outputs are written only on success.
 */
static inline int pci_bar_mapping_span(uint64_t base, uint64_t size,
                                        uint64_t requested_length,
                                        uint64_t page_size,
                                        uint64_t *aligned_base_out,
                                        uint64_t *offset_out,
                                        uint64_t *page_count_out) {
    const uint64_t max_address=~(uint64_t)0;
    uint64_t length,offset,span,pages,aligned;

    if (!aligned_base_out || !offset_out || !page_count_out || !size ||
        !page_size || (page_size&(page_size-1ULL)))
        return -1;
    if (base>max_address-size)
        return -1;

    length=requested_length;
    if (!length || length>size)
        length=size;

    offset=base&(page_size-1ULL);
    if (length>max_address-offset)
        return -1;
    span=offset+length;
    pages=span/page_size+(span%page_size!=0);
    aligned=base-offset;

    if (!pages || pages>(max_address-aligned)/page_size)
        return -1;

    *aligned_base_out=aligned;
    *offset_out=offset;
    *page_count_out=pages;
    return 0;
}

/*
 * Reserve the mapped pages plus one unmapped guard page in the monotonic
 * kernel MMIO window. The limit is exclusive. Reject any reservation that
 * would consume the guard page or move the cursor outside the window.
 */
static inline int pci_bar_window_advance(uint64_t next, uint64_t limit,
                                         uint64_t pages, uint64_t page_size,
                                         uint64_t *next_out) {
    uint64_t available,reserved_pages;

    if (!next_out || !pages || !page_size ||
        (page_size&(page_size-1ULL)) || next>=limit ||
        (next&(page_size-1ULL)) || (limit&(page_size-1ULL)))
        return -1;

    available=(limit-next)/page_size;
    if (pages>=available)
        return -1;

    reserved_pages=pages+1ULL;
    *next_out=next+reserved_pages*page_size;
    return 0;
}

/*
 * Decode a probed PCI memory BAR. Type 00 is 32-bit, type 01 is the
 * below-1-MiB 20-bit form, type 10 is a 64-bit pair, and type 11 is reserved.
 * The caller must write both halves of a 64-bit BAR before reading either
 * mask. Outputs are left untouched for malformed or unsupported encodings.
 */
static inline int pci_bar_decode_memory(uint32_t original_low,
                                         uint32_t mask_low_raw,
                                         uint32_t original_high,
                                         uint32_t mask_high_raw,
                                         int has_high,
                                         uint64_t *base_out,
                                         uint64_t *size_out,
                                         int *is_64_out) {
    const uint64_t max_address=~(uint64_t)0;
    uint32_t type=(original_low>>1)&3U;
    uint64_t base,mask,size;

    if (!base_out || !size_out || !is_64_out)
        return -1;

    switch (type) {
    case 0U:
        base=(uint64_t)(original_low&0xfffffff0U);
        mask=0xffffffff00000000ULL|
             (uint64_t)(mask_low_raw&0xfffffff0U);
        break;
    case 1U:
        if (original_low&0xfff00000U)
            return -1;
        base=(uint64_t)(original_low&0x000ffff0U);
        mask=0xfffffffffff00000ULL|
             (uint64_t)(mask_low_raw&0x000ffff0U);
        break;
    case 2U:
        if (!has_high)
            return -1;
        base=((uint64_t)original_high<<32)|
             (uint64_t)(original_low&0xfffffff0U);
        mask=((uint64_t)mask_high_raw<<32)|
             (uint64_t)(mask_low_raw&0xfffffff0U);
        break;
    default:
        return -1;
    }

    size=~mask+1ULL;
    if (!size || (size&(size-1ULL)) || (base&(size-1ULL)) ||
        base>max_address-size)
        return -1;

    *base_out=base;
    *size_out=size;
    *is_64_out=(type==2U);
    return 0;
}

#endif
