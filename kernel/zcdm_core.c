#include "zcdm_core.h"

uint8_t zcdm_probe_security_level(const struct zcdm_platform_caps *caps) {
    if (!caps || !caps->licensed_cdm_installed)
        return ZCDM_LEVEL_NONE;
    if (caps->tee_enclave_ready && caps->verified_boot_chain) {
        if (caps->hdcp_version >= 22U)
            return ZCDM_LEVEL_HW_L1_22;
        if (caps->hdcp_version >= 14U)
            return ZCDM_LEVEL_HW_L1_14;
    }
    return ZCDM_LEVEL_SW_L3;
}

void zcdm_max_allowed_resolution(uint8_t level, uint16_t *max_w, uint16_t *max_h) {
    uint16_t w = 0U, h = 0U;
    switch (level) {
    case ZCDM_LEVEL_SW_L3:
        w = 1280U; h = 720U;
        break;
    case ZCDM_LEVEL_HW_L1_14:
        w = 1920U; h = 1080U;
        break;
    case ZCDM_LEVEL_HW_L1_22:
        w = 3840U; h = 2160U;
        break;
    case ZCDM_LEVEL_NONE:
    default:
        w = 0U; h = 0U;
        break;
    }
    if (max_w) *max_w = w;
    if (max_h) *max_h = h;
}

void zcdm_host_init(struct zcdm_host *h, const struct zcdm_platform_caps *caps) {
    if (!h)
        return;
    uint8_t *p = (uint8_t *)h;
    for (uint32_t i = 0U; i < sizeof(*h); ++i)
        p[i] = 0U;
    h->security_level = zcdm_probe_security_level(caps);
    h->next_id = 1U;
}

static struct zcdm_session *find_sess(struct zcdm_host *h, uint32_t sid) {
    for (uint32_t i = 0U; i < ZCDM_MAX_SESSIONS; ++i) {
        if (h->sessions[i].state != ZCDM_SESS_EMPTY &&
            h->sessions[i].session_id == sid)
            return &h->sessions[i];
    }
    return 0;
}

int zcdm_create_session(struct zcdm_host *h, uint32_t *session_id_out) {
    if (!h || !session_id_out)
        return -22;
    if (h->security_level == ZCDM_LEVEL_NONE) {
        h->refusals_unlicensed++;
        return -1; /* fail closed: no certified CDM installed */
    }
    for (uint32_t i = 0U; i < ZCDM_MAX_SESSIONS; ++i) {
        if (h->sessions[i].state == ZCDM_SESS_EMPTY ||
            h->sessions[i].state == ZCDM_SESS_CLOSED) {
            uint32_t sid = h->next_id++;
            h->sessions[i].session_id = sid;
            h->sessions[i].state = ZCDM_SESS_OPEN;
            h->sessions[i].level = h->security_level;
            zcdm_max_allowed_resolution(h->security_level,
                                        &h->sessions[i].max_w,
                                        &h->sessions[i].max_h);
            *session_id_out = sid;
            return 0;
        }
    }
    return -28; /* ENOSPC */
}

int zcdm_update_license(struct zcdm_host *h, uint32_t session_id,
                        const uint8_t *signed_license, uint32_t len) {
    if (!h || !signed_license || len < 16U)
        return -22;
    if (h->security_level == ZCDM_LEVEL_NONE) {
        h->refusals_unlicensed++;
        return -1;
    }
    struct zcdm_session *s = find_sess(h, session_id);
    if (!s || s->state != ZCDM_SESS_OPEN)
        return -2;
    /* Placeholder boundary: real signature verification MUST happen inside
     * the licensed external vendor CDM enclave before decrypting anything. */
    s->state = ZCDM_SESS_LICENSE_OK;
    h->licenses_accepted++;
    return 0;
}

int zcdm_can_play_res(const struct zcdm_host *h, uint32_t session_id,
                      uint16_t width, uint16_t height) {
    if (!h || !width || !height)
        return 0;
    for (uint32_t i = 0U; i < ZCDM_MAX_SESSIONS; ++i) {
        const struct zcdm_session *s = &h->sessions[i];
        if (s->session_id == session_id && s->state == ZCDM_SESS_LICENSE_OK) {
            return (width <= s->max_w && height <= s->max_h) ? 1 : 0;
        }
    }
    return 0;
}

int zcdm_close_session(struct zcdm_host *h, uint32_t session_id) {
    if (!h)
        return -22;
    struct zcdm_session *s = find_sess(h, session_id);
    if (!s)
        return -2;
    s->state = ZCDM_SESS_CLOSED;
    return 0;
}
