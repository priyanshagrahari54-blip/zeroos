/* User-data snapshot manager (Stage 5 part B).
 * Bounded registry of named snapshot points with explicit lifecycle:
 * CREATING -> READY, or FAILED (never half-registered).  Restore
 * applies the newest READY snapshot older than the current state;
 * creation beyond capacity prunes the oldest READY snapshot only after
 * its hook confirms the prune.  Hook-driven, host-testable. */
#ifndef ZEROOS_DESKTOP_SNAPSHOT_H
#define ZEROOS_DESKTOP_SNAPSHOT_H

#include <stdint.h>
#include <zeroos/desktop/update.h>

#define ZD_SNAP_MAX 8
#define ZD_SNAP_NAME 32

enum zd_snap_state {
    ZD_SNAP_EMPTY = 0,
    ZD_SNAP_CREATING,
    ZD_SNAP_READY,
    ZD_SNAP_FAILED
};

#define ZD_UPDATE_SLOT_NAME_MAX 32u

struct zd_update_slot_ops {
    /* Platform A/B backend. resolve_slots() reports distinct active/inactive
     * identifiers. stage() must write/read-back-verify the exact payload to
     * the inactive slot, flush it, and durably record the old/new slot identity
     * before returning success. activate() atomically selects the candidate.
     * rollback() is idempotent and uses durable metadata, including after boot.
     * abort_staged() removes an unactivated candidate. commit() marks the new
     * slot healthy but retains rollback metadata. finalize() retires it only
     * after DONE is durable and is idempotent across reboot. journal_store()
     * atomically replaces the fixed update checkpoint record. */
    int (*resolve_slots)(void *ctx, char *active_slot, uint32_t active_cap,
                         char *inactive_slot, uint32_t inactive_cap);
    int (*stage)(void *ctx, const char *previous_slot,
                 const char *candidate_slot, const uint8_t *payload,
                 uint32_t payload_len);
    int (*activate)(void *ctx, const char *candidate_slot);
    int (*rollback)(void *ctx);
    int (*abort_staged)(void *ctx);
    int (*commit)(void *ctx, const char *candidate_slot);
    int (*finalize)(void *ctx);
    int (*journal_store)(void *ctx, const uint8_t *record,
                         uint32_t record_len);
    void *ctx;
};

struct zd_snapshot_ops {
    /* capture/restore payloads into the hook's own storage */
    int (*capture)(void *ctx, const char *name);
    int (*restore)(void *ctx, const char *name);
    int (*discard)(void *ctx, const char *name);
    void *ctx;
    struct zd_update_slot_ops update;
};

struct zd_snapshot {
    char name[ZD_SNAP_NAME];
    int state;                  /* enum zd_snap_state */
    uint32_t seq;               /* creation order stamp */
    int last_error;             /* hook errno for FAILED entries */
};

struct zd_snapshots {
    struct zd_snapshot slots[ZD_SNAP_MAX];
    struct zd_snapshot_ops ops;
    char update_rollback_name[ZD_SNAP_NAME]; /* previous active A/B slot */
    char update_candidate_name[ZD_SNAP_NAME];
    uint8_t update_pending;
    uint32_t next_seq;
    struct {
        uint32_t created, create_failed, restored, restore_failed,
                 discarded, prune_rejected;
    } stats;
};

void zd_snapshots_init(struct zd_snapshots *s,
                       const struct zd_snapshot_ops *ops);
/* Begin creation: reserves a slot in CREATING state; capacity prunes
 * the oldest READY via discard hook (hook failure -> -errno, no
 * prune).  Returns 0 and fills *name_out-style slot via created seq. */
int zd_snapshots_create(struct zd_snapshots *s, const char *name);
/* Finish (0) or fail (errno) the in-flight creation. */
int zd_snapshots_create_finish(struct zd_snapshots *s, int err);
/* Restore the newest READY snapshot (name optional selector: NULL =
 * newest).  Hook error -> -errno counted, state kept READY (retryable). */
int zd_snapshots_restore(struct zd_snapshots *s, const char *name);
int zd_snapshots_discard(struct zd_snapshots *s, const char *name);
struct zd_snapshot *zd_snapshots_find(struct zd_snapshots *s,
                                      const char *name);
struct zd_snapshot *zd_snapshots_latest_ready(struct zd_snapshots *s);
uint32_t zd_snapshots_ready_count(const struct zd_snapshots *s);

/* Bind the update lifecycle to a platform-provided persistent A/B writer.
 * This glue forwards the immutable authenticated payload to stage(), wires
 * activate/rollback/commit/abort and the durable update journal, and refuses
 * to start when mandatory backend callbacks are absent. It does not implement
 * block-device slot storage itself; a platform backend is still required. */
int zd_snapshots_bind_update(struct zd_snapshots *s,
                             struct zd_update_ops *out);

#endif /* ZEROOS_DESKTOP_SNAPSHOT_H */
