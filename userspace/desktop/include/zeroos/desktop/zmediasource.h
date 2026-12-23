/* zmediasource.h - MediaSource/SourceBuffer + ABR controller for ZeroOS.
 *
 * Byte-range buffered tracking with bounded memory (eviction), and an
 * adaptive-bitrate controller that picks from a fixed bitrate ladder.
 * Tuned for the Lenovo G560 class: small RAM (default 16 MB buffer budget,
 * evict-oldest on pressure), 5400 rpm HDD (sequential-friendly ranges),
 * and era Wi-Fi where throughput swings minute to minute - so the ladder
 * step-up is hysteretic (stable segments + keyframe-aligned switches)
 * while step-down is immediate.
 */
#ifndef ZEROOS_DESKTOP_ZMEDIASOURCE_H
#define ZEROOS_DESKTOP_ZMEDIASOURCE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ZMS_EINVAL 22
#define ZMS_ENOSPC 28
#define ZMS_ENOENT 2

#define ZMS_MAX_RANGES 16
#define ZMS_MAX_RUNGS  8

struct zms_range {
    int64_t start_ms;
    int64_t end_ms;
    uint64_t bytes;   /* per-range memory accounting (split by duration) */
};

struct zms_sourcebuffer {
    uint64_t mem_used;
    uint64_t mem_limit;
    int nranges;
    struct zms_range ranges[ZMS_MAX_RANGES]; /* sorted, merged */
};

void zms_sb_init(struct zms_sourcebuffer *sb, uint64_t mem_limit);

/* Append a segment covering [start_ms, end_ms) that cost `bytes` memory.
 * Ranges merge/overlap; over the memory limit the oldest range is evicted
 * until it fits (returns 0), or -ZMS_ENOSPC if one segment alone is too
 * big for the limit. */
int zms_sb_append(struct zms_sourcebuffer *sb, int64_t start_ms,
                  int64_t end_ms, uint64_t bytes);

/* Remove [start_ms, end_ms) from the buffered ranges (ABR switch/cleanup). */
int zms_sb_remove(struct zms_sourcebuffer *sb, int64_t start_ms,
                  int64_t end_ms);

/* Copy up to `cap` merged ranges into out; returns the count. */
int zms_sb_buffered(const struct zms_sourcebuffer *sb,
                    struct zms_range *out, int cap);

/* ---- ABR controller ---- */

struct zms_abr {
    int rungs[ZMS_MAX_RUNGS]; /* kbps, ascending */
    int nrungs;
    int cur;                  /* active rung index */
    int want;                 /* target rung (switch pending) */
    uint32_t est_x16;         /* EWMA throughput, kbps * 16 */
    int stable_up;            /* consecutive segments above up threshold */
    int have_est;
};

/* Ladder in kbps ascending. start_rung is clamped into range. */
void zms_abr_init(struct zms_abr *a, const int *rungs_kbps, int n,
                  int start_rung);

/* Feed one downloaded segment (bytes, duration_ms). `keyframe` is 1 when
 * the segment starts on a keyframe. Returns the rung to request next
 * (== a->cur when no switch is due, or the committed rung after a switch). */
int zms_abr_on_segment(struct zms_abr *a, uint64_t bytes, int64_t dur_ms,
                       int keyframe);

/* 1 when a switch is pending and the next request should be the new rung. */
int zms_abr_switch_pending(const struct zms_abr *a);

#ifdef __cplusplus
}
#endif
#endif /* ZEROOS_DESKTOP_ZMEDIASOURCE_H */
