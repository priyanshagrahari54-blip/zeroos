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

#endif
