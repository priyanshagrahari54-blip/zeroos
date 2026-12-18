/* Snapshot manager.  See snapshot.h. */
#include <zeroos/desktop/snapshot.h>

static int sn_bad(void) { return -22; }
static uint32_t sn_len(const char *s) {
    uint32_t n = 0;
    if (!s)
        return 0;
    while (s[n])
        ++n;
    return n;
}
static int sn_bounded_len(const char *s, uint32_t cap, uint32_t *len_out) {
    if (!s || !len_out)
        return -22;
    for (uint32_t i = 0; i < cap; ++i) {
        if (s[i] == 0) {
            *len_out = i;
            return 0;
        }
    }
    return -22;
}
static int sn_slot_name_valid(const char *name) {
    uint32_t len;
    if (sn_bounded_len(name, ZD_UPDATE_SLOT_NAME_MAX, &len) < 0 || !len)
        return 0;
    for (uint32_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.'))
            return 0;
    }
    return 1;
}
static void sn_copy(char *d, uint32_t cap, const char *src) {
    uint32_t i = 0;
    if (!d || !cap)
        return;
    if (!src) {
        d[0] = 0;
        return;
    }
    while (src[i] && i + 1 < cap) {
        d[i] = src[i];
        ++i;
    }
    d[i] = 0;
}
static int sn_eq(const char *a, const char *b) {
    while (*a && *b && *a == *b) {
        ++a;
        ++b;
    }
    return *a == 0 && *b == 0;
}
static int sn_find_idx(const struct zd_snapshots *s, const char *name) {
    int i;
    if (!name)
        return -1;
    for (i = 0; i < ZD_SNAP_MAX; ++i)
        if (s->slots[i].state != ZD_SNAP_EMPTY &&
            sn_eq(s->slots[i].name, name))
            return i;
    return -1;
}
static int sn_inflight(const struct zd_snapshots *s) {
    int i;
    for (i = 0; i < ZD_SNAP_MAX; ++i)
        if (s->slots[i].state == ZD_SNAP_CREATING)
            return i;
    return -1;
}

void zd_snapshots_init(struct zd_snapshots *s,
                       const struct zd_snapshot_ops *ops) {
    int i;
    if (!s)
        return;
    for (i = 0; i < ZD_SNAP_MAX; ++i) {
        s->slots[i].name[0] = 0;
        s->slots[i].state = ZD_SNAP_EMPTY;
        s->slots[i].seq = 0;
        s->slots[i].last_error = 0;
    }
    s->ops = ops ? *ops : (struct zd_snapshot_ops){0};
    s->update_rollback_name[0] = 0;
    s->update_candidate_name[0] = 0;
    s->update_pending = 0;
    s->next_seq = 1;
    s->stats.created = s->stats.create_failed = 0;
    s->stats.restored = s->stats.restore_failed = 0;
    s->stats.discarded = s->stats.prune_rejected = 0;
}

int zd_snapshots_create(struct zd_snapshots *s, const char *name) {
    int i, free_idx = -1;
    if (!s || !name || !name[0] || sn_len(name) >= ZD_SNAP_NAME)
        return sn_bad();
    if (sn_find_idx(s, name) >= 0)
        return -17; /* EEXIST */
    if (sn_inflight(s) >= 0)
        return -16; /* EBUSY: one creation at a time */
    for (i = 0; i < ZD_SNAP_MAX; ++i) {
        if (s->slots[i].state == ZD_SNAP_EMPTY) {
            free_idx = i;
            break;
        }
    }
    if (free_idx < 0) {
        /* capacity: prune the OLDEST READY only */
        int oldest = -1;
        for (i = 0; i < ZD_SNAP_MAX; ++i) {
            if (s->slots[i].state != ZD_SNAP_READY)
                continue;
            if (oldest < 0 || s->slots[i].seq < s->slots[oldest].seq)
                oldest = i;
        }
        if (oldest < 0)
            return -28; /* ENOSPC: only FAILED/CREATING occupy slots */
        if (s->ops.discard) {
            int r = s->ops.discard(s->ops.ctx, s->slots[oldest].name);
            if (r < 0) {
                s->stats.prune_rejected++;
                return r;
            }
        }
        s->slots[oldest].state = ZD_SNAP_EMPTY;
        s->stats.discarded++;
        free_idx = oldest;
    }
    sn_copy(s->slots[free_idx].name, ZD_SNAP_NAME, name);
    s->slots[free_idx].state = ZD_SNAP_CREATING;
    s->slots[free_idx].last_error = 0;
    return 0;
}

int zd_snapshots_create_finish(struct zd_snapshots *s, int err) {
    int idx;
    if (!s)
        return sn_bad();
    idx = sn_inflight(s);
    if (idx < 0)
        return -22; /* nothing in flight */
    if (err < 0) {
        s->slots[idx].state = ZD_SNAP_FAILED;
        s->slots[idx].last_error = -err;
        s->stats.create_failed++;
        return 0;
    }
    if (s->ops.capture) {
        /* documented hook: capture payloads into the hook's storage.
         * A failure marks creation FAILED — never a half-READY slot. */
        int r = s->ops.capture(s->ops.ctx, s->slots[idx].name);
        if (r < 0) {
            s->slots[idx].state = ZD_SNAP_FAILED;
            s->slots[idx].last_error = -r;
            s->stats.create_failed++;
            return r;
        }
    }
    s->slots[idx].state = ZD_SNAP_READY;
    s->slots[idx].seq = s->next_seq++;
    s->stats.created++;
    return 0;
}

struct zd_snapshot *zd_snapshots_find(struct zd_snapshots *s,
                                      const char *name) {
    int idx;
    if (!s || !name)
        return 0;
    idx = sn_find_idx(s, name);
    return idx >= 0 ? &s->slots[idx] : 0;
}

struct zd_snapshot *zd_snapshots_latest_ready(struct zd_snapshots *s) {
    struct zd_snapshot *best = 0;
    int i;
    if (!s)
        return 0;
    for (i = 0; i < ZD_SNAP_MAX; ++i)
        if (s->slots[i].state == ZD_SNAP_READY &&
            (!best || s->slots[i].seq > best->seq))
            best = &s->slots[i];
    return best;
}

uint32_t zd_snapshots_ready_count(const struct zd_snapshots *s) {
    uint32_t n = 0;
    int i;
    if (!s)
        return 0;
    for (i = 0; i < ZD_SNAP_MAX; ++i)
        if (s->slots[i].state == ZD_SNAP_READY)
            ++n;
    return n;
}

int zd_snapshots_restore(struct zd_snapshots *s, const char *name) {
    struct zd_snapshot *t;
    int r;
    if (!s)
        return sn_bad();
    if (sn_inflight(s) >= 0)
        return -16; /* creation in flight */
    if (name)
        t = zd_snapshots_find(s, name);
    else
        t = zd_snapshots_latest_ready(s);
    if (!t)
        return -2;
    if (t->state != ZD_SNAP_READY)
        return -22;
    if (s->ops.restore) {
        r = s->ops.restore(s->ops.ctx, t->name);
        if (r < 0) {
            s->stats.restore_failed++;
            return r;
        }
    }
    s->stats.restored++;
    return 0;
}

int zd_snapshots_discard(struct zd_snapshots *s, const char *name) {
    int idx;
    if (!s || !name)
        return sn_bad();
    if (sn_inflight(s) >= 0)
        return -16;
    idx = sn_find_idx(s, name);
    if (idx < 0)
        return -2;
    if (s->slots[idx].state == ZD_SNAP_CREATING)
        return -22;
    if (s->ops.discard) {
        int r = s->ops.discard(s->ops.ctx, s->slots[idx].name);
        if (r < 0)
            return r;
    }
    s->slots[idx].state = ZD_SNAP_EMPTY;
    s->slots[idx].name[0] = 0;
    s->stats.discarded++;
    return 0;
}

/* ---- persistent A/B update binding (see snapshot.h) ---- */

static void sn_update_clear_pending(struct zd_snapshots *s) {
    s->update_rollback_name[0] = 0;
    s->update_candidate_name[0] = 0;
    s->update_pending = 0;
}

static int sn_update_backend_ready(const struct zd_update_slot_ops *u) {
    return u && u->resolve_slots && u->stage && u->activate && u->rollback &&
           u->abort_staged && u->commit && u->finalize && u->journal_store;
}

static int sn_upd_stage(void *ctx, const uint8_t *payload,
                        uint32_t payload_len) {
    struct zd_snapshots *s = ctx;
    char active[ZD_UPDATE_SLOT_NAME_MAX] = {0};
    char inactive[ZD_UPDATE_SLOT_NAME_MAX] = {0};
    struct zd_update_slot_ops *backend;
    int rc;
    if (!s || !payload || payload_len == 0 ||
        payload_len > ZD_UPDATE_VERIFY_MAX)
        return -22;
    if (!sn_update_backend_ready(&s->ops.update))
        return -95; /* no persistent A/B backend: fail closed */
    if (s->update_pending)
        return -16;
    backend = &s->ops.update;
    rc = backend->resolve_slots(backend->ctx, active, sizeof(active),
                                inactive, sizeof(inactive));
    if (rc < 0)
        return rc;
    if (!sn_slot_name_valid(active) || !sn_slot_name_valid(inactive) ||
        sn_eq(active, inactive))
        return -22;

    /* stage() receives the exact immutable bytes already authenticated by the
     * Ed25519 verifier. Its contract includes readback verification, flush,
     * and durable transaction metadata before returning success. */
    rc = backend->stage(backend->ctx, active, inactive, payload, payload_len);
    if (rc < 0)
        return rc;
    sn_copy(s->update_rollback_name, sizeof(s->update_rollback_name), active);
    sn_copy(s->update_candidate_name, sizeof(s->update_candidate_name),
            inactive);
    s->update_pending = 1;
    return 0;
}

static int sn_upd_activate(void *ctx) {
    struct zd_snapshots *s = ctx;
    if (!s || !s->update_pending || !s->update_candidate_name[0])
        return -2;
    if (!s->ops.update.activate)
        return -95;
    return s->ops.update.activate(s->ops.update.ctx,
                                  s->update_candidate_name);
}

static int sn_upd_abort_staged(void *ctx) {
    struct zd_snapshots *s = ctx;
    int rc;
    if (!s)
        return -22;
    if (!s->ops.update.abort_staged)
        return -95;
    /* The callback must also be safe after reboot, when RAM pending state is
     * empty but the durable backend may still have an unactivated candidate. */
    rc = s->ops.update.abort_staged(s->ops.update.ctx);
    if (rc == 0)
        sn_update_clear_pending(s);
    return rc;
}

static int sn_upd_rollback(void *ctx) {
    struct zd_snapshots *s = ctx;
    int rc;
    if (!s)
        return -22;
    if (!s->ops.update.rollback)
        return -95;
    /* Do not require the RAM-only pending flag: the backend owns durable
     * old/new slot identity and must make this recovery operation idempotent. */
    rc = s->ops.update.rollback(s->ops.update.ctx);
    if (rc == 0)
        sn_update_clear_pending(s);
    return rc;
}

static int sn_upd_commit(void *ctx) {
    struct zd_snapshots *s = ctx;
    int rc;
    if (!s || !s->update_pending || !s->update_candidate_name[0])
        return -2;
    if (!s->ops.update.commit)
        return -95;
    rc = s->ops.update.commit(s->ops.update.ctx,
                              s->update_candidate_name);
    /* Keep the local pending marker until DONE is durable and finalize runs. */
    return rc;
}

static int sn_upd_finalize(void *ctx) {
    struct zd_snapshots *s = ctx;
    int rc;
    if (!s)
        return -22;
    if (!s->ops.update.finalize)
        return -95;
    /* Must also work after reboot with no volatile names/pending flag. */
    rc = s->ops.update.finalize(s->ops.update.ctx);
    if (rc == 0)
        sn_update_clear_pending(s);
    return rc;
}

static int sn_upd_journal_store(void *ctx, const uint8_t *record,
                                uint32_t record_len) {
    struct zd_snapshots *s = ctx;
    if (!s || !record)
        return -22;
    if (!s->ops.update.journal_store)
        return -95;
    return s->ops.update.journal_store(s->ops.update.ctx, record, record_len);
}

int zd_snapshots_bind_update(struct zd_snapshots *s,
                             struct zd_update_ops *out) {
    if (!s || !out)
        return -22;
    *out = (struct zd_update_ops){0};
    out->stage_apply = sn_upd_stage;
    out->activate = sn_upd_activate;
    out->rollback = sn_upd_rollback;
    out->commit = sn_upd_commit;
    out->finalize = sn_upd_finalize;
    out->abort_staged = sn_upd_abort_staged;
    out->journal_store = sn_upd_journal_store;
    out->ctx = s;
    return 0;
}
