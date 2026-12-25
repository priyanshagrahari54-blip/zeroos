/*
 * Minimal Windows-10 / Host HAL Shim for ZeroOS Drivers-Only Pack.
 *
 * ONLY 2 of the 63 driver cores (net_nic.c and net_stack.c) reference
 * OS-side helper hooks (klog, pci_*, page_alloc_*, spin_*, sandbox_*).
 * This shim satisfies strictly those symbols with safe, deterministic
 * stubs so ALL 63 drivers link cleanly with ZERO OS kernel code.
 */

#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "pci.h"
#include "sandbox.h"
#include "sync.h"
#include "zwin10_drv_api.h"

static uint32_t g_hal_logs = 0U;

uint32_t zwin10_hal_log_count(void)
{
    return g_hal_logs;
}

void zwin10_hal_reset_stats(void)
{
    g_hal_logs = 0U;
}

void klog(const char *fmt, ...)
{
    (void)fmt;
    ++g_hal_logs;
}

uint32_t pci_device_count(void)
{
    return 0U; /* Host/Win10 standalone mode: no live raw PCI config access */
}

struct pci_device *pci_device_at(uint32_t index)
{
    (void)index;
    return NULL;
}

void pci_enable_device(struct pci_device *device, int disable_intx)
{
    (void)device;
    (void)disable_intx;
}

uint64_t pci_map_bar(struct pci_device *device, uint32_t bar, uint64_t length)
{
    (void)device;
    (void)bar;
    (void)length;
    return 0ULL;
}

void *page_alloc_zero(void)
{
    return calloc(1U, 4096U);
}

void *page_alloc_contiguous(uint64_t count)
{
    if (count == 0U || count > 1024U)
        return NULL;
    return calloc((size_t)count, 4096U);
}

uint64_t spin_lock_irqsave(struct spinlock *lock)
{
    (void)lock;
    return 0ULL;
}

void spin_unlock_irqrestore(struct spinlock *lock, uint64_t flags)
{
    (void)lock;
    (void)flags;
}

void sandbox_init(struct zd_sandbox *sb)
{
    if (sb)
        memset(sb, 0, sizeof(*sb));
}

int sandbox_enforce(struct zd_sandbox *sb, uint32_t resource, const char *target)
{
    (void)sb;
    (void)resource;
    (void)target;
    return 0; /* Allow inside standalone driver-pack sandbox */
}

/* Minimal timer/task stubs for standalone net_nic.c link (no OS scheduler). */
uint64_t timer_ticks(void)
{
    return 0ULL;
}

int task_create(void (*entry)(void *), void *argument, uint64_t *task_id)
{
    (void)entry;
    (void)argument;
    if (task_id)
        *task_id = 0ULL;
    return -1; /* Standalone driver pack has no OS scheduler threads */
}

int task_sleep_ticks(uint64_t ticks)
{
    (void)ticks;
    return 0;
}

void task_exit(void)
{
}
