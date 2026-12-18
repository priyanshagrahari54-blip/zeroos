/* Transactional update core (Stage 5 part B / ARCHITECTURE section 20).
 * Pipeline: download -> verify -> stage -> preflight -> activate ->
 * health check -> commit, with rollback on any post-verify failure.
 * Step-driven (no polling): the shell feeds completion/failure events.
 * Hooks are injected; nothing fabricates success.  Host-testable. */
#ifndef ZEROOS_DESKTOP_UPDATE_H
#define ZEROOS_DESKTOP_UPDATE_H

#include <stdint.h>
#include <zeroos/desktop/trust.h>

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

/* Side-effect hooks (all optional; run during the transition). */
struct zd_update_ops {
    int (*stage_apply)(void *ctx);      /* write payload to staging */
    int (*activate)(void *ctx);         /* flip to new A/B slot */
    int (*rollback)(void *ctx);         /* restore previous slot */
    int (*commit)(void *ctx);           /* mark new slot good */
    void *ctx;
};

struct zd_update {
    int state;                          /* enum zd_update_state */
    struct zd_update_ops ops;
    char version[32];                   /* target version label */
    uint32_t seq;                       /* transitions applied */
    /* Optional trust store: when bound, an update may only reach STAGING
     * after zd_update_authorize() has accepted a signed manifest for this
     * version and artifact digest. Without an authorization the
     * ZD_UPD_EV_VERIFY_OK transition is refused and the lifecycle fails. */
    struct zd_trust *trust;
    uint8_t authorized;                 /* signed manifest accepted */
    uint8_t auth_digest[32];            /* digest the authorization binds */
    uint32_t auth_sequence;             /* manifest sequence accepted */
    struct {
        uint32_t started, committed, rollbacks, verify_failures,
                 health_failures, rejected_events, cancels,
                 signature_rejections;
    } stats;
};

void zd_update_init(struct zd_update *u, const struct zd_update_ops *ops);
int zd_update_begin(struct zd_update *u, const char *version);
/* Feed one pipeline event; returns 0 on accepted transition,
 * -22 (EINVAL) invalid event for current state, -16 (EBUSY) if a
 * lifecycle is already running where applicable, hook <0 propagates
 * (mapped to FAILED/ROLLING_BACK per stage). */
int zd_update_event(struct zd_update *u, int event);
int zd_update_state(const struct zd_update *u);
/* Payload integrity verification for the VERIFYING stage: AEAD
 * (ChaCha20-Poly1305) with a producer-supplied 12-byte nonce and the
 * injected 32-byte update key; version string is bound as AAD so a
 * bundle cannot be replayed across versions.  0 = intact, -3 = tampered
 * or wrong key/version, -22 = bad args/oversize (bounded to 4 KiB —
 * larger payloads are chunk-verified by the fetcher). */
#define ZD_UPDATE_VERIFY_MAX 4096u
/* Bind a trust store for signed-update enforcement (NULL unbinds). */
int zd_update_bind_trust(struct zd_update *u, struct zd_trust *trust);
/* Present a signed update manifest for the version currently being updated.
 * The manifest's signed descriptor must be the canonical update descriptor
 * for `u->version` and `version_code`, and its digest must equal
 * `artifact_digest` (SHA-256 of the plaintext update payload). Returns 0 on
 * acceptance (recording the authorization), or -22/-3/-4/-5 mapped from the
 * trust layer; a rejected manifest leaves no authorization and the VERIFYING
 * stage will fail closed. */
int zd_update_authorize(struct zd_update *u,
                        const struct zeroos_verify_manifest_ref *manifest,
                        uint32_t version_code,
                        const uint8_t artifact_digest[32]);
int zd_update_verify_payload(const uint8_t key[32], const uint8_t nonce[12],
                             const char *version, const uint8_t *payload,
                             uint32_t payload_len, const uint8_t tag[16]);
const char *zd_update_state_name(const struct zd_update *u);
int zd_update_can_cancel(const struct zd_update *u);

#endif /* ZEROOS_DESKTOP_UPDATE_H */
