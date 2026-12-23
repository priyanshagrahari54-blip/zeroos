/* ZBrowser security policy (Stage 7 browser core).
 *
 * Fail-closed policy gate in front of every fetch and every stored
 * datum: per-origin permissions, EasyList-style content blocking
 * (host-suffix + path-prefix rules), mixed-content refusal and a
 * private-browsing switch.  Unknown origins ASK — and ASK means the
 * engine denies until the user grants.
 */
#ifndef ZEROOS_DESKTOP_WEBPOLICY_H
#define ZEROOS_DESKTOP_WEBPOLICY_H

#include <stdint.h>
#include <zeroos/desktop/common.h>

#define ZD_WEBPOLICY_ORIGINS  16
#define ZD_WEBPOLICY_RULES    96
#define ZD_WEBPOLICY_ORIGIN   96
#define ZD_WEBPOLICY_RULE_LEN 64

enum zd_webperm {
    ZD_WP_COOKIES = 0,
    ZD_WP_IMAGES,
    ZD_WP_POPUPS,
    ZD_WP_MEDIA,
    ZD_WP_GEO,
    ZD_WP_NOTIFICATIONS,
    ZD_WP_COUNT
};

enum zd_wp_state {
    ZD_WP_ASK = 0,
    ZD_WP_ALLOW,
    ZD_WP_DENY
};

struct zd_webpolicy_origin {
    char origin[ZD_WEBPOLICY_ORIGIN];
    uint8_t state[ZD_WP_COUNT];   /* enum zd_wp_state */
    uint8_t used;
};

struct zd_webpolicy_rule {
    char host_suffix[ZD_WEBPOLICY_RULE_LEN];
    char path_prefix[ZD_WEBPOLICY_RULE_LEN];
    uint8_t used;
};

struct zd_webpolicy {
    struct zd_webpolicy_origin origins[ZD_WEBPOLICY_ORIGINS];
    struct zd_webpolicy_rule rules[ZD_WEBPOLICY_RULES];
    uint8_t private_mode;
    uint8_t allow_mixed;          /* 1 = permit http subresources on https */
    /* transport selection knobs (S5B integration) */
    uint8_t use_http3;            /* 1 = prefer h3 (zquic/zhttp3) on https */
    char doh_endpoint[96];        /* DoH resolver URL; empty = classic DNS */
    struct {
        uint32_t blocked, allowed, grants, denies, rules_hit,
                 mixed_blocked, private_blocks;
    } stats;
};

void zd_webpolicy_init(struct zd_webpolicy *p);
void zd_webpolicy_load_defaults(struct zd_webpolicy *p); /* tracker list */
void zd_webpolicy_set_private(struct zd_webpolicy *p, uint8_t on);

/* Add a blocking rule ("host suffix|path prefix"; empty path = whole
 * host).  Returns 0, -ZD_ENOSPC full, -ZD_EINVAL bad. */
int zd_webpolicy_block(struct zd_webpolicy *p, const char *host_suffix,
                       const char *path_prefix);
/* 1 when `url` matches a blocking rule. */
int zd_webpolicy_blocked(const struct zd_webpolicy *p, const char *url);

/* Per-origin permission: default ASK (fail closed). */
int zd_webpolicy_state(const struct zd_webpolicy *p, const char *origin,
                       int perm);
int zd_webpolicy_grant(struct zd_webpolicy *p, const char *origin,
                       int perm, int state);
/* Engine fetch gate: 0 allow, -ZD_EPERM denied (permission, blocklist,
 * mixed content or private-mode storage). */
int zd_webpolicy_check_fetch(struct zd_webpolicy *p, const char *origin,
                             const char *url, int perm, int page_secure);
/* 1 when `url` is https. */
int zd_webpolicy_url_secure(const char *url);

#endif /* ZEROOS_DESKTOP_WEBPOLICY_H */
