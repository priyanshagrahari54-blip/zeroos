#include "vmm.h"
#include "memory.h"
#include "tlb.h"
#include "cpu.h"

#define ENTRY_COUNT 512ULL
#define PAGE_MASK 0x000ffffffffff000ULL
#define HUGE_PAGE_2M 0x080ULL
#define HUGE_PAGE_SIZE 0x200000ULL
#define PHYS_MASK 0x000ffffffffff000ULL

#define VMM_LEAF_FLAGS 0x00000000000001ffULL
/* Software-only ownership marker; bit 9 is ignored by x86 page walkers. */
#define VMM_INTERNAL_OWNED 0x0000000000000200ULL

static uint64_t *root_table;
static uint64_t root_physical;
static uint64_t active_root_physical[ZEROOS_MAX_CPUS];

static int root_active_on_any_cpu(uint64_t root) {
    for (uint32_t cpu=0; cpu<ZEROOS_MAX_CPUS; ++cpu)
        if (__atomic_load_n(&active_root_physical[cpu],__ATOMIC_ACQUIRE)==root)
            return 1;
    return 0;
}

static int root_mappings_visible_on_any_cpu(uint64_t root) {
    /* Kernel-root PML4[0] and the MMIO slot are shared by every process root,
     * so mutations through root_table may be visible even when no CPU loads
     * root_physical itself. User-space roots are private and need the exact
     * active-root test. */
    return root==root_physical || root_active_on_any_cpu(root);
}

static int mapping_flags_valid(uint64_t flags) {
    /* ZEROOS enforces W^X for all explicit leaf mappings. */
    if ((flags & VMM_WRITABLE) && !(flags & VMM_NO_EXECUTE))
        return 0;
    return (flags & ~(VMM_USER | VMM_WRITABLE | VMM_WRITE_THROUGH |
                      VMM_CACHE_DISABLE | VMM_NO_EXECUTE))==0;
}

static uint64_t hardware_leaf_flags(uint64_t flags) {
    /* NO_EXECUTE is a software contract when NX is unavailable; never place
     * EFER.NXE's page-table bit in hardware page tables unless CPUID proved
     * that the CPU implements it. */
    if (!cpu_has(ZEROOS_CPU_FEATURE_NX))
        flags &= ~VMM_NO_EXECUTE;
    return flags & (VMM_LEAF_FLAGS | VMM_NO_EXECUTE);
}

static int physical_page_valid(uint64_t physical_address) {
    return memory_is_usable_range(physical_address,VMM_PAGE_SIZE) &&
           memory_page_is_allocated(physical_address);
}

static inline void write_cr3(uint64_t value) {
    __asm__ volatile ("mov %0, %%cr3" : : "r"(value) : "memory");
}

static inline void invalidate_page(uint64_t address) {
    if (tlb_invalidate_page(address)!=0)
        for (;;) __asm__ volatile ("cli; hlt");
}

static void release_owned_leaf_after_invalidation(uint64_t leaf) {
    if ((leaf&VMM_INTERNAL_OWNED) &&
        memory_page_release(leaf&PHYS_MASK)!=0)
        for (;;) __asm__ volatile ("cli; hlt");
}

static void zero_page(uint64_t *page) {
    for (uint64_t i = 0; i < ENTRY_COUNT; ++i)
        page[i] = 0;
}

static int page_table_empty(const uint64_t *table) {
    for (uint64_t i=0; i<ENTRY_COUNT; ++i)
        if (table[i] & VMM_PRESENT)
            return 0;
    return 1;
}

static uint64_t *table_from_entry(uint64_t entry) {
    return (uint64_t *)(entry & PAGE_MASK);
}

static int canonical_address(uint64_t address) {
    uint64_t sign = (address >> 47) & 1ULL;
    uint64_t upper = address >> 48;
    return sign ? upper == 0xffffULL : upper == 0;
}

static uint64_t *ensure_table(uint64_t *parent,
                              uint64_t index,
                              uint64_t flags) {
    uint64_t entry = parent[index];

    if (entry & VMM_PRESENT) {
        if (entry & HUGE_PAGE_2M)
            return (uint64_t *)0;
        return table_from_entry(entry);
    }

    void *page = page_alloc();
    if (!page)
        return (uint64_t *)0;

    zero_page((uint64_t *)page);
    parent[index] = ((uint64_t)page & PAGE_MASK) |
                    VMM_PRESENT | VMM_WRITABLE |
                    (flags & VMM_USER);
    return (uint64_t *)page;
}

/*
 * Convert one 2 MiB PDE into a 4 KiB PT.  This keeps huge mappings as the
 * default and pays the extra 4 KiB table only when fine-grained mapping is
 * actually required.
 */
static int split_2m(uint64_t *pd, uint64_t index, uint64_t owner_root) {
    uint64_t old = pd[index];
    if (!(old & VMM_PRESENT) || !(old & HUGE_PAGE_2M))
        return 0;

    void *page = page_alloc();
    if (!page)
        return -1;

    uint64_t *pt = (uint64_t *)page;
    uint64_t base = old & 0x000ffffffe00000ULL;
    uint64_t flags = hardware_leaf_flags(old &
                            (VMM_PRESENT | VMM_WRITABLE | VMM_USER |
                             VMM_WRITE_THROUGH | VMM_CACHE_DISABLE |
                             0x100ULL | VMM_NO_EXECUTE));

    zero_page(pt);

    for (uint64_t i = 0; i < ENTRY_COUNT; ++i)
        pt[i] = (base + i * VMM_PAGE_SIZE) | flags;

    /*
     * The old entry is no longer a huge mapping.  Clear it before installing
     * the PT so no CPU can retain a stale translation for the old page size.
     */
    pd[index] = 0;
    if (root_mappings_visible_on_any_cpu(owner_root)) {
        if (tlb_flush_all()!=0)
            for (;;) __asm__ volatile ("cli; hlt");
    }
    pd[index] = ((uint64_t)pt & PAGE_MASK) |
                VMM_PRESENT | VMM_WRITABLE |
                (old & VMM_USER);
    if (root_mappings_visible_on_any_cpu(owner_root)) {
        if (tlb_flush_all()!=0)
            for (;;) __asm__ volatile ("cli; hlt");
    }

    return 0;
}

int vmm_init(void) {
    if (tlb_init()!=0)
        return -1;
    void *root = page_alloc();
    if (!root)
        return -1;

    root_table = (uint64_t *)root;
    root_physical = (uint64_t)root;
    zero_page(root_table);

    uint64_t *pdpt = ensure_table(root_table, 0, 0);
    if (!pdpt)
        return -1;

    uint64_t *pd = ensure_table(pdpt, 0, 0);
    if (!pd)
        return -1;

    /*
     * Keep a compact identity/direct map for the complete physical range
     * currently managed by the physical allocator.  512 MiB needs only one
     * 4 KiB page directory (256 x 2 MiB entries).
     *
     * The first 2 MiB contains the executable kernel/bootstrap area.
     * Remaining RAM is writable and non-executable.
     */
    uint64_t tracked = memory_max_physical();
    uint64_t entries = tracked / HUGE_PAGE_SIZE;
    if (entries > ENTRY_COUNT)
        entries = ENTRY_COUNT;

    for (uint64_t i = 0; i < entries; ++i) {
        uint64_t flags = VMM_PRESENT | VMM_WRITABLE | HUGE_PAGE_2M;
        if (i != 0)
            flags |= hardware_leaf_flags(VMM_NO_EXECUTE);
        pd[i] = i * HUGE_PAGE_SIZE | flags;
    }

    write_cr3(root_physical);
    for (uint32_t cpu=0; cpu<ZEROOS_MAX_CPUS; ++cpu)
        __atomic_store_n(&active_root_physical[cpu],root_physical,
                         __ATOMIC_RELEASE);
    return 0;
}

/* Unlink and free the table at parent[index] when it is present, not a
 * huge entry, and completely empty (audit D-17). Used to unwind page
 * tables a failing vmm_map_page call just created, instead of leaking
 * one physical page per failed map. */
static void vmm_prune_empty_table(uint64_t *parent, uint64_t index) {
    uint64_t entry=parent[index];
    uint64_t *table;
    if (!(entry&VMM_PRESENT) || (entry&HUGE_PAGE_2M))
        return;
    table=table_from_entry(entry);
    for (uint32_t i=0; i<512U; ++i)
        if (table[i]!=0)
            return;
    parent[index]=0;
    page_free(table);
}

int vmm_map_page(uint64_t virtual_address,
                 uint64_t physical_address,
                 uint64_t flags) {
    if (!root_table || !canonical_address(virtual_address))
        return -1;
    if ((virtual_address & (VMM_PAGE_SIZE - 1)) != 0)
        return -1;
    if ((physical_address & (VMM_PAGE_SIZE - 1)) != 0 ||
        !physical_page_valid(physical_address) ||
        !mapping_flags_valid(flags))
        return -1;

    uint64_t pml4_index = (virtual_address >> 39) & 0x1ff;
    uint64_t pdpt_index = (virtual_address >> 30) & 0x1ff;
    uint64_t pd_index = (virtual_address >> 21) & 0x1ff;
    uint64_t pt_index = (virtual_address >> 12) & 0x1ff;

    /* Remember which levels this call creates so late failures can
     * unwind them (audit D-17); pre-existing tables are never pruned
     * (and an emptiness check in the prune guards every level). */
    int pdpt_created=!(root_table[pml4_index]&VMM_PRESENT);
    uint64_t *pdpt = ensure_table(root_table, pml4_index, flags);
    if (!pdpt)
        return -1;

    int pd_created=!(pdpt[pdpt_index]&VMM_PRESENT);
    uint64_t *pd = ensure_table(pdpt, pdpt_index, flags);
    if (!pd) {
        if (pdpt_created)
            vmm_prune_empty_table(root_table,pml4_index);
        return -1;
    }

    if (pd[pd_index] & HUGE_PAGE_2M) {
        if (split_2m(pd, pd_index, root_physical) != 0)
            return -1;
    }

    int pt_created=!(pd[pd_index]&VMM_PRESENT);
    uint64_t *pt = ensure_table(pd, pd_index, flags);
    if (!pt) {
        if (pd_created)
            vmm_prune_empty_table(pdpt,pdpt_index);
        if (pdpt_created)
            vmm_prune_empty_table(root_table,pml4_index);
        return -1;
    }

    if (pt[pt_index] & VMM_PRESENT)
        return -1;
    if (memory_page_retain(physical_address)!=0) {
        if (pt_created)
            vmm_prune_empty_table(pd,pd_index);
        if (pd_created)
            vmm_prune_empty_table(pdpt,pdpt_index);
        if (pdpt_created)
            vmm_prune_empty_table(root_table,pml4_index);
        return -1;
    }

    pt[pt_index] = (physical_address & PHYS_MASK) |
                   VMM_PRESENT | VMM_INTERNAL_OWNED |
                   hardware_leaf_flags(flags);

    if (root_mappings_visible_on_any_cpu(root_physical))
        invalidate_page(virtual_address);
    return 0;
}

int vmm_unmap_page(uint64_t virtual_address) {
    if (!root_table || !canonical_address(virtual_address))
        return -1;
    if ((virtual_address & (VMM_PAGE_SIZE - 1)) != 0)
        return -1;

    uint64_t pml4_index = (virtual_address >> 39) & 0x1ff;
    uint64_t pdpt_index = (virtual_address >> 30) & 0x1ff;
    uint64_t pd_index = (virtual_address >> 21) & 0x1ff;
    uint64_t pt_index = (virtual_address >> 12) & 0x1ff;

    uint64_t e1 = root_table[pml4_index];
    if (!(e1 & VMM_PRESENT) || (e1 & HUGE_PAGE_2M))
        return -1;

    uint64_t *pdpt = table_from_entry(e1);
    uint64_t e2 = pdpt[pdpt_index];
    if (!(e2 & VMM_PRESENT) || (e2 & HUGE_PAGE_2M))
        return -1;

    uint64_t *pd = table_from_entry(e2);
    if (pd[pd_index] & HUGE_PAGE_2M) {
        if (split_2m(pd, pd_index, root_physical) != 0)
            return -1;
    }

    uint64_t e3 = pd[pd_index];
    if (!(e3 & VMM_PRESENT))
        return -1;

    uint64_t *pt = table_from_entry(e3);
    uint64_t old_leaf=pt[pt_index];
    if (!(old_leaf & VMM_PRESENT))
        return -1;

    pt[pt_index] = 0;
    if (root_mappings_visible_on_any_cpu(root_physical))
        invalidate_page(virtual_address);
    release_owned_leaf_after_invalidation(old_leaf);
    return 0;
}

uint64_t vmm_translate(uint64_t virtual_address) {
    if (!root_table || !canonical_address(virtual_address))
        return 0;

    uint64_t pml4_index = (virtual_address >> 39) & 0x1ff;
    uint64_t pdpt_index = (virtual_address >> 30) & 0x1ff;
    uint64_t pd_index = (virtual_address >> 21) & 0x1ff;
    uint64_t pt_index = (virtual_address >> 12) & 0x1ff;

    uint64_t e1 = root_table[pml4_index];
    if (!(e1 & VMM_PRESENT))
        return 0;

    uint64_t *pdpt = table_from_entry(e1);
    uint64_t e2 = pdpt[pdpt_index];
    if (!(e2 & VMM_PRESENT))
        return 0;

    uint64_t *pd = table_from_entry(e2);
    uint64_t e3 = pd[pd_index];
    if (!(e3 & VMM_PRESENT))
        return 0;

    if (e3 & HUGE_PAGE_2M)
        return (e3 & 0x000ffffffe00000ULL) |
               (virtual_address & 0x1fffffULL);

    uint64_t *pt = table_from_entry(e3);
    uint64_t e4 = pt[pt_index];
    if (!(e4 & VMM_PRESENT))
        return 0;

    return (e4 & PHYS_MASK) | (virtual_address & 0xfffULL);
}

uint64_t vmm_root(void) {
    return root_physical;
}


int vmm_map_range(uint64_t virtual_address, uint64_t physical_address,
                   uint64_t page_count, uint64_t flags) {
    if (page_count==0)
        return 0;
    if (page_count > (~0ULL/VMM_PAGE_SIZE) ||
        virtual_address > ~0ULL-(page_count-1ULL)*VMM_PAGE_SIZE ||
        physical_address > ~0ULL-(page_count-1ULL)*VMM_PAGE_SIZE ||
        !mapping_flags_valid(flags))
        return -1;

    for (uint64_t i=0; i<page_count; ++i) {
        if (vmm_map_page(virtual_address+i*VMM_PAGE_SIZE,
                         physical_address+i*VMM_PAGE_SIZE,flags)!=0) {
            while (i>0) {
                --i;
                (void)vmm_unmap_page(virtual_address+i*VMM_PAGE_SIZE);
            }
            return -1;
        }
    }
    return 0;
}

/* Unmaps page-by-page with NO rollback (audit D-10): on failure the
 * already-unmapped prefix stays unmapped and the caller sees -1.
 * Callers needing atomicity must preflight the whole range first
 * (elf_unload_image revalidates frames before unmapping); the direct
 * caller today is a 2-page probe range that checks the return. */
int vmm_unmap_range(uint64_t virtual_address, uint64_t page_count) {
    if (page_count==0)
        return 0;
    if (page_count > (~0ULL/VMM_PAGE_SIZE) ||
        virtual_address > ~0ULL-(page_count-1ULL)*VMM_PAGE_SIZE)
        return -1;
    for (uint64_t i=0; i<page_count; ++i) {
        if (vmm_unmap_page(virtual_address+i*VMM_PAGE_SIZE)!=0)
            return -1;
    }
    return 0;
}

int vmm_protect_page(uint64_t virtual_address, uint64_t flags) {
    if (!root_table || !canonical_address(virtual_address) ||
        (virtual_address & (VMM_PAGE_SIZE - 1)) != 0 ||
        !mapping_flags_valid(flags))
        return -1;

    uint64_t pml4_index = (virtual_address >> 39) & 0x1ff;
    uint64_t pdpt_index = (virtual_address >> 30) & 0x1ff;
    uint64_t pd_index = (virtual_address >> 21) & 0x1ff;
    uint64_t pt_index = (virtual_address >> 12) & 0x1ff;

    uint64_t e1 = root_table[pml4_index];
    if (!(e1 & VMM_PRESENT)) return -1;
    uint64_t *pdpt = table_from_entry(e1);

    /*
     * x86-64 user accessibility is hierarchical: a leaf U/S bit is not
     * sufficient when any ancestor entry remains supervisor-only.  A page
     * protected as user therefore has to promote every paging level that
     * contains it.  This is safe here because the explicit user-space test
     * address lives in the dedicated user PML4 slot; kernel mappings remain
     * supervisor-only.
     */
    if (flags & VMM_USER)
        e1 |= VMM_USER;
    root_table[pml4_index] = e1;

    uint64_t e2 = pdpt[pdpt_index];
    if (!(e2 & VMM_PRESENT)) return -1;
    uint64_t *pd = table_from_entry(e2);

    if (flags & VMM_USER)
        e2 |= VMM_USER;
    pdpt[pdpt_index] = e2;

    if (pd[pd_index] & HUGE_PAGE_2M) {
        if (split_2m(pd, pd_index, root_physical) != 0) return -1;
    }

    uint64_t e3 = pd[pd_index];
    if (!(e3 & VMM_PRESENT)) return -1;
    if (flags & VMM_USER) {
        e3 |= VMM_USER;
        pd[pd_index] = e3;
    }
    if (!(e3 & VMM_PRESENT)) return -1;
    uint64_t *pt = table_from_entry(e3);
    if (!(pt[pt_index] & VMM_PRESENT)) return -1;

    pt[pt_index] = (pt[pt_index] & (PHYS_MASK | VMM_INTERNAL_OWNED)) |
                   VMM_PRESENT |
                   hardware_leaf_flags(flags);
    if (root_mappings_visible_on_any_cpu(root_physical))
        invalidate_page(virtual_address);
    return 0;
}

int vmm_map_mmio_page(uint64_t virtual_address, uint64_t physical_address,
                      uint64_t flags) {
    if (!root_table || !canonical_address(virtual_address) ||
        (virtual_address & (VMM_PAGE_SIZE-1ULL)) ||
        (physical_address & (VMM_PAGE_SIZE-1ULL)) ||
        (physical_address & ~PHYS_MASK) ||
        (flags & VMM_USER) || !(flags & VMM_CACHE_DISABLE) ||
        !(flags & VMM_NO_EXECUTE) || !mapping_flags_valid(flags))
        return -1;

    uint64_t pml4_index=(virtual_address>>39)&0x1ffULL;
    uint64_t pdpt_index=(virtual_address>>30)&0x1ffULL;
    uint64_t pd_index=(virtual_address>>21)&0x1ffULL;
    uint64_t pt_index=(virtual_address>>12)&0x1ffULL;
    uint64_t *pdpt=ensure_table(root_table,pml4_index,0);
    if (!pdpt) return -1;
    uint64_t *pd=ensure_table(pdpt,pdpt_index,0);
    if (!pd || (pd[pd_index]&HUGE_PAGE_2M)) return -1;
    uint64_t *pt=ensure_table(pd,pd_index,0);
    if (!pt || (pt[pt_index]&VMM_PRESENT)) return -1;

    pt[pt_index]=(physical_address&PHYS_MASK)|VMM_PRESENT|
                 hardware_leaf_flags(flags);
    if (root_mappings_visible_on_any_cpu(root_physical))
        invalidate_page(virtual_address);
    return 0;
}

int vmm_unmap_mmio_page(uint64_t virtual_address) {
    if (!root_table || !canonical_address(virtual_address) ||
        (virtual_address & (VMM_PAGE_SIZE-1ULL)))
        return -1;

    uint64_t pml4_index=(virtual_address>>39)&0x1ffULL;
    uint64_t pdpt_index=(virtual_address>>30)&0x1ffULL;
    uint64_t pd_index=(virtual_address>>21)&0x1ffULL;
    uint64_t pt_index=(virtual_address>>12)&0x1ffULL;
    uint64_t e1=root_table[pml4_index];
    if (!(e1&VMM_PRESENT) || (e1&HUGE_PAGE_2M)) return -1;
    uint64_t *pdpt=table_from_entry(e1);
    uint64_t e2=pdpt[pdpt_index];
    if (!(e2&VMM_PRESENT) || (e2&HUGE_PAGE_2M)) return -1;
    uint64_t *pd=table_from_entry(e2);
    uint64_t e3=pd[pd_index];
    if (!(e3&VMM_PRESENT) || (e3&HUGE_PAGE_2M)) return -1;
    uint64_t *pt=table_from_entry(e3);
    uint64_t old=pt[pt_index];
    if (!(old&VMM_PRESENT) || (old&VMM_INTERNAL_OWNED)) return -1;
    pt[pt_index]=0;

    int active=root_mappings_visible_on_any_cpu(root_physical);
    if (active)
        invalidate_page(virtual_address);

    uint64_t *free_pt=0;
    uint64_t *free_pd=0;
    uint64_t *free_pdpt=0;
    if (page_table_empty(pt)) {
        pd[pd_index]=0;
        free_pt=pt;
        if (page_table_empty(pd)) {
            pdpt[pdpt_index]=0;
            free_pd=pd;
            if (page_table_empty(pdpt)) {
                root_table[pml4_index]=0;
                free_pdpt=pdpt;
            }
        }
    }
    /* Parent entries are withdrawn before the full acknowledgement. Do not
     * return any paging-structure page to the allocator until every active
     * CPU has discarded translations/walk state for the old hierarchy. */
    if (active) {
        if (tlb_flush_all()!=0)
            for (;;) __asm__ volatile ("cli; hlt");
    }
    if (free_pt) page_free(free_pt);
    if (free_pd) page_free(free_pd);
    if (free_pdpt) page_free(free_pdpt);
    return 0;
}

int vmm_is_user_range(uint64_t virtual_address, uint64_t length, uint64_t write) {
    if (!root_table || length == 0 || !canonical_address(virtual_address))
        return 0;
    if (virtual_address + length < virtual_address)
        return 0;

    uint64_t end = virtual_address + length - 1;
    if (!canonical_address(end))
        return 0;

    uint64_t cursor = virtual_address & ~(VMM_PAGE_SIZE - 1ULL);
    uint64_t last = end & ~(VMM_PAGE_SIZE - 1ULL);

    for (;;) {
        uint64_t pml4_index = (cursor >> 39) & 0x1ff;
        uint64_t pdpt_index = (cursor >> 30) & 0x1ff;
        uint64_t pd_index = (cursor >> 21) & 0x1ff;
        uint64_t pt_index = (cursor >> 12) & 0x1ff;

        uint64_t e1 = root_table[pml4_index];
        if (!(e1 & VMM_PRESENT) || !(e1 & VMM_USER)) return 0;
        uint64_t *pdpt = table_from_entry(e1);
        uint64_t e2 = pdpt[pdpt_index];
        if (!(e2 & VMM_PRESENT) || !(e2 & VMM_USER)) return 0;
        uint64_t *pd = table_from_entry(e2);
        uint64_t e3 = pd[pd_index];
        if (!(e3 & VMM_PRESENT) || !(e3 & VMM_USER)) return 0;

        if (e3 & HUGE_PAGE_2M) {
            if (write && !(e3 & VMM_WRITABLE)) return 0;
        } else {
            uint64_t *pt = table_from_entry(e3);
            uint64_t e4 = pt[pt_index];
            if (!(e4 & VMM_PRESENT) || !(e4 & VMM_USER)) return 0;
            if (write && !(e4 & VMM_WRITABLE)) return 0;
        }

        if (cursor == last) break;
        cursor += VMM_PAGE_SIZE;
    }
    return 1;
}


/*
 * Per-address-space operations. Kernel mappings are shared from the active
 * kernel root; user mappings live in PML4 slot 254 (0x00007f... range).
 * The space root itself is independent, so CR3 switching never mutates the
 * kernel root.
 */
#define VMM_USER_PML4_INDEX 254ULL

static int space_canonical(uint64_t address) {
    return canonical_address(address);
}

static uint64_t *space_ensure_table(uint64_t *parent, uint64_t index,
                                     uint64_t flags) {
    uint64_t entry = parent[index];
    if (entry & VMM_PRESENT) {
        if (entry & HUGE_PAGE_2M)
            return (uint64_t *)0;
        return table_from_entry(entry);
    }

    void *page = page_alloc_zero();
    if (!page) return (uint64_t *)0;
    parent[index] = ((uint64_t)page & PAGE_MASK) |
                    VMM_PRESENT | VMM_WRITABLE |
                    (flags & VMM_USER);
    return (uint64_t *)page;
}

int vmm_space_create(struct vmm_space *space) {
    if (!space || !root_table) return -1;
    void *root = page_alloc_zero();
    if (!root) return -1;

    space->root = (uint64_t *)root;
    space->root_physical = (uint64_t)root;
    space->mapped_pages = 0;
    space->max_pages = ~0ULL;

    /* Slot 0 contains the kernel's identity/direct map and is shared. The
     * kernel MMIO window is also shared: user-mode IRQ/syscall entry keeps the
     * current process CR3 active while the interrupt controller is acknowledged
     * on the kernel's mapped LAPIC/IOAPIC pages. These entries are never user
     * accessible and are not reclaimed by vmm_space_destroy(). */
    space->root[0] = root_table[0];
    space->root[VMM_MMIO_PML4_INDEX] = root_table[VMM_MMIO_PML4_INDEX];
    return 0;
}

static int vmm_space_destroy_preflight(const struct vmm_space *space,
                                       uint64_t *owned_count_out) {
    uint64_t owned_count=0;
    uint64_t e1=space->root[VMM_USER_PML4_INDEX];

    if (e1&VMM_PRESENT) {
        uint64_t *pdpt=table_from_entry(e1);
        for (uint64_t i=0; i<ENTRY_COUNT; ++i) {
            uint64_t e2=pdpt[i];
            if (!(e2&VMM_PRESENT) || (e2&HUGE_PAGE_2M))
                continue;
            uint64_t *pd=table_from_entry(e2);
            for (uint64_t j=0; j<ENTRY_COUNT; ++j) {
                uint64_t e3=pd[j];
                if (!(e3&VMM_PRESENT) || (e3&HUGE_PAGE_2M))
                    continue;
                uint64_t *pt=table_from_entry(e3);
                for (uint64_t k=0; k<ENTRY_COUNT; ++k) {
                    uint64_t e4=pt[k];
                    if (!(e4&VMM_PRESENT) || !(e4&VMM_INTERNAL_OWNED))
                        continue;
                    uint64_t physical=e4&PHYS_MASK;
                    if (owned_count==~0ULL ||
                        !memory_page_is_allocated(physical) ||
                        memory_page_references(physical)==0)
                        return -1;
                    ++owned_count;
                }
            }
        }
    }
    if (owned_count!=space->mapped_pages)
        return -1;
    *owned_count_out=owned_count;
    return 0;
}

int vmm_space_destroy(struct vmm_space *space) {
    if (!space || !space->root)
        return -1;
    /* Switching CR3 away flushes this non-PCID address space. A root still
     * active on any CPU is never torn down or allowed to release its leaves. */
    if (root_active_on_any_cpu(space->root_physical))
        return -1;

    uint64_t owned_count=0;
    if (vmm_space_destroy_preflight(space,&owned_count)!=0)
        return -1;
    (void)owned_count;

    /* The private user subtree is detached before any owned frame is
     * released. No CPU can be walking it because the root is inactive. */
    uint64_t e1=space->root[VMM_USER_PML4_INDEX];
    space->root[VMM_USER_PML4_INDEX]=0;
    if (e1&VMM_PRESENT) {
        uint64_t *pdpt=table_from_entry(e1);
        for (uint64_t i=0; i<ENTRY_COUNT; ++i) {
            uint64_t e2=pdpt[i];
            if (!(e2&VMM_PRESENT) || (e2&HUGE_PAGE_2M))
                continue;
            uint64_t *pd=table_from_entry(e2);
            for (uint64_t j=0; j<ENTRY_COUNT; ++j) {
                uint64_t e3=pd[j];
                if (!(e3&VMM_PRESENT))
                    continue;
                if (e3&HUGE_PAGE_2M) {
                    pd[j]=0;
                    continue;
                }
                uint64_t *pt=table_from_entry(e3);
                for (uint64_t k=0; k<ENTRY_COUNT; ++k) {
                    uint64_t e4=pt[k];
                    if (!(e4&VMM_PRESENT))
                        continue;
                    pt[k]=0;
                    if (e4&VMM_INTERNAL_OWNED) {
                        if (space->mapped_pages==0)
                            for (;;) __asm__ volatile ("cli; hlt");
                        --space->mapped_pages;
                        release_owned_leaf_after_invalidation(e4);
                    }
                }
                pd[j]=0;
                page_free(pt);
            }
            pdpt[i]=0;
            page_free(pd);
        }
        page_free(pdpt);
    }
    page_free(space->root);
    space->root = 0;
    space->root_physical = 0;
    space->mapped_pages = 0;
    space->max_pages = 0;
    return 0;
}

int vmm_space_map_page(struct vmm_space *space, uint64_t virtual_address,
                       uint64_t physical_address, uint64_t flags) {
    if (!space || !space->root || space->mapped_pages>=space->max_pages ||
        space->mapped_pages==~0ULL || !space_canonical(virtual_address) ||
        (virtual_address & (VMM_PAGE_SIZE-1)) ||
        (physical_address & (VMM_PAGE_SIZE-1)) ||
        !physical_page_valid(physical_address) ||
        !mapping_flags_valid(flags))
        return -1;

    uint64_t pml4 = (virtual_address >> 39) & 0x1ff;
    uint64_t pdpt_i = (virtual_address >> 30) & 0x1ff;
    uint64_t pd_i = (virtual_address >> 21) & 0x1ff;
    uint64_t pt_i = (virtual_address >> 12) & 0x1ff;

    /* Do not expose kernel identity mappings through the user API. */
    if (pml4 != VMM_USER_PML4_INDEX || !(flags & VMM_USER))
        return -1;

    uint64_t *pdpt = space_ensure_table(space->root,pml4,flags);
    if (!pdpt) return -1;
    uint64_t *pd = space_ensure_table(pdpt,pdpt_i,flags);
    if (!pd) return -1;

    if (pd[pd_i] & HUGE_PAGE_2M) {
        if (split_2m(pd,pd_i,space->root_physical) != 0) return -1;
    }

    uint64_t *pt = space_ensure_table(pd,pd_i,flags);
    if (!pt || (pt[pt_i] & VMM_PRESENT)) return -1;
    if (memory_page_retain(physical_address)!=0)
        return -1;

    pt[pt_i] = (physical_address & PHYS_MASK) |
               VMM_PRESENT | VMM_INTERNAL_OWNED |
               hardware_leaf_flags(flags);
    ++space->mapped_pages;
    if (root_active_on_any_cpu(space->root_physical))
        invalidate_page(virtual_address);
    return 0;
}

int vmm_space_unmap_page(struct vmm_space *space, uint64_t virtual_address) {
    uint64_t pml4_index=(virtual_address>>39)&0x1ff;
    uint64_t pdpt_index=(virtual_address>>30)&0x1ff;
    uint64_t pd_index=(virtual_address>>21)&0x1ff;
    uint64_t pt_index=(virtual_address>>12)&0x1ff;

    if (!space || !space->root || pml4_index!=VMM_USER_PML4_INDEX ||
        !space_canonical(virtual_address) ||
        (virtual_address & (VMM_PAGE_SIZE-1)))
        return -1;

    uint64_t e1=space->root[pml4_index];
    if (!(e1&VMM_PRESENT)) return -1;
    uint64_t *pdpt=table_from_entry(e1);
    uint64_t e2=pdpt[pdpt_index];
    if (!(e2&VMM_PRESENT) || (e2&HUGE_PAGE_2M)) return -1;
    uint64_t *pd=table_from_entry(e2);
    uint64_t e3=pd[pd_index];
    if (!(e3&VMM_PRESENT) || (e3&HUGE_PAGE_2M)) return -1;
    uint64_t *pt=table_from_entry(e3);
    uint64_t old_leaf=pt[pt_index];
    if (!(old_leaf&VMM_PRESENT)) return -1;
    if ((old_leaf&VMM_INTERNAL_OWNED) && space->mapped_pages==0)
        return -1;

    int active=root_active_on_any_cpu(space->root_physical);
    if (old_leaf&VMM_INTERNAL_OWNED)
        --space->mapped_pages;
    pt[pt_index]=0;
    if (active)
        invalidate_page(virtual_address);

    uint64_t *free_pt=0;
    uint64_t *free_pd=0;
    uint64_t *free_pdpt=0;
    if (page_table_empty(pt)) {
        pd[pd_index]=0;
        free_pt=pt;
        if (page_table_empty(pd)) {
            pdpt[pdpt_index]=0;
            free_pd=pd;
            if (page_table_empty(pdpt)) {
                space->root[pml4_index]=0;
                free_pdpt=pdpt;
            }
        }
    }

    /* Withdraw the parent entries first. Active roots receive a full flush
     * acknowledgement before any paging-structure page is allocator-visible. */
    if (active && tlb_flush_all()!=0)
        for (;;) __asm__ volatile ("cli; hlt");
    if (free_pt) page_free(free_pt);
    if (free_pd) page_free(free_pd);
    if (free_pdpt) page_free(free_pdpt);

    /* The leaf frame is retained through both the page invalidation and any
     * page-table reclamation flush; only now can its final mapping ref drop. */
    release_owned_leaf_after_invalidation(old_leaf);
    return 0;
}

uint64_t vmm_space_translate(const struct vmm_space *space, uint64_t virtual_address) {
    if (!space || !space->root || !space_canonical(virtual_address)) return 0;
    uint64_t pml4=(virtual_address>>39)&0x1ff;
    uint64_t e1=space->root[pml4];
    if (!(e1&VMM_PRESENT)) return 0;
    uint64_t *pdpt=table_from_entry(e1);
    uint64_t e2=pdpt[(virtual_address>>30)&0x1ff];
    if (!(e2&VMM_PRESENT)) return 0;
    uint64_t *pd=table_from_entry(e2);
    uint64_t e3=pd[(virtual_address>>21)&0x1ff];
    if (!(e3&VMM_PRESENT)) return 0;
    if (e3&HUGE_PAGE_2M)
        return (e3&0x000ffffffe00000ULL)|(virtual_address&0x1fffffULL);
    uint64_t *pt=table_from_entry(e3);
    uint64_t e4=pt[(virtual_address>>12)&0x1ff];
    if (!(e4&VMM_PRESENT)) return 0;
    return (e4&PHYS_MASK)|(virtual_address&0xfffULL);
}

int vmm_space_set_page_limit(struct vmm_space *space, uint64_t max_pages) {
    if (!space || !space->root || max_pages==0 ||
        max_pages<space->mapped_pages)
        return -1;
    space->max_pages=max_pages;
    return 0;
}

uint64_t vmm_space_mapped_pages(const struct vmm_space *space) {
    return space && space->root ? space->mapped_pages : 0;
}

int vmm_space_is_user_range(const struct vmm_space *space,
                            uint64_t virtual_address, uint64_t length,
                            uint64_t write) {
    if (!space || !space->root || length==0 ||
        !space_canonical(virtual_address) ||
        virtual_address>~0ULL-length)
        return 0;

    uint64_t end=virtual_address+length-1ULL;
    if (!space_canonical(end))
        return 0;
    uint64_t cursor=virtual_address&~(VMM_PAGE_SIZE-1ULL);
    uint64_t last=end&~(VMM_PAGE_SIZE-1ULL);

    for (;;) {
        if (((cursor>>39)&0x1ffULL)!=VMM_USER_PML4_INDEX)
            return 0;
        uint64_t e1=space->root[VMM_USER_PML4_INDEX];
        if (!(e1&VMM_PRESENT) || !(e1&VMM_USER)) return 0;
        uint64_t *pdpt=table_from_entry(e1);
        uint64_t e2=pdpt[(cursor>>30)&0x1ffULL];
        if (!(e2&VMM_PRESENT) || !(e2&VMM_USER)) return 0;
        uint64_t *pd=table_from_entry(e2);
        uint64_t e3=pd[(cursor>>21)&0x1ffULL];
        if (!(e3&VMM_PRESENT) || !(e3&VMM_USER)) return 0;
        if (e3&HUGE_PAGE_2M) {
            if (write && !(e3&VMM_WRITABLE)) return 0;
        } else {
            uint64_t *pt=table_from_entry(e3);
            uint64_t e4=pt[(cursor>>12)&0x1ffULL];
            if (!(e4&VMM_PRESENT) || !(e4&VMM_USER) ||
                (write && !(e4&VMM_WRITABLE)))
                return 0;
        }
        if (cursor==last) break;
        cursor+=VMM_PAGE_SIZE;
    }
    return 1;
}

int vmm_space_is_executable(const struct vmm_space *space,
                            uint64_t virtual_address, uint64_t length) {
    if (!space || !space->root || length==0 ||
        !space_canonical(virtual_address) ||
        virtual_address>~0ULL-length ||
        !vmm_space_is_user_range(space,virtual_address,length,0))
        return 0;

    uint64_t end=virtual_address+length-1ULL;
    if (!space_canonical(end))
        return 0;
    uint64_t cursor=virtual_address&~(VMM_PAGE_SIZE-1ULL);
    uint64_t last=end&~(VMM_PAGE_SIZE-1ULL);
    for (;;) {
        uint64_t e1=space->root[VMM_USER_PML4_INDEX];
        uint64_t *pdpt=table_from_entry(e1);
        uint64_t e2=pdpt[(cursor>>30)&0x1ffULL];
        uint64_t *pd=table_from_entry(e2);
        uint64_t e3=pd[(cursor>>21)&0x1ffULL];
        uint64_t leaf;
        if (e3&HUGE_PAGE_2M)
            leaf=e3;
        else {
            uint64_t *pt=table_from_entry(e3);
            leaf=pt[(cursor>>12)&0x1ffULL];
        }
        if (cpu_has(ZEROOS_CPU_FEATURE_NX) && (leaf&VMM_NO_EXECUTE))
            return 0;
        if (cursor==last)
            break;
        cursor+=VMM_PAGE_SIZE;
    }
    return 1;
}

#ifdef ZEROOS_BOOT_CERTIFICATION
#define VMM_TLB_TEST_VIRTUAL_ADDRESS 0x00007f0000008000ULL
#define VMM_TLB_TEST_OLD_VALUE 0x544c4250524f4231ULL
#define VMM_TLB_TEST_STALE_VALUE 0x544c425354414c45ULL
#define VMM_TLB_TEST_NEW_VALUE 0x544c4250524f4232ULL

/* Install a replacement leaf without another invalidation. This private
 * certification helper is what makes a stale remote translation observable:
 * the test's preceding unmap must have revoked it. */
static int vmm_selftest_map_leaf_without_invalidation(
        uint64_t virtual_address, uint64_t physical_address, uint64_t flags) {
    if (!root_table || !canonical_address(virtual_address) ||
        (virtual_address&(VMM_PAGE_SIZE-1ULL)) ||
        (physical_address&(VMM_PAGE_SIZE-1ULL)) ||
        !physical_page_valid(physical_address) ||
        !mapping_flags_valid(flags) ||
        ((virtual_address>>39)&0x1ffULL)!=VMM_USER_PML4_INDEX)
        return -1;

    uint64_t e1=root_table[(virtual_address>>39)&0x1ffULL];
    if (!(e1&VMM_PRESENT) || (e1&HUGE_PAGE_2M))
        return -1;
    uint64_t *pdpt=table_from_entry(e1);
    uint64_t e2=pdpt[(virtual_address>>30)&0x1ffULL];
    if (!(e2&VMM_PRESENT) || (e2&HUGE_PAGE_2M))
        return -1;
    uint64_t *pd=table_from_entry(e2);
    uint64_t e3=pd[(virtual_address>>21)&0x1ffULL];
    if (!(e3&VMM_PRESENT) || (e3&HUGE_PAGE_2M))
        return -1;
    uint64_t *pt=table_from_entry(e3);
    uint64_t pt_index=(virtual_address>>12)&0x1ffULL;
    if (pt[pt_index]&VMM_PRESENT ||
        memory_page_retain(physical_address)!=0)
        return -1;
    pt[pt_index]=(physical_address&PHYS_MASK)|VMM_PRESENT|
                 VMM_INTERNAL_OWNED|hardware_leaf_flags(flags);
    return 0;
}

int vmm_tlb_remote_self_test(void) {
    if (tlb_online_count()<2U)
        return -1;

    const uint64_t virtual_address=VMM_TLB_TEST_VIRTUAL_ADDRESS;
    void *first=page_alloc();
    if (!first)
        return -1;
    *(volatile uint64_t *)first=VMM_TLB_TEST_OLD_VALUE;
    if (vmm_map_page(virtual_address,(uint64_t)first,VMM_NO_EXECUTE)!=0) {
        page_free(first);
        return -1;
    }
    const uint64_t free_after_mapping=memory_free_pages();
    if (tlb_self_test_probe_page(virtual_address,VMM_TLB_TEST_OLD_VALUE)!=0)
        return -1;

    /* Leave the page-table mapping as the sole owner. The remote interrupt
     * handler verifies that this ref survives until after its INVLPG. */
    page_free(first);
    if (memory_page_references((uint64_t)first)!=1 ||
        tlb_self_test_expect_retained(virtual_address,(uint64_t)first,1)!=0 ||
        vmm_unmap_page(virtual_address)!=0 ||
        tlb_self_test_retention_result()!=0 ||
        memory_page_is_allocated((uint64_t)first) ||
        memory_free_pages()!=free_after_mapping+1ULL)
        return -1;

    /* The first available frame must be reusable exactly after the ack. Keep
     * it allocated with a stale sentinel while the same VA is redirected to a
     * different frame without a second shootdown to mask a missing INVLPG. */
    void *reused=page_alloc();
    if (reused!=first) {
        if (reused) page_free(reused);
        return -1;
    }
    *(volatile uint64_t *)reused=VMM_TLB_TEST_STALE_VALUE;
    void *replacement=page_alloc();
    if (!replacement || replacement==reused) {
        page_free(reused);
        if (replacement) page_free(replacement);
        return -1;
    }
    *(volatile uint64_t *)replacement=VMM_TLB_TEST_NEW_VALUE;
    if (vmm_selftest_map_leaf_without_invalidation(
            virtual_address,(uint64_t)replacement,VMM_NO_EXECUTE)!=0) {
        page_free(reused);
        page_free(replacement);
        return -1;
    }
    page_free(replacement);
    if (memory_page_references((uint64_t)replacement)!=1 ||
        tlb_self_test_probe_page(virtual_address,VMM_TLB_TEST_NEW_VALUE)!=0 ||
        tlb_self_test_expect_retained(virtual_address,
                                      (uint64_t)replacement,1)!=0 ||
        vmm_unmap_page(virtual_address)!=0 ||
        tlb_self_test_retention_result()!=0) {
        page_free(reused);
        return -1;
    }
    page_free(reused);
    return memory_free_pages()==free_after_mapping+1ULL ? 0 : -1;
}

#endif

/*
 * CR3 activation must be atomic with respect to preemption and migration.
 * The per-CPU active_root_physical[] cache is used both to skip redundant
 * CR3 loads and, via root_active_on_any_cpu(), to decide whether a root may
 * be destroyed. If a task were preempted (or migrated) between sampling its
 * CPU id, loading CR3 and publishing the root, the cache for one CPU would
 * no longer match that CPU's real CR3: a later switch could then skip a
 * required CR3 load (a user thread running on another process's page
 * tables), and process reaping could either refuse a dead root or free page
 * tables still loaded on a CPU. Interrupts are therefore disabled locally
 * for the whole compare/load/publish sequence.
 */
static inline uint64_t vmm_irq_save(void) {
    uint64_t flags;
    __asm__ volatile ("pushfq; popq %0; cli" : "=r"(flags) : : "memory");
    return flags;
}

static inline void vmm_irq_restore(uint64_t flags) {
    if (flags&(1ULL<<9))
        __asm__ volatile ("sti" : : : "memory");
}

static int vmm_activate_root(uint64_t physical) {
    uint64_t flags=vmm_irq_save();
    uint32_t cpu=cpu_current_id();
    if (cpu>=ZEROOS_MAX_CPUS) {
        vmm_irq_restore(flags);
        return -1;
    }
    if (__atomic_load_n(&active_root_physical[cpu],__ATOMIC_ACQUIRE)!=physical)
        write_cr3(physical);
    __atomic_store_n(&active_root_physical[cpu],physical,__ATOMIC_RELEASE);
    vmm_irq_restore(flags);
    return 0;
}

int vmm_space_activate(const struct vmm_space *space) {
    if (!space || !space->root || space->root_physical==0)
        return -1;
    return vmm_activate_root(space->root_physical);
}

int vmm_activate_kernel(void) {
    if (!root_table || root_physical==0)
        return -1;
    return vmm_activate_root(root_physical);
}
