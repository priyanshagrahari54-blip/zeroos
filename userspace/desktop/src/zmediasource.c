/* zmediasource.c - MediaSource/SourceBuffer + ABR controller. */
#include "zeroos/desktop/zmediasource.h"

/* ---- SourceBuffer: merged time ranges with byte accounting ---- */
/* Ranges stay sorted by start_ms and non-overlapping (adjacent merged).
 * `bytes` is per-range memory accounting; splits share it by duration. */

void zms_sb_init(struct zms_sourcebuffer *sb, uint64_t mem_limit)
{
    int i;
    if (!sb) return;
    sb->mem_used = 0;
    sb->mem_limit = mem_limit ? mem_limit : 16u * 1024u * 1024u;
    sb->nranges = 0;
    for (i = 0; i < ZMS_MAX_RANGES; i++) {
        sb->ranges[i].start_ms = 0;
        sb->ranges[i].end_ms = 0;
    }
}

static void evict_oldest(struct zms_sourcebuffer *sb)
{
    int i;
    if (sb->nranges <= 0) return;
    sb->mem_used -= sb->ranges[0].bytes;
    for (i = 1; i < sb->nranges; i++)
        sb->ranges[i - 1] = sb->ranges[i];
    sb->nranges--;
}

int zms_sb_append(struct zms_sourcebuffer *sb, int64_t start_ms,
                  int64_t end_ms, uint64_t bytes)
{
    struct zms_range merged;
    int i, lo, hi;

    if (!sb || end_ms <= start_ms) return -ZMS_EINVAL;
    if (bytes > sb->mem_limit) return -ZMS_ENOSPC;

    merged.start_ms = start_ms;
    merged.end_ms = end_ms;
    merged.bytes = bytes;

    /* collect overlapping or adjacent ranges into merged */
    lo = 0;
    hi = sb->nranges;
    for (i = 0; i < sb->nranges; i++) {
        struct zms_range *r = &sb->ranges[i];
        if (r->end_ms < merged.start_ms) { lo = i + 1; continue; }
        if (r->start_ms > merged.end_ms) { hi = i; break; }
    }
    /* ranges[lo..hi) overlap/are adjacent; fold them in */
    {
        struct zms_range acc = merged;
        int keep_lo = lo, keep_hi = hi;
        for (i = lo; i < hi; i++) {
            if (sb->ranges[i].start_ms < acc.start_ms)
                acc.start_ms = sb->ranges[i].start_ms;
            if (sb->ranges[i].end_ms > acc.end_ms)
                acc.end_ms = sb->ranges[i].end_ms;
            acc.bytes += sb->ranges[i].bytes;
        }
        /* place acc at index lo; move the tail backwards so the copy
         * never clobbers a source element (lo == hi shifts right) */
        {
            int tail = sb->nranges - keep_hi;
            for (i = tail - 1; i >= 0; i--)
                sb->ranges[lo + 1 + i] = sb->ranges[keep_hi + i];
            sb->ranges[lo] = acc;
            sb->nranges = lo + 1 + tail;
        }
        (void)keep_lo;
    }

    sb->mem_used += bytes;
    while (sb->mem_used > sb->mem_limit && sb->nranges > 1)
        evict_oldest(sb);
    if (sb->mem_used > sb->mem_limit) {
        /* one merged range alone over budget: drop the append */
        sb->mem_used -= bytes;
        return -ZMS_ENOSPC;
    }
    return 0;
}

int zms_sb_remove(struct zms_sourcebuffer *sb, int64_t start_ms,
                  int64_t end_ms)
{
    int i;

    if (!sb || end_ms <= start_ms) return -ZMS_EINVAL;
    for (i = 0; i < sb->nranges; i++) {
        struct zms_range r = sb->ranges[i];
        if (r.end_ms <= start_ms || r.start_ms >= end_ms) continue;
        /* overlap: replace r with up to two pieces */
        {
            struct zms_range left = r, right = r;
            int has_l = r.start_ms < start_ms, has_r = r.end_ms > end_ms;
            int64_t dur = r.end_ms - r.start_ms;
            if (has_l) {
                left.end_ms = start_ms;
                left.bytes = (uint64_t)((r.bytes * (uint64_t)(left.end_ms - left.start_ms)) /
                                        (uint64_t)dur);
            }
            if (has_r) {
                right.start_ms = end_ms;
                right.bytes = (uint64_t)((r.bytes * (uint64_t)(right.end_ms - right.start_ms)) /
                                         (uint64_t)dur);
            }
            sb->mem_used -= r.bytes;
            if (has_l && has_r) {
                if (sb->nranges + 1 > ZMS_MAX_RANGES) {
                    /* keep the larger piece; drop the smaller */
                    if (left.bytes >= right.bytes) {
                        sb->ranges[i] = left;
                        sb->mem_used += left.bytes;
                    } else {
                        sb->ranges[i] = right;
                        sb->mem_used += right.bytes;
                    }
                } else {
                    int j;
                    for (j = sb->nranges; j > i + 1; j--)
                        sb->ranges[j] = sb->ranges[j - 1];
                    sb->ranges[i] = left;
                    sb->ranges[i + 1] = right;
                    sb->nranges++;
                    sb->mem_used += left.bytes + right.bytes;
                }
            } else if (has_l) {
                sb->ranges[i] = left;
                sb->mem_used += left.bytes;
            } else if (has_r) {
                sb->ranges[i] = right;
                sb->mem_used += right.bytes;
            } else {
                int j;
                for (j = i; j < sb->nranges - 1; j++)
                    sb->ranges[j] = sb->ranges[j + 1];
                sb->nranges--;
                i--;
            }
        }
    }
    return 0;
}

int zms_sb_buffered(const struct zms_sourcebuffer *sb,
                    struct zms_range *out, int cap)
{
    int i, n;

    if (!sb || !out || cap <= 0) return -ZMS_EINVAL;
    n = sb->nranges < cap ? sb->nranges : cap;
    for (i = 0; i < n; i++)
        out[i] = sb->ranges[i];
    return n;
}

/* ---- ABR controller ---- */

void zms_abr_init(struct zms_abr *a, const int *rungs_kbps, int n,
                  int start_rung)
{
    int i;
    if (!a || !rungs_kbps || n <= 0) return;
    if (n > ZMS_MAX_RUNGS) n = ZMS_MAX_RUNGS;
    for (i = 0; i < n; i++)
        a->rungs[i] = rungs_kbps[i];
    a->nrungs = n;
    if (start_rung < 0) start_rung = 0;
    if (start_rung >= n) start_rung = n - 1;
    a->cur = start_rung;
    a->want = start_rung;
    a->est_x16 = 0;
    a->stable_up = 0;
    a->have_est = 0;
}

int zms_abr_switch_pending(const struct zms_abr *a)
{
    return a && a->want != a->cur;
}

int zms_abr_on_segment(struct zms_abr *a, uint64_t bytes, int64_t dur_ms,
                       int keyframe)
{
    uint64_t t_x16, bw_x16;
    int target = 0, i;

    if (!a || dur_ms <= 0 || a->nrungs <= 0) return -ZMS_EINVAL;

    /* segment throughput, kbps * 16 (kbps = bytes*8/dur_ms) */
    t_x16 = (bytes * 8ull * 16ull) / (uint64_t)dur_ms;
    if (!a->have_est) {
        a->est_x16 = (uint32_t)t_x16;
        a->have_est = 1;
    } else {
        /* EWMA 3/4 old + 1/4 new */
        bw_x16 = ((uint64_t)a->est_x16 * 3ull + t_x16) / 4ull;
        a->est_x16 = (uint32_t)bw_x16;
    }

    /* target = highest rung at or below 75% of the estimate */
    bw_x16 = (uint64_t)a->est_x16 * 3ull; /* compare rung*64 <= est*3 */
    for (i = 0; i < a->nrungs; i++) {
        if ((uint64_t)a->rungs[i] * 64ull <= bw_x16)
            target = i;
    }

    if (target < a->cur) {
        /* step-down: immediate request; commit at this segment if it
         * starts on a keyframe */
        a->want = target;
        a->stable_up = 0;
    } else if (target > a->cur) {
        /* step-up: hysteretic - 3 stable segments, then keyframe commit */
        if (a->stable_up < 3) a->stable_up++;
        if (a->stable_up >= 3) a->want = target;
    } else {
        a->want = target;
        a->stable_up = 0;
    }

    if (keyframe && a->want != a->cur) {
        a->cur = a->want;
        a->stable_up = 0;
    }
    return a->cur;
}
