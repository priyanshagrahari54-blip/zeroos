#include "elf_dynload.h"
#include "aslr.h"
#include "elf_dynamic.h"
#include "elf.h"
#include "process.h"
#include "thread.h"
#include "user.h"
#include "vmm.h"
#include "memory.h"
#include "task.h"
#include "timer.h"
#include "syscall.h"
#include "kstring.h"
#include "elf_dyn_probe_image.h"

/*
 * ZEROOS kernel-side dynamic loader. See elf_dynload.h for the contract.
 *
 * Everything ELF-shaped (header/program-header validation, dynamic table
 * decoding, hash lookup, relocation arithmetic, layout) lives in
 * elf_dynamic.c and is host-tested. This file only performs the mechanics
 * that need a live kernel: allocate pages, populate them from the image,
 * map them with the segment permissions, write the planned 8-byte
 * relocation values, and unwind on failure.
 */

#define EDL_PAGE ZEROOS_DYN_PAGE_SIZE
#define EDL_PROBE_NEEDED "libzero.so.1"

/* One loaded object, as seen by the union symbol resolver. */
struct edl_registry {
    const uint8_t *images[2];
    struct zeroos_dyn_info infos[2];
    uint64_t biases[2];
    uint32_t count;
};

static int edl_lookup(void *context, const char *name, uint64_t *value_out) {
    struct edl_registry *registry = context;
    for (uint32_t i = 0; i < registry->count; ++i) {
        uint64_t value = 0;
        if (zeroos_dyn_lookup_symbol(registry->images[i],
                                     &registry->infos[i], name,
                                     &value) == 0) {
            *value_out = value + registry->biases[i];
            return 0;
        }
    }
    return -ZEROOS_DYN_ENOSYM;
}

static uint64_t edl_le64(const uint8_t *p) {
    uint64_t value = 0;
    for (uint32_t i = 0; i < 8; ++i)
        value |= (uint64_t)p[i] << (8U * i);
    return value;
}

static uint32_t edl_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t edl_align_down(uint64_t value) {
    return value & ~(EDL_PAGE - 1ULL);
}

static uint64_t edl_align_up(uint64_t value) {
    return (value + EDL_PAGE - 1ULL) & ~(EDL_PAGE - 1ULL);
}

/*
 * Map every PT_LOAD segment of `image` at `bias` into `process`. The parser
 * already validated the image, so this walk only trusts the same field
 * layout it validated. Returns 0 or a negative ZEROOS_DYN_* code.
 */
static int edl_map_object(struct process *process, const uint8_t *image,
                          uint64_t image_size,
                          const struct zeroos_dyn_info *info, uint64_t bias) {
    const uint8_t *phdrs = image + info->phoff;
    uint32_t mapped_segments = 0;

    for (uint16_t p = 0; p < info->phnum; ++p) {
        const uint8_t *ph = phdrs + (uint64_t)p * info->phentsize;
        uint32_t type = edl_le32(ph);
        if (type != ZEROOS_PT_LOAD)
            continue;
        uint32_t flags = edl_le32(ph + 4);
        uint64_t offset = edl_le64(ph + 8);
        uint64_t vaddr = edl_le64(ph + 16);
        uint64_t filesz = edl_le64(ph + 32);
        uint64_t memsz = edl_le64(ph + 40);
        if (memsz == 0)
            continue;
        if (mapped_segments >= info->segment_count)
            return -ZEROOS_DYN_EBADELF;
        ++mapped_segments;

        uint64_t page_flags = VMM_USER;
        if (flags & ZEROOS_PF_W)
            page_flags |= VMM_WRITABLE | VMM_NO_EXECUTE;
        else if (!(flags & ZEROOS_PF_X))
            page_flags |= VMM_NO_EXECUTE;

        uint64_t page_start = edl_align_down(vaddr);
        uint64_t page_end = edl_align_up(vaddr + memsz);
        for (uint64_t page = page_start; page < page_end; page += EDL_PAGE) {
            uint64_t target = page + bias;
            if (target < ZEROOS_USER_BASE ||
                target >= ZEROOS_USER_IMAGE_LIMIT)
                return -ZEROOS_DYN_ENOMEM;
            void *physical = page_alloc_zero();
            if (!physical)
                return -ZEROOS_DYN_ENOMEM;

            /* Populate the file-backed slice of this page before mapping it.
             * The page is written through its kernel alias: copying through
             * the user mapping would fail on an R-X page, and the final PTE
             * flags are applied once when the page is mapped. */
            uint64_t file_begin = page > vaddr ? page : vaddr;
            uint64_t vaddr_end = vaddr + filesz;
            uint64_t file_end = page + EDL_PAGE;
            if (file_end > vaddr_end)
                file_end = vaddr_end;
            if (file_end > file_begin) {
                uint64_t source = offset + (file_begin - vaddr);
                uint64_t length = file_end - file_begin;
                if (source > image_size || length > image_size - source) {
                    page_free(physical);
                    return -ZEROOS_DYN_EBADELF;
                }
                uint8_t *destination = (uint8_t *)physical +
                                       (file_begin - page);
                for (uint64_t i = 0; i < length; ++i)
                    destination[i] = image[source + i];
            }

            if (process_address_space_map_page(process, target,
                                               (uint64_t)physical,
                                               page_flags) != 0) {
                page_free(physical);
                return -ZEROOS_DYN_ENOMEM;
            }
            page_free(physical); /* the mapping now owns the reference */
        }
    }
    if (mapped_segments != info->segment_count)
        return -ZEROOS_DYN_EBADELF;
    return 0;
}

/* Unmap every page in an object's page-aligned load span. Safe to call
 * after a partially completed map: unmapping an absent page is ignored. */
static void edl_unmap_object(struct process *process,
                             const struct zeroos_dyn_info *info,
                             uint64_t bias) {
    for (uint64_t page = info->load_min; page < info->load_max;
         page += EDL_PAGE)
        (void)process_address_space_unmap_page(process, page + bias);
}

/* Write every planned relocation as an 8-byte little-endian value through
 * the process address-space copy helper. */
static int edl_apply_relocs(struct process *process,
                            const struct zeroos_dyn_reloc *relocs,
                            uint32_t count) {
    for (uint32_t i = 0; i < count; ++i) {
        uint8_t bytes[8];
        for (uint32_t b = 0; b < 8; ++b)
            bytes[b] = (uint8_t)(relocs[i].value >> (8U * b));
        if (process_address_space_copy_to(process, relocs[i].address,
                                          bytes, sizeof(bytes)) != 0)
            return -ZEROOS_DYN_EBADELF;
    }
    return 0;
}

/* Apply both objects' relocations and return the runtime entry point. On
 * any failure the caller unmaps both spans. */
static int edl_relocate_and_entry(struct process *process,
                                  const uint8_t *main_image,
                                  const struct zeroos_dyn_info *main_info,
                                  const uint8_t *lib_image,
                                  const struct zeroos_dyn_info *lib_info,
                                  const uint64_t *biases,
                                  uint64_t *entry_out) {
    struct edl_registry registry;
    for (uint32_t i = 0; i < sizeof(registry); ++i)
        ((uint8_t *)&registry)[i] = 0;
    /* Library first: a main-image relocation may reference one of its
     * exported symbols, and lookup order is library-then-main. */
    registry.images[0] = lib_image;
    registry.infos[0] = *lib_info;
    registry.biases[0] = biases[1];
    registry.images[1] = main_image;
    registry.infos[1] = *main_info;
    registry.biases[1] = biases[0];
    registry.count = 2;
    struct zeroos_dyn_resolver resolver = { &registry, edl_lookup };

    struct zeroos_dyn_reloc relocs[32];
    uint32_t count = 0;
    int planned = zeroos_dyn_plan_relocs(lib_image, lib_info, biases[1],
                                         &resolver, relocs, 32U, &count);
    if (planned < 0)
        return planned;
    int rc = edl_apply_relocs(process, relocs, count);
    if (rc != 0)
        return rc;
    count = 0;
    planned = zeroos_dyn_plan_relocs(main_image, main_info, biases[0],
                                     &resolver, relocs, 32U, &count);
    if (planned < 0)
        return planned;
    rc = edl_apply_relocs(process, relocs, count);
    if (rc != 0)
        return rc;
    *entry_out = main_info->entry + biases[0];
    return 0;
}

int elf_dynload_system_init(void) {
    return zeroos_elf_dynamic_self_test() == 0 ? 0 : -1;
}

int elf_dynload_apply(struct process *process, const void *main_image,
                      uint64_t main_size, const void *lib_image,
                      uint64_t lib_size, const char *lib_name,
                      uint64_t *entry_out) {
    struct zeroos_dyn_info main_info;
    struct zeroos_dyn_info lib_info;
    struct zeroos_dyn_segment segments[ZEROOS_DYN_MAX_OBJECTS];
    uint32_t segment_count = 0;
    uint64_t spans[2];
    uint64_t mins[2];
    uint64_t biases[2];
    int layout_error = 0;
    int rc;

    if (!process || !main_image || !lib_image || !lib_name || !entry_out ||
        main_size < 64U || lib_size < 64U)
        return -ZEROOS_DYN_EINVAL;
    *entry_out = 0;

    rc = zeroos_dyn_parse(main_image, main_size, &main_info, segments,
                          ZEROOS_DYN_MAX_OBJECTS, &segment_count);
    if (rc != 0)
        return rc;
    if (!main_info.is_dyn || !main_info.has_interp || !main_info.interp_ok) {
        klog("ZEROOS: dynload main facts dyn=%u has_interp=%u interp_ok=%u interp=%s.",
             (unsigned)main_info.is_dyn, (unsigned)main_info.has_interp,
             (unsigned)main_info.interp_ok, main_info.interp);
        return -ZEROOS_DYN_EBADELF; /* not an interp-policy dynamic PIE */
    }
    rc = zeroos_dyn_parse(lib_image, lib_size, &lib_info, 0, 0, 0);
    if (rc != 0)
        return rc;
    if (!lib_info.is_dyn)
        return -ZEROOS_DYN_EBADELF;
    /* The executable must declare exactly the shared object we were handed. */
    if (main_info.needed_count != 1U) {
        klog("ZEROOS: dynload main needed_count=%u expected 1.",
             (unsigned)main_info.needed_count);
        return -ZEROOS_DYN_EUNSUP;
    }
    uint64_t name_len = main_info.needed[0].length;
    /* kstrneq() returns 1 when equal, 0 on a mismatch. */
    if (name_len != kstrnlen(lib_name, ZEROOS_DYN_MAX_NAME) ||
        !kstrneq(main_info.needed[0].name, lib_name, name_len))
        return -ZEROOS_DYN_EUNSUP;

    spans[0] = main_info.load_max - main_info.load_min;
    spans[1] = lib_info.load_max - lib_info.load_min;
    mins[0] = main_info.load_min;
    mins[1] = lib_info.load_min;
    rc = zeroos_dyn_plan_layout(spans, mins, 2U, biases, &layout_error);
    if (rc != 0)
        return rc;
    /* ASLR: slide the planned pair as one image inside the image window.
     * zeroos_dyn_plan_layout() lays both objects out from ZEROOS_DYN_LOAD_BASE;
     * the placement decision (slot 0 = the deterministic base layout) shifts
     * the whole pair by a page-aligned offset, and both biases move together
     * so the objects keep their relative layout and relocation values. */
    {
        uint64_t total_span = 0;
        for (uint32_t i = 0; i < 2U; ++i) {
            uint64_t rounded =
                (spans[i] + ZEROOS_DYN_PAGE_SIZE - 1ULL) &
                ~(ZEROOS_DYN_PAGE_SIZE - 1ULL);
            if (total_span > ~0ULL - rounded)
                return -ZEROOS_DYN_ENOMEM;
            total_span += rounded;
        }
        uint64_t placed = aslr_place_image(ZEROOS_USER_BASE,
                                           ZEROOS_USER_IMAGE_LIMIT,
                                           total_span,
                                           ZEROOS_DYN_PAGE_SIZE, 0);
        if (!placed || placed < ZEROOS_DYN_LOAD_BASE)
            return -ZEROOS_DYN_ENOMEM;
        uint64_t slide = placed - ZEROOS_DYN_LOAD_BASE;
        for (uint32_t i = 0; i < 2U; ++i) {
            if (biases[i] > ~0ULL - slide)
                return -ZEROOS_DYN_ENOMEM;
            biases[i] += slide;
        }
    }

    rc = edl_map_object(process, main_image, main_size, &main_info,
                        biases[0]);
    if (rc != 0) {
        edl_unmap_object(process, &main_info, biases[0]);
        return rc;
    }
    rc = edl_map_object(process, lib_image, lib_size, &lib_info, biases[1]);
    if (rc != 0) {
        edl_unmap_object(process, &main_info, biases[0]);
        edl_unmap_object(process, &lib_info, biases[1]);
        return rc;
    }
    rc = edl_relocate_and_entry(process, main_image, &main_info, lib_image,
                                &lib_info, biases, entry_out);
    if (rc != 0) {
        edl_unmap_object(process, &main_info, biases[0]);
        edl_unmap_object(process, &lib_info, biases[1]);
        *entry_out = 0;
    }
    return rc;
}

extern const uint8_t elf_dyn_probe_main_start[];
extern const uint8_t elf_dyn_probe_main_end[];
extern const uint8_t elf_dyn_probe_lib_start[];
extern const uint8_t elf_dyn_probe_lib_end[];

int elf_dynload_run_probe(void) {
    uint64_t main_size = (uint64_t)(elf_dyn_probe_main_end -
                                    elf_dyn_probe_main_start);
    uint64_t lib_size = (uint64_t)(elf_dyn_probe_lib_end -
                                   elf_dyn_probe_lib_start);
    process_id_t pid = 0;
    thread_id_t tid = 0;
    uint64_t entry = 0;
    uint64_t status = ~0ULL;
    uint64_t t0;

    if (process_create(0, &pid) != 0)
        return -1;
    struct process *process = process_lookup(pid);
    if (!process || process_set_limits(process, 1, 1, 1024) != 0)
        goto fail;
    int rc = elf_dynload_apply(process, elf_dyn_probe_main_start, main_size,
                               elf_dyn_probe_lib_start, lib_size,
                               EDL_PROBE_NEEDED, &entry);
    if (rc != 0) {
        klog("ZEROOS: dynamic linker probe image load failed (error=%d).", -rc);
        goto fail;
    }
    /* One ASLR-placed stack page, matching the other embedded probes. */
    struct zeroos_aslr_stack_plan stack_plan = {0};
    if (aslr_plan_stack(1, &stack_plan) != 0 ||
        aslr_map_stack(process, &stack_plan) != 0)
        goto fail;
    if (thread_create_user(process, entry, stack_plan.top, &tid) != 0)
        goto fail;
    struct thread *thread = thread_lookup(tid);
    t0 = timer_ticks();
    while (thread && thread->state != THREAD_ZOMBIE &&
           timer_ticks() - t0 < 3000U)
        task_sleep_ticks(2);
    if (!thread || thread->state != THREAD_ZOMBIE)
        goto fail;
    t0 = timer_ticks();
    while (process->state != PROCESS_ZOMBIE && timer_ticks() - t0 < 200U)
        task_sleep_ticks(1);
    if (process->state != PROCESS_ZOMBIE)
        goto fail;
    if (process_reap_claim(process) != 0 || thread_reap(thread, &status) != 0)
        goto fail;
    if (vmm_activate_kernel() != 0 || process_reap(process, &status) != 0)
        return -1;
    if (status != 0) {
        klog("ZEROOS: dynamic probe exit status %llu.", status);
        return -1;
    }
    /* The probe prints the pass marker itself through the write syscall; the
     * kernel deliberately does not echo that string, so the boot-gate
     * milestone can only match the Ring-3 write path. */
    (void)sizeof(ZEROOS_ELF_DYN_PROBE_MARKER);
    klog("ZEROOS: dynamic probe process reaped cleanly.");
    return 0;

fail:
    if (process && process->state == PROCESS_NEW)
        (void)process_abort_new(process);
    return -1;
}
