/*
 * AC97 (Intel 82801AA, PCI 8086:2415) playback measurement probe.
 * Compiled only under ZEROOS_TEST_AUDIO_PROBE (make iso-audio-probe).
 *
 * The probe attaches to the QEMU AC97 device, programs eight stereo
 * 48 kHz buffers into the playback DMA engine (bus-master list +
 * physically contiguous sample pages), starts playback and times how
 * long the device takes to consume their samples against the 100 Hz
 * PIT tick. Buffer-descriptor lengths count 16-bit samples (the
 * device transfers ctl_len*2 bytes per descriptor) and paces
 * consumption in samples at the programmed DAC rate, so the implied
 * samples/second is graded with audio_probe_core.
 *
 * Device contract (QEMU hw/audio/ac97.c, v8.2.0):
 *  - BAR0 is the mixer (NAM) I/O space, BAR1 the bus-master (NABM)
 *    I/O space; both are I/O BARs, so the probe uses the BAR bases
 *    from the enumerated pci_device plus its own port I/O helpers
 *    (pci_map_bar rejects I/O BARs by kernel policy).
 *  - Playback stream registers sit at NABM+16: BDBAR +0, CIV +4,
 *    LVI +5, SR +6 (word), PICB +8 (word), CR +11 (byte). Writing CR
 *    with RPBM starts playback; the device fetches the descriptor at
 *    CIV, advances PIV modulo 32, and when the last descriptor (LVI)
 *    empties it sets SR LVBCI|DCH|CELV and stops. The probe polls
 *    DCH for completion.
 *  - QEMU paces playback with a 10 ms virtual-clock audio timer, so
 *    consumption is observable even with the `none` audio backend.
 *
 * Polling only: CR is written without IOCE, so no interrupt is armed
 * and no IRQ handler is registered. All state is owned by the probe
 * task; nothing is shared with other kernel paths.
 */
#ifdef ZEROOS_TEST_AUDIO_PROBE

#include "audio_ac97.h"

#include "audio_probe_core.h"
#include "kstring.h"
#include "memory.h"
#include "pci.h"
#include "task.h"
#include "timer.h"


/* --- AC97 constants (QEMU hw/audio/ac97.c register map) ------------- */

#define AC97_VENDOR_ID 0x8086U
#define AC97_DEVICE_ID 0x2415U

/* Mixer (NAM) registers, 16-bit. */
#define AC97_REG_RESET 0x00U            /* writing 0 resets the codec */
#define AC97_REG_MASTER_VOLUME 0x02U    /* Master Volume Mute */
#define AC97_REG_PCM_OUT_VOLUME 0x18U   /* PCM Out Volume Mute */
#define AC97_REG_EXT_AUDIO_ID 0x28U
#define AC97_REG_EXT_AUDIO_CTRL 0x2AU
#define AC97_EXT_AUDIO_VRA 0x0001U      /* variable rate audio */
#define AC97_REG_FRONT_DAC_RATE 0x2CU

/* Bus-master (NABM) global registers. */
#define NABM_GLOB_CNT 0x2CU
#define NABM_GLOB_STA 0x30U
#define NABM_GLOB_STA_S0CR (1U << 8) /* playback CR running */

/* Playback stream register block (PO at NABM+16). */
#define PO_BDBAR 16U
#define PO_CIV 20U
#define PO_LVI 21U
#define PO_SR 22U
#define PO_PICB 24U
#define PO_CR 27U

#define PO_SR_DCH 0x0001U  /* DMA Controller Halted (read-only) */
#define PO_SR_LVBCI 0x0004U
#define PO_SR_BCIS 0x0008U
#define PO_SR_FIFOE 0x0010U
#define PO_SR_WC_MASK (PO_SR_LVBCI | PO_SR_BCIS | PO_SR_FIFOE)

#define PO_CR_RPBM 0x01U /* Run/pause playback */
#define PO_CR_RR 0x02U   /* Reset registers */

/* --- Probe shape ------------------------------------------------------ */

#define AUDIO_PROBE_BUFFERS 8U
#define AUDIO_PROBE_FRAMES_PER_BUFFER 8192U
#define AUDIO_PROBE_SAMPLES_PER_BUFFER (AUDIO_PROBE_FRAMES_PER_BUFFER * 2U)
#define AUDIO_PROBE_TOTAL_SAMPLES                                              \
    (AUDIO_PROBE_BUFFERS * AUDIO_PROBE_SAMPLES_PER_BUFFER)

/* Worst-case consumption window: 8 buffers take ~137 ticks at 48 kHz;
 * allow 3000 ticks (30 s) before declaring the engine stalled. */
#define AUDIO_PROBE_DEADLINE_TICKS 3000ULL

/* One buffer-descriptor list entry, exactly as the device reads it. */
struct ac97_bd {
    uint32_t addr;
    uint32_t ctl_len;
};

static int audio_probe_started;

static void port_out16(uint16_t port, uint16_t value) {
    __asm__ volatile("outw %w0, %w1" : : "a"(value), "Nd"(port));
}

static uint16_t port_in16(uint16_t port) {
    uint16_t value;
    __asm__ volatile("inw %w1, %w0" : "=a"(value) : "Nd"(port));
    return value;
}

static void port_out8(uint16_t port, uint8_t value) {
    __asm__ volatile("outb %b0, %w1" : : "a"(value), "Nd"(port));
}

static uint8_t port_in8(uint16_t port) {
    uint8_t value;
    __asm__ volatile("inb %w1, %b0" : "=a"(value) : "Nd"(port));
    return value;
}

static void port_out32(uint16_t port, uint32_t value) {
    __asm__ volatile("outl %0, %w1" : : "a"(value), "Nd"(port));
}

/* Mixer writes are 16-bit and need the low byte first, then the high
 * byte (AC97 mixer_write). */
static void mixer_write(uint32_t nam, uint32_t reg, uint16_t value) {
    port_out8((uint16_t)(nam + reg), (uint8_t)value);
    port_out8((uint16_t)(nam + reg + 1U), (uint8_t)(value >> 8U));
}

static uint16_t mixer_read(uint32_t nam, uint32_t reg) {
    return port_in16((uint16_t)(nam + reg));
}

/* 441 Hz tone in both channels with a slow amplitude ramp so the
 * buffers are trivially distinguishable from zero-fill. */
static void fill_samples(int16_t *samples, uint32_t frames) {
    uint32_t i;

    for (i = 0; i < frames; i++) {
        /* Square-ish tone from the high bits of a phase accumulator;
         * exact waveform is irrelevant to the timing measurement. */
        uint32_t phase = i * 147U;
        int16_t v = ((phase >> 12U) & 1U) ? 6000 : -6000;
        samples[i * 2U] = v;
        samples[i * 2U + 1U] = v;
    }
}

static void audio_probe_fail(const char *stage) {
    klog("ZEROOS: audio0: probe failed stage=%s.", stage);
}

static void audio_probe_task(void *argument) {
    struct pci_device *device = 0;
    uint32_t index;
    uint32_t nam;
    uint32_t nabm;
    uint32_t bd_phys;
    int16_t *sample_pages;
    struct ac97_bd *bds;
    uint64_t sample_pages_count;
    uint64_t bd_pages;
    uint64_t start_tick;
    uint64_t elapsed;
    uint32_t sr;
    uint32_t seen_civ = 0U;
    uint32_t measured;
    int32_t error;
    uint16_t ext_id;
    uint32_t i;

    (void)argument;

    /* Locate the AC97 function in the enumerated device table. PCI
     * enumeration ran in the storage task; wait briefly for it. */
    for (i = 0; i < 200U && !device; i++) {
        for (index = 0; index < pci_device_count(); index++) {
            struct pci_device *candidate = pci_device_at(index);
            if (candidate && candidate->vendor == AC97_VENDOR_ID &&
                candidate->device == AC97_DEVICE_ID && !candidate->claimed) {
                device = candidate;
                break;
            }
        }
        if (!device)
            (void)task_sleep_ticks(5U);
    }
    if (!device) {
        audio_probe_fail("no-device");
        task_exit();
        return;
    }
    device->claimed = 1;

    if (!device->bars[0].present || !device->bars[0].is_io ||
        !device->bars[1].present || !device->bars[1].is_io) {
        audio_probe_fail("no-io-bars");
        task_exit();
        return;
    }
    nam = (uint32_t)device->bars[0].base;
    nabm = (uint32_t)device->bars[1].base;

    pci_enable_device(device, 1);

    /* Allocate the physically contiguous sample pages and the
     * descriptor list page. The device reads guest-physical
     * addresses, and the kernel identity-maps freshly allocated
     * physical pages, so VA == PA for these allocations. */
    sample_pages_count =
        ((uint64_t)AUDIO_PROBE_BUFFERS * AUDIO_PROBE_SAMPLES_PER_BUFFER *
         sizeof(int16_t) +
         0xFFFULL) /
        0x1000ULL;
    sample_pages = page_alloc_contiguous(sample_pages_count);
    if (!sample_pages) {
        audio_probe_fail("alloc-samples");
        task_exit();
        return;
    }
    bd_pages = 1;
    bds = page_alloc_contiguous(bd_pages);
    if (!bds) {
        page_free_contiguous(sample_pages, sample_pages_count);
        audio_probe_fail("alloc-bds");
        task_exit();
        return;
    }
    bd_phys = (uint32_t)(uint64_t)bds;
    if ((bd_phys & 7U) != 0U ||
        ((uint64_t)sample_pages & 0xFFFULL) != 0U) {
        page_free_contiguous(bds, bd_pages);
        page_free_contiguous(sample_pages, sample_pages_count);
        audio_probe_fail("misaligned");
        task_exit();
        return;
    }

    for (i = 0; i < AUDIO_PROBE_BUFFERS; i++) {
        int16_t *buf =
            sample_pages + (uint64_t)i * AUDIO_PROBE_SAMPLES_PER_BUFFER;
        uint32_t ctl = audio_probe_bd_ctl(AUDIO_PROBE_SAMPLES_PER_BUFFER);

        fill_samples(buf, AUDIO_PROBE_FRAMES_PER_BUFFER);
        if (!ctl) {
            page_free_contiguous(bds, bd_pages);
            page_free_contiguous(sample_pages, sample_pages_count);
            audio_probe_fail("bad-bd");
            task_exit();
            return;
        }
        bds[i].addr = (uint32_t)(uint64_t)(buf);
        bds[i].ctl_len = ctl;
    }
    for (; i < 32U; i++) {
        bds[i].addr = (uint32_t)(uint64_t)sample_pages;
        bds[i].ctl_len = audio_probe_bd_ctl(2U);
    }

    /* Codec reset, then enable variable-rate audio and program the
     * front-DAC rate. The device rejects a rate write unless VRA is
     * already set, and opens the playback voice at the mixer rate. */
    mixer_write(nam, AC97_REG_RESET, 0U);
    ext_id = mixer_read(nam, AC97_REG_EXT_AUDIO_ID);
    if ((ext_id & 0x0001U) == 0U) {
        /* Extended audio ID bit 0 (VRA) absent: fall back to the
         * fixed 48 kHz voice and do not program the rate register. */
        klog("ZEROOS: audio0: fixed-rate codec ext_id=0x%x.",
             (unsigned)ext_id);
    } else {
        mixer_write(nam, AC97_REG_EXT_AUDIO_CTRL, AC97_EXT_AUDIO_VRA);
        mixer_write(nam, AC97_REG_FRONT_DAC_RATE,
                    (uint16_t)AUDIO_PROBE_NOMINAL_RATE);
    }
    /* Unmute master and PCM-out (both reset to the muted 0x8000 /
     * 0x8808 defaults in the device model). */
    mixer_write(nam, AC97_REG_MASTER_VOLUME, 0x0000U);
    mixer_write(nam, AC97_REG_PCM_OUT_VOLUME, 0x0808U);

    /* Stop and reset the playback stream, clear stale status bits,
     * then program the descriptor list and last-valid index. */
    port_out8((uint16_t)(nabm + PO_CR), PO_CR_RR);
    (void)task_sleep_ticks(2U);
    sr = port_in16((uint16_t)(nabm + PO_SR));
    port_out16((uint16_t)(nabm + PO_SR), (uint16_t)(sr & PO_SR_WC_MASK));
    port_out32((uint16_t)(nabm + PO_BDBAR), bd_phys);
    port_out8((uint16_t)(nabm + PO_LVI),
              (uint8_t)(AUDIO_PROBE_BUFFERS - 1U));

    start_tick = timer_ticks();
    port_out8((uint16_t)(nabm + PO_CR), PO_CR_RPBM);

    for (;;) {
        uint8_t civ = port_in8((uint16_t)(nabm + PO_CIV));
        uint16_t picb = port_in16((uint16_t)(nabm + PO_PICB));
        uint16_t status = port_in16((uint16_t)(nabm + PO_SR));

        if (civ > seen_civ)
            seen_civ = civ;
        if (status & PO_SR_DCH)
            break;
        if (timer_ticks() - start_tick > AUDIO_PROBE_DEADLINE_TICKS) {
            klog("ZEROOS: audio0: probe failed stage=stalled civ=%u picb=%u "
                 "sr=0x%x.",
                 (unsigned)civ, (unsigned)picb, (unsigned)status);
            port_out8((uint16_t)(nabm + PO_CR), 0U);
            page_free_contiguous(bds, bd_pages);
            page_free_contiguous(sample_pages, sample_pages_count);
            task_exit();
            return;
        }
        (void)task_sleep_ticks(2U);
    }
    elapsed = timer_ticks() - start_tick;
    sr = port_in16((uint16_t)(nabm + PO_SR));
    port_out8((uint16_t)(nabm + PO_CR), 0U);

    if ((sr & PO_SR_LVBCI) == 0U) {
        klog("ZEROOS: audio0: probe failed stage=no-completion sr=0x%x.",
             (unsigned)sr);
        page_free_contiguous(bds, bd_pages);
        page_free_contiguous(sample_pages, sample_pages_count);
        task_exit();
        return;
    }

    measured = audio_probe_measured_rate(AUDIO_PROBE_TOTAL_SAMPLES,
                                         (uint32_t)elapsed);
    error = audio_probe_error_permille(measured, AUDIO_PROBE_NOMINAL_RATE);

    klog("ZEROOS: audio0: playback measured samples=%u ticks=%u rate=%u "
         "nominal=%u error_permillle=%d civ=%u.",
         (unsigned)AUDIO_PROBE_TOTAL_SAMPLES, (unsigned)elapsed,
         (unsigned)measured, (unsigned)AUDIO_PROBE_NOMINAL_RATE,
         (int)error, (unsigned)seen_civ);

    if (!audio_probe_rate_passes(measured, AUDIO_PROBE_NOMINAL_RATE)) {
        audio_probe_fail("rate");
    } else {
        klog("ZEROOS: audio0: guest audio probe complete rate=%u.",
             (unsigned)measured);
    }

    page_free_contiguous(bds, bd_pages);
    page_free_contiguous(sample_pages, sample_pages_count);
    task_exit();
}

void audio_probe_start(void) {
    uint64_t task_id = 0;

    if (audio_probe_started)
        return;
    audio_probe_started = 1;
    if (task_create(audio_probe_task, 0, &task_id) != 0)
        klog("ZEROOS: audio0: probe task creation failed.");
}
#endif /* ZEROOS_TEST_AUDIO_PROBE */
