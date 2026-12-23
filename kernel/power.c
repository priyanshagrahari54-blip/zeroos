#include "power.h"
#include "shutdown.h"
#include "power_core.h"
#include "acpi.h"
#include "syscall.h"
#include "kstring.h"
#include "vmm.h"
#include "memory.h"
#include "task.h"
#include "timer.h"
#include "storage/errno.h"
#include "storage/vfs.h"
#include "storage/pagecache.h"
#include "storage/nvme.h"

/*
 * ZEROOS ACPI power driver.
 *
 * Acquisition: acpi_discover() records the physical address of the FADT
 * (`FACP`) found in the same RSDT/XSDT walk as the MADT (kernel/acpi.h).
 * The FADT's DSDT pointer points at the AML table holding `_S5`. Firmware
 * tables usually live inside the 512 MiB direct map, so the common case is a
 * plain identity-mapped pointer; a table above it is mapped page by page into
 * a reserved supervisor MMIO window slice for the duration of the parse and
 * then unmapped.
 *
 * Port I/O: the only real `outb/outw/outl` instructions in the power path.
 * `outw` is used for PM1 control (the 16-bit SLP_TYP/SLP_EN register, per
 * ACPICA's ACPI_PM1_REGISTER_WIDTH), `outb` for the reset register and the
 * 8042 fallback.
 */

/* ACPI table bounce window sits above every other user of the supervisor
 * MMIO window: the APIC pages (VMM_MMIO_BASE .. +17*4K), the +0x100000
 * transient VMM self-test page, the PCI BAR window (+0x1000000..+0x40000000,
 * framebuffer at +0x20000000). 256 KiB covers any real DSDT that lies above
 * the direct map; larger tables are declined rather than partially parsed. */
#define POWER_MMIO_WINDOW_OFFSET 0x50000000ULL
#define POWER_ACPI_BOUNCE_PAGES 64U
#define POWER_ACPI_TABLE_MAX (1ULL * 1024ULL * 1024ULL)

struct power_state {
    struct zeroos_power_fadt fadt;
    uint8_t initialized;
    uint8_t fadt_loaded;
    uint8_t s5_loaded;
    uint32_t busy;
    /* Set once a POWEROFF/REBOOT transition passes validation and begins
     * its quiesce; never cleared. Unlike shutdown_in_progress() (which
     * shutdown_prepare() clears when its phases end), this covers the
     * whole transition up to the plan issue. */
    uint32_t transition_started;
};

static struct power_state power;

static inline void power_outb(uint16_t port, uint8_t value) {
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline void power_outw(uint16_t port, uint16_t value) {
    __asm__ volatile ("outw %0, %1" : : "a"(value), "Nd"(port));
}

static inline void power_outl(uint16_t port, uint32_t value) {
    __asm__ volatile ("outl %0, %1" : : "a"(value), "Nd"(port));
}

static int power_io_write(void *context, uint16_t port, uint32_t value,
                          uint8_t width) {
    (void)context;
    switch (width) {
    case 1:
        power_outb(port, (uint8_t)value);
        return 0;
    case 2:
        power_outw(port, (uint16_t)value);
        return 0;
    case 4:
        power_outl(port, value);
        return 0;
    default:
        return -1;
    }
}

/* Physical ACPI table window: direct map when covered, else MMIO bounce. */
struct power_phys_window {
    uint64_t virtual_address;
    uint64_t page_count;
    uint8_t mapped;
};

static void power_phys_window_unmap(struct power_phys_window *window) {
    if (!window->mapped)
        return;
    uint64_t base = VMM_MMIO_BASE + POWER_MMIO_WINDOW_OFFSET;
    for (uint64_t i = 0; i < window->page_count; ++i)
        (void)vmm_unmap_mmio_page(base + i * VMM_PAGE_SIZE);
    window->mapped = 0;
    window->page_count = 0;
}

static int power_phys_window_map(struct power_phys_window *window,
                                 uint64_t physical, uint64_t length) {
    memset(window, 0, sizeof(*window));
    if (physical == 0 || length == 0 || length > POWER_ACPI_TABLE_MAX)
        return -1;
    if (physical + length < physical)
        return -1;
    if (physical + length <= memory_max_physical()) {
        window->virtual_address = physical;
        return 0;
    }
    uint64_t page_base = physical & ~(VMM_PAGE_SIZE - 1ULL);
    uint64_t page_offset = physical - page_base;
    uint64_t pages = (page_offset + length + VMM_PAGE_SIZE - 1ULL) /
                     VMM_PAGE_SIZE;
    if (pages == 0 || pages > POWER_ACPI_BOUNCE_PAGES)
        return -1;
    uint64_t base = VMM_MMIO_BASE + POWER_MMIO_WINDOW_OFFSET;
    for (uint64_t i = 0; i < pages; ++i) {
        if (vmm_map_mmio_page(base + i * VMM_PAGE_SIZE,
                              page_base + i * VMM_PAGE_SIZE,
                              VMM_CACHE_DISABLE | VMM_NO_EXECUTE) != 0) {
            for (uint64_t j = 0; j < i; ++j)
                (void)vmm_unmap_mmio_page(base + j * VMM_PAGE_SIZE);
            return -1;
        }
    }
    window->page_count = pages;
    window->mapped = 1;
    window->virtual_address = base + page_offset;
    return 0;
}

static uint32_t power_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void power_load_tables(void) {
    const struct acpi_info *info = acpi_info();
    if (!info || info->fadt_physical == 0 ||
        info->fadt_length < ZEROOS_POWER_FADT_MIN_LENGTH)
        return;

    struct power_phys_window window;
    if (power_phys_window_map(&window, info->fadt_physical,
                              info->fadt_length) != 0)
        return;
    if (zeroos_power_parse_fadt((const uint8_t *)(uintptr_t)
                                    window.virtual_address,
                                info->fadt_length, &power.fadt) == 0)
        power.fadt_loaded = 1;
    power_phys_window_unmap(&window);
    if (!power.fadt_loaded || power.fadt.dsdt_physical == 0)
        return;

    /* DSDT header first, to learn the declared length, then the table. */
    uint8_t header[ZEROOS_POWER_ACPI_HEADER_SIZE];
    if (power_phys_window_map(&window, power.fadt.dsdt_physical,
                              ZEROOS_POWER_ACPI_HEADER_SIZE) != 0)
        return;
    memcpy(header, (const void *)(uintptr_t)window.virtual_address,
           sizeof(header));
    power_phys_window_unmap(&window);
    if (memcmp(header, "DSDT", 4) != 0)
        return;
    uint32_t dsdt_length = power_le32(header + 4);
    if (dsdt_length < ZEROOS_POWER_ACPI_HEADER_SIZE ||
        dsdt_length > POWER_ACPI_TABLE_MAX)
        return;
    if (power_phys_window_map(&window, power.fadt.dsdt_physical,
                              dsdt_length) != 0)
        return;
    if (zeroos_power_resolve_s5(&power.fadt,
                                (const uint8_t *)(uintptr_t)
                                    window.virtual_address,
                                dsdt_length) == 0)
        power.s5_loaded = 1;
    power_phys_window_unmap(&window);
}

int power_init(void) {
    memset(&power, 0, sizeof(power));
    if (zeroos_power_core_self_test() != 0) {
        klog("ZEROOS PANIC: ACPI power core self-test failed.");
        return -1;
    }
    klog("ZEROOS: ACPI power core self-test passed.");
    power_load_tables();
    power.initialized = 1;
    if (power.fadt_loaded) {
        klog("ZEROOS: ACPI power: FADT rev=%u PM1a=0x%x PM1b=0x%x "
             "SLP_TYP=%u/%u reset=%s.",
             (unsigned)power.fadt.revision,
             (unsigned)power.fadt.pm1a_control,
             (unsigned)power.fadt.pm1b_control,
             (unsigned)power.fadt.s5_typ_a,
             (unsigned)power.fadt.s5_typ_b,
             power.fadt.reset_valid ? "fadt" : "8042");
    } else {
        klog("ZEROOS: ACPI power: no usable FADT; ACPI shutdown unavailable.");
    }
    klog("ZEROOS: ACPI power management initialized (fadt=%u s5=%u reset=%u).",
         (unsigned)power.fadt_loaded, (unsigned)power.s5_loaded,
         (unsigned)(power.fadt_loaded && power.fadt.reset_valid));
    return 0;
}

uint32_t power_capabilities(void) {
    uint32_t caps = 0;
    if (!power.initialized)
        return 0;
    if (power.fadt_loaded && power.s5_loaded &&
        !power.fadt.hw_reduced && power.fadt.pm1a_control != 0)
        caps |= ZEROOS_POWER_CAP_S5;
    if (power.fadt_loaded && power.fadt.reset_valid)
        caps |= ZEROOS_POWER_CAP_FADT_RESET;
    if (power.fadt_loaded && power.fadt.hw_reduced)
        caps |= ZEROOS_POWER_CAP_HW_REDUCED;
    return caps;
}

/*
 * Stage the filesystems for a power cut: write back every dirty page, commit
 * any running ZJFS transaction and retire the journal so the next mount sees
 * a clean superblock instead of replaying a transaction. This is the
 * difference between a power-off that fsck reports clean and an unclean cut.
 *
 * Runs only in task context: pc_sync_all() and the ZJFS commit path block on
 * completion signals that require a schedulable task.
 */
static void power_quiesce_storage(void) {
    int rc = pc_sync_all(BLOCK_PRIO_NORMAL);
    if (rc != 0)
        klog("ZEROOS: power: page-cache sync reported %d.", rc);
    rc = vfs_sync_clean_all();
    if (rc != 0)
        klog("ZEROOS: power: filesystem clean commit reported %d.", rc);
    nvme_shutdown_all();
}

static void power_log_s5_plan_issued(void *context) {
    (void)context;
    klog("ZEROOS: ACPI S5 power-off plan issued.");
}

/* 1 once a power transition has passed validation and begun; stays set
 * for the rest of the boot because a started transition never rolls back. */
int power_shutdown_in_progress(void) {
    return __atomic_load_n(&power.transition_started,
                           __ATOMIC_ACQUIRE) != 0;
}

int power_shutdown(uint32_t action) {
    struct zeroos_power_write plan[ZEROOS_POWER_MAX_PLAN_WRITES];
    struct zeroos_power_io io = { 0, power_io_write };
    uint32_t count;

    if (action == ZEROOS_POWER_ACTION_STATUS)
        return (int)power_capabilities();
    if (action != ZEROOS_POWER_ACTION_POWEROFF &&
        action != ZEROOS_POWER_ACTION_REBOOT)
        return -SE_INVAL;
    /* Blocking quiesce waits on task-context completions; refuse anywhere a
     * task cannot be scheduled (interrupt handler, very early boot). */
    if (!task_current())
        return -SE_AGAIN;
    if (__atomic_exchange_n(&power.busy, 1U, __ATOMIC_ACQ_REL) != 0)
        return -SE_BUSY;

    if (action == ZEROOS_POWER_ACTION_POWEROFF) {
        if ((power_capabilities() & ZEROOS_POWER_CAP_S5) == 0) {
            power.busy = 0;
            return -SE_NOTSUP;
        }
        count = zeroos_power_plan_s5(&power.fadt, plan,
                                     ZEROOS_POWER_MAX_PLAN_WRITES);
        if (count == 0) {
            power.busy = 0;
            return -SE_IO;
        }
        klog("ZEROOS: ACPI S5 shutdown requested (PM1a=0x%x PM1b=0x%x "
             "SLP_TYP=%u/%u writes=%u).",
             (unsigned)power.fadt.pm1a_control,
             (unsigned)power.fadt.pm1b_control,
             (unsigned)power.fadt.s5_typ_a,
             (unsigned)power.fadt.s5_typ_b,
             (unsigned)count);
    } else {
        count = zeroos_power_plan_reset(&power.fadt, plan,
                                        ZEROOS_POWER_MAX_PLAN_WRITES);
        if (count == 0) {
            power.busy = 0;
            return -SE_IO;
        }
        klog("ZEROOS: platform reset requested (%s port=0x%x writes=%u).",
             (power.fadt_loaded && power.fadt.reset_valid) ? "FADT" : "8042",
             (unsigned)plan[0].port, (unsigned)count);
    }

    /* Point of no return: publish the transition before the blocking
     * quiesce so boot-certification watchers whose resources the quiesce
     * revokes (session.c) park instead of panic-halting a CPU the
     * transition still needs to run on. */
    __atomic_store_n(&power.transition_started, 1U, __ATOMIC_RELEASE);

    /* Run the ordered service shutdown (stop new work, drain, cancel
     * timers, flush storage with barriers, close network, stop display,
     * revoke capabilities) before the voltage goes away. The legacy
     * power_quiesce_storage() below remains as a final belt-and-braces
     * clean commit for a platform whose shutdown phases were escalated. */
    (void)shutdown_prepare();
    power_quiesce_storage();

    /* Give the UART time to drain the request line before SLP_EN stops the
     * machine; the port writes are not buffered but the transmitter FIFO is. */
    for (uint32_t i = 0; i < 2U; ++i)
        task_sleep_ticks(1);

    klog("ZEROOS: power: storage quiesced; issuing %s write plan (%u writes).",
         action == ZEROOS_POWER_ACTION_POWEROFF ? "S5" : "reset",
         (unsigned)count);
    for (uint32_t i = 0; i < 2U; ++i)
        task_sleep_ticks(1);

    __asm__ volatile ("cli" : : : "memory");
    int rc;
    if (action == ZEROOS_POWER_ACTION_POWEROFF) {
        /*
         * The SLP_EN write ends the machine: QEMU and real firmware leave
         * the CPU loop at that port write, so nothing after it is guaranteed
         * to execute. The two-phase S5 plan lets us emit the certification
         * marker between the SLP_TYP-only phase and the SLP_EN phase instead
         * of racing the power cut.
         */
        rc = zeroos_power_execute_split_s5(plan, count, &io,
                                           power_log_s5_plan_issued, 0);
        if (rc != 0)
            klog("ZEROOS: power: plan write failed at index %d.", -rc - 1);
    } else {
        rc = zeroos_power_execute(plan, count, &io);
        if (rc != 0)
            klog("ZEROOS: power: plan write failed at index %d.", -rc - 1);
    }

    /* A platform that ignored the plan is still halted rather than allowed
     * to resume with quiesced filesystems and a half-issued power request. */
    for (;;)
        __asm__ volatile ("cli; hlt" : : : "memory");
    return -SE_IO;
}
