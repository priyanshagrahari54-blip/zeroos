/* Transactional update core (Stage 5 part B / ARCHITECTURE section 20).
 * Pipeline: download -> verify -> stage -> preflight -> activate ->
 * health check -> commit, with rollback on any post-verify failure.
 * Step-driven (no polling): the shell feeds completion/failure events.
 * Hooks are injected; nothing fabricates success.  Host-testable. */
#ifndef ZEROOS_DESKTOP_UPDATE_H
#define ZEROOS_DESKTOP_UPDATE_H

#include <stdint.h>
#include <zeroos/desktop/update_journal_format.h>

#define ZD_UPDATE_VERIFY_MAX 4096u
#define ZD_UPDATE_PUBLIC_KEY_LEN 32u
#define ZD_UPDATE_SIGNATURE_LEN 64u
#define ZD_UPDATE_SIGNED_MESSAGE_MAX 4148u

enum zd_update_state {
    ZD_UPD_IDLE = 0,
    ZD_UPD_DOWNLOADING,
    ZD_UPD_VERIFYING,
    ZD_UPD_STAGING,
    ZD_UPD_PREFLIGHT,
    ZD_UPD_ACTIVATING,
    ZD_UPD_HEALTH_CHECK,
    ZD_UPD_COMMITTING,
    ZD_UPD_DONE,
    ZD_UPD_ROLLING_BACK,
    ZD_UPD_FAILED,
    ZD_UPD_STATE_COUNT
};

enum zd_update_event {
    ZD_UPD_EV_START = 0,     /* begin: -> DOWNLOADING */
    ZD_UPD_EV_DOWNLOAD_OK,
    ZD_UPD_EV_DOWNLOAD_FAIL,
    ZD_UPD_EV_VERIFY_OK,
    ZD_UPD_EV_VERIFY_FAIL,   /* nothing activated; -> FAILED */
    ZD_UPD_EV_STAGE_OK,
    ZD_UPD_EV_PREFLIGHT_OK,
    ZD_UPD_EV_PREFLIGHT_FAIL,
    ZD_UPD_EV_ACTIVATE_OK,
    ZD_UPD_EV_ACTIVATE_FAIL,
    ZD_UPD_EV_HEALTH_OK,
    ZD_UPD_EV_HEALTH_FAIL,   /* -> ROLLING_BACK */
    ZD_UPD_EV_COMMIT_OK,
    ZD_UPD_EV_ROLLBACK_DONE,
    ZD_UPD_EV_CANCEL          /* allowed before ACTIVATING only */
};

/* Side-effect hooks (all optional for state-machine unit tests). Production
 * update integration must provide stage/activate/rollback/commit/finalize and
 * a durable journal_store. stage_apply consumes the exact verified bytes;
 * abort_staged idempotently discards an unactivated candidate. commit retains
 * rollback data until DONE is durable, then finalize idempotently retires it.
 * The journal is checkpointed on accepted transitions, including intent
 * states before the next operation can run. */
struct zd_update_ops {
    int (*stage_apply)(void *ctx, const uint8_t *payload,
                       uint32_t payload_len); /* persist exact verified bytes */
    int (*activate)(void *ctx);         /* atomically select candidate slot */
    int (*rollback)(void *ctx);         /* idempotently restore previous slot */
    int (*commit)(void *ctx);           /* mark candidate healthy; keep recovery */
    int (*finalize)(void *ctx);         /* retire recovery data after DONE is durable */
    int (*abort_staged)(void *ctx);     /* discard candidate before activation */
    int (*journal_store)(void *ctx, const uint8_t *record,
                         uint32_t record_len); /* durable atomic record write */
    void *ctx;
};

struct zd_update {
    int state;                          /* enum zd_update_state */
    struct zd_update_ops ops;
    char version[32];                   /* target version label */
    uint32_t seq;                       /* transitions applied */
    uint8_t trust_public_key[32];       /* provisioned by boot policy */
    uint8_t trust_key_set;
    uint8_t payload_verified;
    /* A journal I/O error makes durability indeterminate. No new update may
     * begin until rollback completes durably or a fresh object recovers the
     * persisted checkpoint. */
    uint8_t recovery_required;
    uint32_t verified_payload_len;
    uint8_t verified_payload[ZD_UPDATE_VERIFY_MAX];
    struct {
        uint32_t started, committed, rollbacks, verify_failures,
                 health_failures, rejected_events, cancels;
    } stats;
};

void zd_update_init(struct zd_update *u, const struct zd_update_ops *ops);
int zd_update_set_trust_key(struct zd_update *u, const uint8_t public_key[32]);
int zd_update_begin(struct zd_update *u, const char *version);

/* Canonical envelope authenticated by Ed25519: domain separator, version
 * length+bytes, payload length (little-endian u32), then exact payload.
 * The encoder is public so release tooling signs the same bytes as the OS. */
int zd_update_signed_message_encode(const char *version,
                                   const uint8_t *payload,
                                   uint32_t payload_len, uint8_t *out,
                                   uint32_t out_cap, uint32_t *out_len);

/* Must be called in VERIFYING for the active version. Caller-owned payload
 * and signature are snapshotted before verification; on success VERIFY_OK
 * and stage_apply use that same authenticated payload snapshot. Calls on the
 * update object must be externally serialized, and input buffers must not
 * overlap the update object. */
int zd_update_verify_signed_payload(
    struct zd_update *u, const char *version, const uint8_t *payload,
    uint32_t payload_len,
    const uint8_t signature[ZD_UPDATE_SIGNATURE_LEN]);

/* Fixed-size little-endian checkpoint record with CRC-32/IEEE for torn-write
 * detection (not authentication). journal_store must atomically replace the
 * previous record (for example with dual records plus generation/CRC) and
 * call recover before resuming work. Recovery discards unactivated staged
 * data and retries rollback for any possibly activated state; it never resumes
 * from an unverified in-memory payload offset. */
int zd_update_journal_encode(const struct zd_update *u, uint8_t *out,
                             uint32_t out_cap, uint32_t *out_len);
int zd_update_journal_recover(struct zd_update *u, const uint8_t *record,
                               uint32_t record_len);
int zd_update_journal_save(
    const struct zd_update *u,
    int (*store)(void *ctx, const uint8_t *record, uint32_t record_len),
    void *ctx);
/* Feed one pipeline event; returns 0 on accepted transition,
 * -22 (EINVAL) invalid event for current state, -16 (EBUSY) if a
 * lifecycle is already running where applicable. Hook and journal-store
 * errors propagate. A checkpoint I/O error latches recovery_required and
 * blocks new work until a durable rollback finishes; otherwise the caller must
 * create a fresh object and recover the persisted record before starting.
 * Initialization itself does not read storage or establish that it is safe. */
int zd_update_event(struct zd_update *u, int event);
int zd_update_state(const struct zd_update *u);
/* Optional symmetric AEAD integrity helper. It remains useful for encrypted
 * transfer but is NOT a signature/trust proof and does not unlock VERIFY_OK;
 * use zd_update_verify_signed_payload for update authorization. 0 = intact,
 * -3 = tampered/wrong key/version, -22 = bad args/oversize (4 KiB bound). */
int zd_update_verify_payload(const uint8_t key[32], const uint8_t nonce[12],
                             const char *version, const uint8_t *payload,
                             uint32_t payload_len, const uint8_t tag[16]);
const char *zd_update_state_name(const struct zd_update *u);
int zd_update_can_cancel(const struct zd_update *u);

#endif /* ZEROOS_DESKTOP_UPDATE_H */
