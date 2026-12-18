/* Transactional update state machine.  See update.h; pipeline matches
 * ARCHITECTURE section 20.  Transitions are atomic: a hook failure
 * moves the machine to FAILED or ROLLING_BACK in one step, never a
 * half-applied intermediate. */
#include <zeroos/desktop/update.h>
#include "crypto.h"

static const char *state_names[] = {
    "idle", "downloading", "verifying", "staging", "preflight",
    "activating", "health", "committing", "done", "rolling_back",
    "failed"
};

static const uint8_t update_domain[] = "ZEROOS-UPDATE-V1";
enum { UPD_DOMAIN_LEN = sizeof(update_domain) - 1u };

static void upd_zero(void *p, uint32_t n) {
    volatile uint8_t *b = (volatile uint8_t *)p;
    uint32_t i;
    for (i = 0; i < n; ++i)
        b[i] = 0;
}

static void upd_clear_payload(struct zd_update *u) {
    if (!u)
        return;
    upd_zero(u->verified_payload, sizeof(u->verified_payload));
    u->verified_payload_len = 0;
    u->payload_verified = 0;
}

static int upd_checkpoint(struct zd_update *u);

static int upd_bounded_len(const char *s, uint32_t cap, uint32_t *len_out) {
    uint32_t i;
    if (!s || !len_out)
        return -22;
    for (i = 0; i < cap; ++i) {
        if (s[i] == 0) {
            *len_out = i;
            return 0;
        }
    }
    return -22;
}

void zd_update_init(struct zd_update *u, const struct zd_update_ops *ops) {
    if (!u)
        return;
    upd_zero(u, (uint32_t)sizeof(*u));
    u->state = ZD_UPD_IDLE;
    u->ops = ops ? *ops : (struct zd_update_ops){0};
}

int zd_update_set_trust_key(struct zd_update *u, const uint8_t public_key[32]) {
    if (!u || !public_key)
        return -22;
    if (u->state != ZD_UPD_IDLE && u->state != ZD_UPD_DONE &&
        u->state != ZD_UPD_FAILED)
        return -16;
    if (!zeroos_ed25519_public_key_valid(public_key))
        return -22;
    if (u->trust_key_set) {
        uint8_t diff = 0;
        for (uint32_t i = 0; i < 32; ++i)
            diff |= (uint8_t)(u->trust_public_key[i] ^ public_key[i]);
        return diff == 0 ? 0 : -16; /* rotation needs a fresh policy context */
    }
    for (uint32_t i = 0; i < 32; ++i)
        u->trust_public_key[i] = public_key[i];
    u->trust_key_set = 1;
    return 0;
}

int zd_update_signed_message_encode(const char *version,
                                   const uint8_t *payload,
                                   uint32_t payload_len, uint8_t *out,
                                   uint32_t out_cap, uint32_t *out_len) {
    uint32_t version_len, needed, pos = 0, i;
    if (out_len)
        *out_len = 0;
    if (!version || !payload || payload_len == 0 ||
        payload_len > ZD_UPDATE_VERIFY_MAX || !out || !out_len)
        return -22;
    if (upd_bounded_len(version, 32u, &version_len) < 0 ||
        version_len == 0 || version_len >= 32u)
        return -22;
    needed = UPD_DOMAIN_LEN + 1u + version_len + 4u + payload_len;
    if (needed > ZD_UPDATE_SIGNED_MESSAGE_MAX || out_cap < needed)
        return -28;

    for (i = 0; i < UPD_DOMAIN_LEN; ++i)
        out[pos++] = update_domain[i];
    out[pos++] = (uint8_t)version_len;
    for (i = 0; i < version_len; ++i)
        out[pos++] = (uint8_t)version[i];
    out[pos++] = (uint8_t)payload_len;
    out[pos++] = (uint8_t)(payload_len >> 8);
    out[pos++] = (uint8_t)(payload_len >> 16);
    out[pos++] = (uint8_t)(payload_len >> 24);
    for (i = 0; i < payload_len; ++i)
        out[pos++] = payload[i];
    if (pos != needed)
        return -22;
    *out_len = pos;
    return 0;
}

int zd_update_verify_signed_payload(
    struct zd_update *u, const char *version, const uint8_t *payload,
    uint32_t payload_len, const uint8_t signature[ZD_UPDATE_SIGNATURE_LEN]) {
    uint8_t message[ZD_UPDATE_SIGNED_MESSAGE_MAX];
    uint8_t signature_copy[ZD_UPDATE_SIGNATURE_LEN];
    uint32_t message_len = 0, version_len, stored_version_len;
    int rc;

    if (!u || u->state != ZD_UPD_VERIFYING)
        return -22;
    /* A failed second attempt must not leave a previous accepted payload
     * available for VERIFY_OK. */
    upd_clear_payload(u);
    if (!u->trust_key_set)
        return -13; /* EACCES: no provisioned verification key */
    if (!version || !payload || !signature || payload_len == 0 ||
        payload_len > ZD_UPDATE_VERIFY_MAX ||
        upd_bounded_len(version, 32u, &version_len) < 0 ||
        version_len == 0 || version_len >= 32u ||
        upd_bounded_len(u->version, sizeof(u->version),
                        &stored_version_len) < 0 ||
        stored_version_len != version_len)
        return -22;
    for (uint32_t i = 0; i < version_len; ++i)
        if (version[i] != u->version[i])
            return -22;

    /* Capture caller-controlled bytes before verification. Never re-read the
     * input after the signature check: a concurrent writer could otherwise
     * replace verified bytes with different bytes before staging. */
    for (uint32_t i = 0; i < payload_len; ++i)
        u->verified_payload[i] = payload[i];
    for (uint32_t i = 0; i < sizeof(signature_copy); ++i)
        signature_copy[i] = signature[i];
    rc = zd_update_signed_message_encode(u->version, u->verified_payload,
                                         payload_len, message, sizeof(message),
                                         &message_len);
    if (rc < 0) {
        upd_zero(message, sizeof(message));
        upd_zero(signature_copy, sizeof(signature_copy));
        upd_clear_payload(u);
        return rc;
    }
    rc = zeroos_ed25519_verify(signature_copy, message, message_len,
                               u->trust_public_key);
    upd_zero(message, sizeof(message));
    upd_zero(signature_copy, sizeof(signature_copy));
    if (rc != ZCRYPTO_OK) {
        upd_clear_payload(u);
        return -3;
    }

    u->verified_payload_len = payload_len;
    u->payload_verified = 1;
    return 0;
}

static const uint8_t update_journal_magic[8] = {
    'Z', 'U', 'P', 'D', 'J', 'N', 'L', '1'
};

enum {
    UPD_JOURNAL_FORMAT_OFF = 8,
    UPD_JOURNAL_STATE_OFF = 12,
    UPD_JOURNAL_SEQ_OFF = 16,
    UPD_JOURNAL_VERSION_OFF = 20,
    UPD_JOURNAL_CRC_OFF = 52
};

static uint32_t upd_crc32(const uint8_t *data, uint32_t len) {
    uint32_t crc = 0xffffffffu;
    for (uint32_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (uint32_t bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

static void upd_put32(uint8_t *out, uint32_t value) {
    out[0] = (uint8_t)value;
    out[1] = (uint8_t)(value >> 8);
    out[2] = (uint8_t)(value >> 16);
    out[3] = (uint8_t)(value >> 24);
}

static uint32_t upd_get32(const uint8_t *in) {
    return (uint32_t)in[0] | ((uint32_t)in[1] << 8) |
           ((uint32_t)in[2] << 16) | ((uint32_t)in[3] << 24);
}

int zd_update_journal_encode(const struct zd_update *u, uint8_t *out,
                             uint32_t out_cap, uint32_t *out_len) {
    uint32_t version_len;
    if (out_len)
        *out_len = 0;
    if (!u || !out || !out_len || u->state < ZD_UPD_IDLE ||
        u->state >= ZD_UPD_STATE_COUNT)
        return -22;
    if (out_cap < ZD_UPDATE_JOURNAL_SIZE)
        return -28;
    if (upd_bounded_len(u->version, sizeof(u->version), &version_len) < 0 ||
        (u->state != ZD_UPD_IDLE && version_len == 0))
        return -22;

    upd_zero(out, ZD_UPDATE_JOURNAL_SIZE);
    for (uint32_t i = 0; i < sizeof(update_journal_magic); ++i)
        out[i] = update_journal_magic[i];
    upd_put32(out + UPD_JOURNAL_FORMAT_OFF, ZD_UPDATE_JOURNAL_FORMAT);
    upd_put32(out + UPD_JOURNAL_STATE_OFF, (uint32_t)u->state);
    upd_put32(out + UPD_JOURNAL_SEQ_OFF, u->seq);
    for (uint32_t i = 0; i <= version_len; ++i)
        out[UPD_JOURNAL_VERSION_OFF + i] = (uint8_t)u->version[i];
    upd_put32(out + UPD_JOURNAL_CRC_OFF,
              upd_crc32(out, UPD_JOURNAL_CRC_OFF));
    *out_len = ZD_UPDATE_JOURNAL_SIZE;
    return 0;
}

int zd_update_journal_recover(struct zd_update *u, const uint8_t *record,
                               uint32_t record_len) {
    uint32_t state, version_len;
    int rc;
    if (!u || !record || record_len != ZD_UPDATE_JOURNAL_SIZE)
        return -22;
    if (u->state != ZD_UPD_IDLE)
        return -16;
    for (uint32_t i = 0; i < sizeof(update_journal_magic); ++i)
        if (record[i] != update_journal_magic[i])
            return -3;
    if (upd_get32(record + UPD_JOURNAL_FORMAT_OFF) !=
            ZD_UPDATE_JOURNAL_FORMAT ||
        upd_get32(record + UPD_JOURNAL_CRC_OFF) !=
            upd_crc32(record, UPD_JOURNAL_CRC_OFF))
        return -3;
    state = upd_get32(record + UPD_JOURNAL_STATE_OFF);
    if (state >= ZD_UPD_STATE_COUNT)
        return -3;
    if (upd_bounded_len((const char *)(record + UPD_JOURNAL_VERSION_OFF),
                        32u, &version_len) < 0 ||
        (state != ZD_UPD_IDLE && version_len == 0))
        return -3;
    for (uint32_t i = UPD_JOURNAL_VERSION_OFF + version_len + 1u;
         i < UPD_JOURNAL_CRC_OFF; ++i)
        if (record[i] != 0)
            return -3; /* reject non-canonical reserved/version tail bytes */

    u->state = (int)state;
    u->seq = upd_get32(record + UPD_JOURNAL_SEQ_OFF);
    for (uint32_t i = 0; i < sizeof(u->version); ++i)
        u->version[i] = (char)record[UPD_JOURNAL_VERSION_OFF + i];
    upd_clear_payload(u); /* authenticated bytes never survive a reboot */

    switch (state) {
    case ZD_UPD_DOWNLOADING:
    case ZD_UPD_VERIFYING:
        /* Nothing was activated or staged. Do not resume a partial download. */
        u->state = ZD_UPD_FAILED;
        if (u->seq != 0xffffffffu)
            u->seq++;
        return upd_checkpoint(u);
    case ZD_UPD_STAGING:
    case ZD_UPD_PREFLIGHT:
        /* The previous record is an intent checkpoint written before staging.
         * A power cut may have left candidate bytes/metadata behind, so ask
         * the backend to discard the inactive slot before reporting failure. */
        u->state = ZD_UPD_ROLLING_BACK;
        if (u->seq != 0xffffffffu)
            u->seq++;
        rc = upd_checkpoint(u);
        if (rc < 0)
            return rc;
        if (u->ops.abort_staged)
            rc = u->ops.abort_staged(u->ops.ctx);
        else if (u->ops.rollback)
            rc = u->ops.rollback(u->ops.ctx);
        else
            return -13;
        if (rc < 0)
            return rc; /* durable ROLLING_BACK checkpoint makes retry possible */
        u->state = ZD_UPD_FAILED;
        if (u->seq != 0xffffffffu)
            u->seq++;
        return upd_checkpoint(u);
    case ZD_UPD_ACTIVATING:
    case ZD_UPD_HEALTH_CHECK:
    case ZD_UPD_COMMITTING:
    case ZD_UPD_ROLLING_BACK:
        /* Activation/commit may have happened before power loss. Persist the
         * rollback intent, then retry the backend's idempotent restore. */
        u->state = ZD_UPD_ROLLING_BACK;
        if (u->seq != 0xffffffffu)
            u->seq++;
        rc = upd_checkpoint(u);
        if (rc < 0)
            return rc;
        if (!u->ops.rollback)
            return -13;
        rc = u->ops.rollback(u->ops.ctx);
        if (rc < 0)
            return rc; /* keep ROLLING_BACK so boot recovery can retry */
        u->state = ZD_UPD_FAILED;
        u->stats.rollbacks++;
        if (u->seq != 0xffffffffu)
            u->seq++;
        return upd_checkpoint(u);
    case ZD_UPD_DONE:
        /* DONE is durable before cleanup. If power was lost between the
         * checkpoint and metadata retirement, retry finalization on boot. */
        return u->ops.finalize ? u->ops.finalize(u->ops.ctx) : 0;
    case ZD_UPD_IDLE:
    case ZD_UPD_FAILED:
    default:
        return 0;
    }
}

int zd_update_journal_save(
    const struct zd_update *u,
    int (*store)(void *ctx, const uint8_t *record, uint32_t record_len),
    void *ctx) {
    uint8_t record[ZD_UPDATE_JOURNAL_SIZE];
    uint32_t record_len = 0;
    int rc;
    if (!u || !store)
        return -22;
    rc = zd_update_journal_encode(u, record, sizeof(record), &record_len);
    if (rc == 0)
        rc = store(ctx, record, record_len);
    upd_zero(record, sizeof(record));
    return rc;
}

static int upd_checkpoint(struct zd_update *u) {
    int rc;
    if (!u)
        return -22;
    if (!u->ops.journal_store)
        return 0; /* pure state-machine tests may remain volatile */
    rc=zd_update_journal_save(u, u->ops.journal_store, u->ops.ctx);
    if (rc!=0) {
        /* Even an error may have reached durable media. Do not permit a new
         * transaction to overwrite an unresolved checkpoint. */
        u->recovery_required=1;
        return rc<0 ? rc : -5;
    }
    return 0;
}

int zd_update_state(const struct zd_update *u) {
    return u ? u->state : -22;
}

static int upd_active(int st) {
    return st != ZD_UPD_IDLE && st != ZD_UPD_DONE && st != ZD_UPD_FAILED;
}

int zd_update_can_cancel(const struct zd_update *u) {
    if (!u)
        return 0;
    /* Cancel is allowed until the A/B slot flip begins. */
    return u->state == ZD_UPD_DOWNLOADING || u->state == ZD_UPD_VERIFYING ||
           u->state == ZD_UPD_STAGING || u->state == ZD_UPD_PREFLIGHT;
}

int zd_update_begin(struct zd_update *u, const char *version) {
    uint32_t version_length = 0;
    int rc;
    if (!u || !version || !version[0])
        return -22;
    if (u->recovery_required)
        return -16;
    while (version_length < sizeof(u->version) && version[version_length])
        ++version_length;
    if (version_length == sizeof(u->version))
        return -22;
    if (upd_active(u->state))
        return -16; /* EBUSY: a lifecycle is already running */
    if (u->state == ZD_UPD_DONE && u->ops.finalize) {
        int finalize_rc = u->ops.finalize(u->ops.ctx);
        if (finalize_rc < 0)
            return finalize_rc; /* do not start over stale recovery metadata */
    }
    upd_clear_payload(u);
    u->state = ZD_UPD_DOWNLOADING;
    u->seq++;
    u->stats.started++;
    for (uint32_t i = 0; i <= version_length; ++i)
        u->version[i] = version[i];
    rc = upd_checkpoint(u);
    if (rc < 0) {
        /* No download side effect has run yet. Do not leave an in-memory
         * DOWNLOADING state that a caller could mistake for durable work. */
        u->state = ZD_UPD_FAILED;
        u->seq++;
        upd_clear_payload(u);
        (void)upd_checkpoint(u);
        return rc;
    }
    return 0;
}

static int upd_fail(struct zd_update *u) {
    upd_clear_payload(u);
    u->state = ZD_UPD_FAILED;
    u->seq++;
    return upd_checkpoint(u);
}

static int upd_mark_rollback(struct zd_update *u, int original_error) {
    int rc;
    u->state = ZD_UPD_ROLLING_BACK;
    u->seq++;
    rc = upd_checkpoint(u);
    return rc < 0 ? rc : original_error;
}

static int upd_abort_staged(struct zd_update *u) {
    if (!u->ops.abort_staged)
        return 0;
    return u->ops.abort_staged(u->ops.ctx);
}

/* Abort the inactive candidate before marking a pre-activation failure.
 * If cleanup cannot complete, keep a recoverable rollback intent instead. */
static int upd_abort_then_fail(struct zd_update *u, int original_error) {
    int rc = upd_abort_staged(u);
    if (rc < 0)
        return upd_mark_rollback(u, rc);
    rc = upd_fail(u);
    return rc < 0 ? rc : original_error;
}

static int upd_checkpoint_transition(struct zd_update *u) {
    int rc = upd_checkpoint(u);
    if (rc == 0)
        return 0;

    /* Do not leave an in-memory success/runnable state after its durable
     * checkpoint failed. The previous on-disk intent remains recoverable. */
    if (u->state == ZD_UPD_PREFLIGHT) {
        int abort_rc = upd_abort_staged(u);
        if (abort_rc < 0)
            return upd_mark_rollback(u, abort_rc);
    }
    if (u->state == ZD_UPD_ACTIVATING ||
        u->state == ZD_UPD_HEALTH_CHECK ||
        u->state == ZD_UPD_COMMITTING || u->state == ZD_UPD_DONE)
        return upd_mark_rollback(u, rc);

    upd_clear_payload(u);
    u->state = ZD_UPD_FAILED;
    u->seq++;
    (void)upd_checkpoint(u);
    return rc;
}

int zd_update_event(struct zd_update *u, int event) {
    int prev;
    int rc;
    if (!u || event < 0 || event > ZD_UPD_EV_CANCEL) {
        if (u)
            u->stats.rejected_events++;
        return -22;
    }
    if (u->recovery_required && event!=ZD_UPD_EV_ROLLBACK_DONE)
        return -16;
    prev = u->state;

#define REJECT()  do { u->stats.rejected_events++; return -22; } while (0)
    switch (event) {
    case ZD_UPD_EV_START:
        if (prev != ZD_UPD_IDLE && prev != ZD_UPD_DONE &&
            prev != ZD_UPD_FAILED)
            REJECT();
        return zd_update_begin(u, u->version[0] ? u->version : "update");

    case ZD_UPD_EV_DOWNLOAD_OK:
        if (prev != ZD_UPD_DOWNLOADING)
            REJECT();
        u->state = ZD_UPD_VERIFYING;
        break;
    case ZD_UPD_EV_DOWNLOAD_FAIL:
        if (prev != ZD_UPD_DOWNLOADING)
            REJECT();
        return upd_fail(u);
    case ZD_UPD_EV_VERIFY_OK:
        if (prev != ZD_UPD_VERIFYING || !u->payload_verified ||
            u->verified_payload_len == 0)
            REJECT();
        u->state = ZD_UPD_STAGING;
        break;
    case ZD_UPD_EV_VERIFY_FAIL:
        if (prev != ZD_UPD_VERIFYING)
            REJECT();
        u->stats.verify_failures++;
        return upd_fail(u); /* nothing was activated or staged */
    case ZD_UPD_EV_STAGE_OK:
        if (prev != ZD_UPD_STAGING)
            REJECT();
        if (u->ops.stage_apply) {
            /* The hook receives the exact immutable bytes whose signature
             * was checked, not a caller-controlled replacement buffer. */
            rc = u->ops.stage_apply(u->ops.ctx, u->verified_payload,
                                    u->verified_payload_len);
            if (rc < 0)
                return upd_abort_then_fail(u, rc);
        }
        upd_clear_payload(u);
        u->state = ZD_UPD_PREFLIGHT;
        break;
    case ZD_UPD_EV_PREFLIGHT_OK:
        if (prev != ZD_UPD_PREFLIGHT)
            REJECT();
        u->state = ZD_UPD_ACTIVATING;
        break;
    case ZD_UPD_EV_PREFLIGHT_FAIL:
        if (prev != ZD_UPD_PREFLIGHT)
            REJECT();
        return upd_abort_then_fail(u, 0);
    case ZD_UPD_EV_ACTIVATE_OK:
        if (prev != ZD_UPD_ACTIVATING)
            REJECT();
        if (u->ops.activate) {
            rc = u->ops.activate(u->ops.ctx);
            if (rc < 0)
                return upd_mark_rollback(u, rc);
        }
        u->state = ZD_UPD_HEALTH_CHECK;
        break;
    case ZD_UPD_EV_ACTIVATE_FAIL:
        if (prev != ZD_UPD_ACTIVATING)
            REJECT();
        return upd_mark_rollback(u, 0);
    case ZD_UPD_EV_HEALTH_OK:
        if (prev != ZD_UPD_HEALTH_CHECK)
            REJECT();
        u->state = ZD_UPD_COMMITTING;
        break;
    case ZD_UPD_EV_HEALTH_FAIL:
        if (prev != ZD_UPD_HEALTH_CHECK)
            REJECT();
        u->stats.health_failures++;
        return upd_mark_rollback(u, 0);
    case ZD_UPD_EV_COMMIT_OK:
        if (prev != ZD_UPD_COMMITTING)
            REJECT();
        if (u->ops.commit) {
            rc = u->ops.commit(u->ops.ctx);
            if (rc < 0)
                return upd_mark_rollback(u, rc);
        }
        upd_clear_payload(u);
        u->state = ZD_UPD_DONE;
        u->stats.committed++;
        u->seq++;
        /* If this write fails, the durable COMMITTING intent remains; reboot
         * recovery conservatively retries rollback using retained metadata. */
        rc = upd_checkpoint_transition(u);
        if (rc < 0)
            return rc;
        /* Only now may the backend retire its old-slot transaction metadata. */
        return u->ops.finalize ? u->ops.finalize(u->ops.ctx) : 0;
    case ZD_UPD_EV_ROLLBACK_DONE:
        if (prev != ZD_UPD_ROLLING_BACK)
            REJECT();
        if (u->recovery_required && !u->ops.rollback)
            return -13;
        if (u->ops.rollback) {
            rc = u->ops.rollback(u->ops.ctx);
            if (rc < 0) {
                /* Keep the recoverable phase: a failed restore is not a
                 * completed rollback and can be retried after reboot. */
                u->state = ZD_UPD_ROLLING_BACK;
                u->seq++;
                {
                    int checkpoint_rc = upd_checkpoint(u);
                    return checkpoint_rc < 0 ? checkpoint_rc : rc;
                }
            }
        }
        upd_clear_payload(u);
        u->state = ZD_UPD_FAILED;
        u->stats.rollbacks++;
        u->seq++;
        rc=upd_checkpoint(u);
        if (rc==0)
            u->recovery_required=0;
        return rc;
    case ZD_UPD_EV_CANCEL:
        if (!zd_update_can_cancel(u))
            REJECT();
        if (prev == ZD_UPD_PREFLIGHT) {
            rc = upd_abort_staged(u);
            if (rc < 0)
                return upd_mark_rollback(u, rc);
        }
        u->stats.cancels++;
        upd_clear_payload(u);
        u->state = ZD_UPD_IDLE;
        u->seq++;
        return upd_checkpoint(u);
    default:
        REJECT();
    }
    u->seq++;
    return upd_checkpoint_transition(u);
#undef REJECT
}

/* Keep the state-name table referenced for diagnostics callers. */
const char *zd_update_state_name(const struct zd_update *u) {
    if (!u || u->state < 0 || u->state >= (int)(sizeof(state_names) /
                                                sizeof(state_names[0])))
        return "?";
    return state_names[u->state];
}

/* AEAD payload integrity check — see update.h for the contract. */
int zd_update_verify_payload(const uint8_t key[32], const uint8_t nonce[12],
                             const char *version, const uint8_t *payload,
                             uint32_t payload_len, const uint8_t tag[16]) {
    uint8_t scratch[ZD_UPDATE_VERIFY_MAX];
    uint32_t vlen = 0, out_len;
    int r;
    if (!key || !nonce || !version || !payload || !tag)
        return -22;
    if (payload_len == 0 || payload_len > ZD_UPDATE_VERIFY_MAX)
        return -22;
    while (vlen < 64u && version[vlen])
        ++vlen;
    if (vlen == 0 || vlen >= 64u)
        return -22;
    out_len = 0;
    r = zeroos_aead_decrypt(key, nonce, (const uint8_t *)version, vlen,
                            payload, payload_len, tag, scratch);
    /* scratch is transient; wipe regardless of outcome */
    {
        uint32_t i;
        for (i = 0; i < payload_len; ++i)
            scratch[i] = 0;
    }
    (void)out_len;
    if (r != ZCRYPTO_OK)
        return -3;
    return 0;
}
