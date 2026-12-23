/* Browser / untrusted-content policy core.  See browser_policy.h. */
#include <zeroos/desktop/browser_policy.h>

#define BP_EINVAL (-22)
#define BP_ENOENT (-2)
#define BP_EPERM (-3)
#define BP_EAGAIN (-11)
#define BP_EBUSY (-16)
#define BP_ENOSPC (-28)
#define BP_ECANCELED (-125)
#define BP_ETIMEDOUT (-110)

static uint32_t bp_len(const char *s) {
    uint32_t n = 0;
    if (!s)
        return 0;
    while (s[n])
        ++n;
    return n;
}

static int bp_eq(const char *a, const char *b) {
    uint32_t i = 0;
    if (!a || !b)
        return 0;
    while (a[i] && b[i] && a[i] == b[i])
        ++i;
    return a[i] == 0 && b[i] == 0;
}

static void bp_copy(char *dst, uint32_t cap, const char *src) {
    uint32_t i = 0;
    if (!dst || !cap)
        return;
    if (!src) {
        dst[0] = 0;
        return;
    }
    while (src[i] && i + 1 < cap) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = 0;
}

static void bp_append(char *dst, uint32_t cap, const char *src) {
    uint32_t n = bp_len(dst), i = 0;
    if (!dst || !cap || n + 1 >= cap)
        return;
    while (src[i] && n + 1 < cap)
        dst[n++] = src[i++];
    dst[n] = 0;
}

static void bp_append_u32(char *dst, uint32_t cap, uint32_t value) {
    char digits[12];
    uint32_t n = 0, i;
    if (value == 0) {
        bp_append(dst, cap, "0");
        return;
    }
    while (value && n < sizeof(digits)) {
        digits[n++] = (char)('0' + (value % 10U));
        value /= 10U;
    }
    for (i = n; i > 0; --i) {
        char one[2];
        one[0] = digits[i - 1];
        one[1] = 0;
        bp_append(dst, cap, one);
    }
}

static char bp_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static void bp_lower_copy(char *dst, uint32_t cap, const char *src) {
    uint32_t i = 0;
    if (!dst || !cap)
        return;
    if (!src) {
        dst[0] = 0;
        return;
    }
    while (src[i] && i + 1 < cap) {
        dst[i] = bp_lower(src[i]);
        ++i;
    }
    dst[i] = 0;
}

/* ---- origin identity ---- */

static void origin_build_canonical(struct zd_bp_origin *o) {
    char lower[ZD_BP_ORIGIN_HOST];
    o->canonical[0] = 0;
    if (o->opaque || o->scheme == ZD_URL_SCHEME_ABOUT) {
        bp_copy(o->canonical, sizeof(o->canonical), "about:blank");
        return;
    }
    bp_lower_copy(lower, sizeof(lower), o->host);
    bp_append(o->canonical, sizeof(o->canonical),
              o->scheme == ZD_URL_SCHEME_HTTPS ? "https://" : "http://");
    bp_append(o->canonical, sizeof(o->canonical), lower);
    bp_append(o->canonical, sizeof(o->canonical), ":");
    bp_append_u32(o->canonical, sizeof(o->canonical), o->port);
}

int zd_bp_origin_parse(const char *url, struct zd_bp_origin *out) {
    struct zd_url parsed;
    uint32_t i;

    if (!out)
        return BP_EINVAL;
    out->valid = 0;
    out->opaque = 0;
    out->scheme = ZD_URL_SCHEME_NONE;
    out->host[0] = 0;
    out->port = 0;
    out->canonical[0] = 0;
    if (!url)
        return BP_EINVAL;
    if (zd_url_parse(url, &parsed) != 0)
        return BP_EINVAL;
    out->scheme = parsed.scheme;
    if (parsed.scheme == ZD_URL_SCHEME_ABOUT) {
        /* about:blank is an opaque origin: unique, never same-origin with
         * anything except through explicit inherit-in-child. */
        out->opaque = 1;
        out->valid = 1;
        origin_build_canonical(out);
        return 0;
    }
    if (bp_len(parsed.host) >= ZD_BP_ORIGIN_HOST)
        return BP_EINVAL;
    bp_lower_copy(out->host, sizeof(out->host), parsed.host);
    if (parsed.port != 0)
        out->port = parsed.port;
    else if (parsed.scheme == ZD_URL_SCHEME_HTTPS)
        out->port = 443;
    else
        out->port = 80;
    (void)i;
    out->valid = 1;
    origin_build_canonical(out);
    return 0;
}

int zd_bp_origin_valid(const struct zd_bp_origin *origin) {
    return origin && origin->valid != 0;
}

int zd_bp_origin_opaque(const struct zd_bp_origin *origin) {
    return origin && origin->opaque != 0;
}

int zd_bp_origin_same(const struct zd_bp_origin *a,
                      const struct zd_bp_origin *b) {
    if (!zd_bp_origin_valid(a) || !zd_bp_origin_valid(b))
        return 0;
    if (a->opaque || b->opaque)
        return 0;
    if (a->scheme != b->scheme)
        return 0;
    if (!bp_eq(a->host, b->host) || a->port != b->port)
        return 0;
    return 1;
}

int zd_bp_origin_child(const char *child_url,
                       const struct zd_bp_origin *opener,
                       struct zd_bp_origin *out) {
    if (!child_url || !opener || !out)
        return BP_EINVAL;
    if (!zd_bp_origin_valid(opener))
        return BP_EINVAL;
    /* about:blank inherits the opener's origin; an opaque opener yields an
     * opaque child (no privilege inheritance). */
    if (child_url[0] == 'a' || child_url[0] == 'A') {
        struct zd_url parsed;
        if (zd_url_parse(child_url, &parsed) == 0 &&
            parsed.scheme == ZD_URL_SCHEME_ABOUT) {
            if (opener->opaque) {
                *out = *opener;
                out->opaque = 1;
                out->valid = 1;
                origin_build_canonical(out);
                return 0;
            }
            *out = *opener;
            return 0;
        }
    }
    return zd_bp_origin_parse(child_url, out);
}

/* ---- storage quotas ---- */

void zd_bp_storage_init(struct zd_bp_storage *storage) {
    uint32_t i, k;
    if (!storage)
        return;
    for (i = 0; i < ZD_BP_STORE_SLOTS; ++i) {
        storage->stores[i].in_use = 0;
        storage->stores[i].origin[0] = 0;
        storage->stores[i].quota = 0;
        for (k = 0; k < ZD_BP_STORE_KINDS; ++k)
            storage->stores[i].used[k] = 0;
    }
    storage->total_used = 0;
    storage->total_budget = ZD_BP_STORAGE_TOTAL_BUDGET;
    storage->stats.charges = 0;
    storage->stats.quota_rejections = 0;
    storage->stats.total_rejections = 0;
    storage->stats.releases = 0;
    storage->stats.cleared = 0;
}

static int store_find(const struct zd_bp_storage *storage,
                      const struct zd_bp_origin *origin) {
    uint32_t i;
    for (i = 0; i < ZD_BP_STORE_SLOTS; ++i) {
        if (storage->stores[i].in_use &&
            bp_eq(storage->stores[i].origin, origin->canonical))
            return (int)i;
    }
    return -1;
}

static int store_ensure(struct zd_bp_storage *storage,
                        const struct zd_bp_origin *origin) {
    int idx = store_find(storage, origin);
    uint32_t i;
    if (idx >= 0)
        return idx;
    for (i = 0; i < ZD_BP_STORE_SLOTS; ++i) {
        if (!storage->stores[i].in_use) {
            storage->stores[i].in_use = 1;
            bp_copy(storage->stores[i].origin, ZD_BP_ORIGIN_CAP,
                    origin->canonical);
            storage->stores[i].quota = ZD_BP_STORAGE_DEFAULT_QUOTA;
            storage->stores[i].used[0] = 0;
            storage->stores[i].used[1] = 0;
            storage->stores[i].used[2] = 0;
            return (int)i;
        }
    }
    return -1;
}

int zd_bp_storage_charge(struct zd_bp_storage *storage,
                         const struct zd_bp_origin *origin, uint32_t kind,
                         uint64_t bytes) {
    int idx;
    if (!storage || !zd_bp_origin_valid(origin) || origin->opaque)
        return BP_EINVAL;
    if (kind >= ZD_BP_STORE_KINDS)
        return BP_EINVAL;
    idx = store_ensure(storage, origin);
    if (idx < 0)
        return BP_ENOSPC;
    if (bytes > storage->stores[idx].quota ||
        storage->stores[idx].used[kind] >
            storage->stores[idx].quota - bytes) {
        ++storage->stats.quota_rejections;
        return BP_ENOSPC;
    }
    if (bytes > storage->total_budget ||
        storage->total_used > storage->total_budget - bytes) {
        ++storage->stats.total_rejections;
        return BP_ENOSPC;
    }
    storage->stores[idx].used[kind] += bytes;
    storage->total_used += bytes;
    ++storage->stats.charges;
    return 0;
}

int zd_bp_storage_release(struct zd_bp_storage *storage,
                          const struct zd_bp_origin *origin, uint32_t kind,
                          uint64_t bytes) {
    int idx;
    if (!storage || !zd_bp_origin_valid(origin) || kind >= ZD_BP_STORE_KINDS)
        return BP_EINVAL;
    idx = store_find(storage, origin);
    if (idx < 0)
        return BP_ENOENT;
    if (bytes > storage->stores[idx].used[kind])
        bytes = storage->stores[idx].used[kind];
    storage->stores[idx].used[kind] -= bytes;
    if (storage->total_used >= bytes)
        storage->total_used -= bytes;
    else
        storage->total_used = 0;
    ++storage->stats.releases;
    return 0;
}

uint64_t zd_bp_storage_origin_used(const struct zd_bp_storage *storage,
                                   const struct zd_bp_origin *origin,
                                   uint32_t kind) {
    int idx;
    if (!storage || !zd_bp_origin_valid(origin) || kind >= ZD_BP_STORE_KINDS)
        return 0;
    idx = store_find(storage, origin);
    return idx < 0 ? 0ULL : storage->stores[idx].used[kind];
}

uint64_t zd_bp_storage_origin_quota(const struct zd_bp_storage *storage,
                                    const struct zd_bp_origin *origin) {
    int idx;
    if (!storage || !zd_bp_origin_valid(origin))
        return 0;
    idx = store_find(storage, origin);
    return idx < 0 ? 0ULL : storage->stores[idx].quota;
}

int zd_bp_storage_set_quota(struct zd_bp_storage *storage,
                            const struct zd_bp_origin *origin,
                            uint64_t quota) {
    int idx;
    if (!storage || !zd_bp_origin_valid(origin) || origin->opaque)
        return BP_EINVAL;
    idx = store_ensure(storage, origin);
    if (idx < 0)
        return BP_ENOSPC;
    storage->stores[idx].quota = quota;
    return 0;
}

int zd_bp_storage_clear_origin(struct zd_bp_storage *storage,
                               const struct zd_bp_origin *origin) {
    int idx;
    uint32_t k;
    uint64_t freed = 0;
    if (!storage || !zd_bp_origin_valid(origin))
        return BP_EINVAL;
    idx = store_find(storage, origin);
    if (idx < 0)
        return BP_ENOENT;
    for (k = 0; k < ZD_BP_STORE_KINDS; ++k) {
        freed += storage->stores[idx].used[k];
        storage->stores[idx].used[k] = 0;
    }
    if (storage->total_used >= freed)
        storage->total_used -= freed;
    else
        storage->total_used = 0;
    ++storage->stats.cleared;
    return 0;
}

int zd_bp_storage_clear_all(struct zd_bp_storage *storage) {
    if (!storage)
        return BP_EINVAL;
    zd_bp_storage_init(storage);
    return 0;
}

int zd_bp_storage_accessible(const struct zd_bp_storage *storage,
                             const struct zd_bp_origin *owner,
                             const struct zd_bp_origin *requester) {
    if (!storage)
        return 0;
    return zd_bp_origin_same(owner, requester);
}

/* ---- permissions ---- */

void zd_bp_permissions_init(struct zd_bp_permissions *perms) {
    uint32_t i;
    if (!perms)
        return;
    for (i = 0; i < ZD_BP_PERM_SLOTS; ++i) {
        perms->grants[i].in_use = 0;
        perms->grants[i].origin[0] = 0;
        perms->grants[i].perm = 0;
        perms->grants[i].duration = ZD_BP_PERM_DENIED;
        perms->grants[i].session = 0;
    }
    perms->session = 1;
    perms->stats.granted_session = 0;
    perms->stats.granted_persistent = 0;
    perms->stats.denied = 0;
    perms->stats.revoked_at_session_end = 0;
    perms->stats.rejected = 0;
}

static int perm_find(const struct zd_bp_permissions *perms,
                     const struct zd_bp_origin *origin, uint32_t perm) {
    uint32_t i;
    for (i = 0; i < ZD_BP_PERM_SLOTS; ++i) {
        if (perms->grants[i].in_use &&
            bp_eq(perms->grants[i].origin, origin->canonical) &&
            perms->grants[i].perm == perm)
            return (int)i;
    }
    return -1;
}

int zd_bp_permission_set(struct zd_bp_permissions *perms,
                         const struct zd_bp_origin *origin,
                         enum zd_bp_permission perm,
                         enum zd_bp_perm_duration duration) {
    int idx;
    uint32_t i;
    if (!perms || !zd_bp_origin_valid(origin) || origin->opaque ||
        (int)perm < 0 || (int)perm >= (int)ZD_BP_PERM_COUNT)
        return BP_EINVAL;
    if (duration != ZD_BP_PERM_DENIED && duration != ZD_BP_PERM_SESSION &&
        duration != ZD_BP_PERM_PERSISTENT)
        return BP_EINVAL;
    idx = perm_find(perms, origin, (uint32_t)perm);
    if (duration == ZD_BP_PERM_DENIED) {
        if (idx >= 0) {
            perms->grants[idx].in_use = 0;
            perms->grants[idx].origin[0] = 0;
        }
        ++perms->stats.denied;
        return 0;
    }
    if (idx < 0) {
        uint32_t free_slot = ZD_BP_PERM_SLOTS;
        for (i = 0; i < ZD_BP_PERM_SLOTS; ++i)
            if (!perms->grants[i].in_use) {
                free_slot = i;
                break;
            }
        if (free_slot == ZD_BP_PERM_SLOTS) {
            ++perms->stats.rejected;
            return BP_ENOSPC;
        }
        idx = (int)free_slot;
        perms->grants[idx].in_use = 1;
        bp_copy(perms->grants[idx].origin, ZD_BP_ORIGIN_CAP,
                origin->canonical);
        perms->grants[idx].perm = (uint32_t)perm;
    }
    perms->grants[idx].duration = duration;
    perms->grants[idx].session = perms->session;
    if (duration == ZD_BP_PERM_SESSION)
        ++perms->stats.granted_session;
    else
        ++perms->stats.granted_persistent;
    return 0;
}

int zd_bp_permission_check(const struct zd_bp_permissions *perms,
                           const struct zd_bp_origin *origin,
                           enum zd_bp_permission perm) {
    int idx;
    if (!perms || !zd_bp_origin_valid(origin) || origin->opaque ||
        (int)perm < 0 || (int)perm >= (int)ZD_BP_PERM_COUNT)
        return 0;
    idx = perm_find(perms, origin, (uint32_t)perm);
    if (idx < 0)
        return 0;
    if (perms->grants[idx].duration == ZD_BP_PERM_DENIED)
        return 0;
    if (perms->grants[idx].duration == ZD_BP_PERM_SESSION &&
        perms->grants[idx].session != perms->session)
        return 0;
    return 1;
}

int zd_bp_permissions_new_session(struct zd_bp_permissions *perms) {
    uint32_t i;
    if (!perms)
        return BP_EINVAL;
    ++perms->session;
    for (i = 0; i < ZD_BP_PERM_SLOTS; ++i) {
        if (perms->grants[i].in_use &&
            perms->grants[i].duration == ZD_BP_PERM_SESSION) {
            perms->grants[i].in_use = 0;
            perms->grants[i].origin[0] = 0;
            perms->grants[i].duration = ZD_BP_PERM_DENIED;
            ++perms->stats.revoked_at_session_end;
        }
    }
    /* PERSISTENT grants stay valid across the session bump. */
    for (i = 0; i < ZD_BP_PERM_SLOTS; ++i)
        if (perms->grants[i].in_use &&
            perms->grants[i].duration == ZD_BP_PERM_PERSISTENT)
            perms->grants[i].session = perms->session;
    return 0;
}

uint32_t zd_bp_permission_persisted_count(const struct zd_bp_permissions *perms) {
    uint32_t i, n = 0;
    if (!perms)
        return 0;
    for (i = 0; i < ZD_BP_PERM_SLOTS; ++i)
        if (perms->grants[i].in_use &&
            perms->grants[i].duration == ZD_BP_PERM_PERSISTENT)
            ++n;
    return n;
}

/* ---- downloads ---- */

static int bp_ext_in(const char *ext, const char *const *list) {
    uint32_t i;
    for (i = 0; list[i]; ++i)
        if (bp_eq(ext, list[i]))
            return 1;
    return 0;
}

int zd_bp_filename_is_executable(const char *filename) {
    static const char *const dangerous[] = {
        "exe", "bat", "cmd", "com", "scr", "msi", "ps1", "psm1", "sh",
        "bash", "js", "jse", "vbs", "vbe", "jar", "app", "run", "bin",
        "elf", "deb", "rpm", "apk", "dll", "so", "lnk", "reg", "hta", 0
    };
    static const char *const safe[] = {
        "txt", "md", "pdf", "png", "jpg", "jpeg", "gif", "webp", "bmp",
        "svg", "mp4", "webm", "mkv", "mp3", "ogg", "wav", "flac", "zip",
        "tar", "gz", "xz", "json", "csv", "xml", "html", "htm", "css",
        "doc", "docx", "xls", "xlsx", "odt", "epub", "ics", "vcf", 0
    };
    const char *dot = 0;
    uint32_t i = 0, ext_start;
    char ext[16];
    uint32_t en = 0;

    if (!filename || !filename[0])
        return 1; /* unknown/empty name: treated as unsafe */
    while (filename[i]) {
        if (filename[i] == '/' || filename[i] == '\\')
            return 1; /* path components in a download name are unsafe */
        if (filename[i] == '.')
            dot = filename + i;
        ++i;
    }
    if (!dot || dot == filename || dot[1] == 0)
        return 1; /* no extension */
    ext_start = (uint32_t)(dot - filename) + 1;
    i = ext_start;
    while (filename[i]) {
        if (en + 1 >= sizeof(ext))
            return 1;
        ext[en++] = bp_lower(filename[i]);
        ++i;
    }
    ext[en] = 0;
    if (bp_ext_in(ext, dangerous))
        return 1;
    if (bp_ext_in(ext, safe))
        return 0;
    /* Extension not on the safe list: conservative default is executable. */
    return 1;
}

void zd_bp_downloads_init(struct zd_bp_downloads *dl) {
    uint32_t i;
    if (!dl)
        return;
    for (i = 0; i < ZD_BP_DL_MAX; ++i) {
        dl->items[i].in_use = 0;
        dl->items[i].id = 0;
        dl->items[i].origin[0] = 0;
        dl->items[i].url[0] = 0;
        dl->items[i].filename[0] = 0;
        dl->items[i].bytes = 0;
        dl->items[i].executable = 0;
        dl->items[i].user_confirmed = 0;
        dl->items[i].state = ZD_BP_DL_QUARANTINED;
    }
    dl->next_id = 1;
    dl->quarantine_bytes = 0;
    dl->quarantine_budget = ZD_BP_DL_QUARANTINE_BYTES;
    dl->stats.begun = 0;
    dl->stats.scanned_clean = 0;
    dl->stats.scanned_dangerous = 0;
    dl->stats.released = 0;
    dl->stats.blocked = 0;
    dl->stats.exec_confirm_required = 0;
    dl->stats.exec_released_confirmed = 0;
    dl->stats.quota_rejections = 0;
    dl->stats.rejected = 0;
}

static struct zd_bp_download *dl_find(struct zd_bp_downloads *dl,
                                      uint32_t id) {
    uint32_t i;
    for (i = 0; i < ZD_BP_DL_MAX; ++i)
        if (dl->items[i].in_use && dl->items[i].id == id)
            return &dl->items[i];
    return 0;
}

int zd_bp_download_begin(struct zd_bp_downloads *dl,
                         const struct zd_bp_origin *origin, const char *url,
                         const char *filename, uint64_t bytes,
                         uint32_t *id_out) {
    uint32_t i;
    struct zd_bp_download *item = 0;

    if (!dl || !zd_bp_origin_valid(origin) || !url || !url[0] ||
        !filename || !filename[0]) {
        if (dl)
            ++dl->stats.rejected;
        return BP_EINVAL;
    }
    {
        struct zd_bp_origin parsed;
        /* The download URL must itself parse to the origin that claimed to
         * start the download: a mismatch fails closed. */
        if (zd_bp_origin_parse(url, &parsed) != 0 ||
            !zd_bp_origin_same(&parsed, origin)) {
            ++dl->stats.rejected;
            return BP_EINVAL;
        }
    }
    if (bp_len(url) >= ZD_BP_DL_URL_CAP ||
        bp_len(filename) >= ZD_BP_DL_NAME_CAP) {
        ++dl->stats.rejected;
        return BP_EINVAL;
    }
    for (i = 0; i < ZD_BP_DL_MAX; ++i) {
        if (!dl->items[i].in_use) {
            item = &dl->items[i];
            break;
        }
    }
    if (!item) {
        ++dl->stats.rejected;
        return BP_ENOSPC;
    }
    if (bytes > dl->quarantine_budget ||
        dl->quarantine_bytes > dl->quarantine_budget - bytes) {
        ++dl->stats.quota_rejections;
        return BP_ENOSPC;
    }
    item->in_use = 1;
    item->id = dl->next_id++;
    if (item->id == 0)
        item->id = dl->next_id++;
    bp_copy(item->origin, ZD_BP_ORIGIN_CAP, origin->canonical);
    bp_copy(item->url, ZD_BP_DL_URL_CAP, url);
    bp_copy(item->filename, ZD_BP_DL_NAME_CAP, filename);
    item->bytes = bytes;
    item->executable = (uint32_t)zd_bp_filename_is_executable(filename);
    item->user_confirmed = 0;
    item->state = ZD_BP_DL_QUARANTINED;
    dl->quarantine_bytes += bytes;
    ++dl->stats.begun;
    if (item->executable)
        ++dl->stats.exec_confirm_required;
    if (id_out)
        *id_out = item->id;
    return 0;
}

int zd_bp_download_scan(struct zd_bp_downloads *dl, uint32_t id, int safe) {
    struct zd_bp_download *item;
    if (!dl)
        return BP_EINVAL;
    item = dl_find(dl, id);
    if (!item)
        return BP_ENOENT;
    if (item->state != ZD_BP_DL_QUARANTINED)
        return BP_EINVAL;
    if (safe) {
        item->state = ZD_BP_DL_CLEAN;
        ++dl->stats.scanned_clean;
    } else {
        item->state = ZD_BP_DL_DANGEROUS;
        ++dl->stats.scanned_dangerous;
    }
    return 0;
}

int zd_bp_download_release(struct zd_bp_downloads *dl, uint32_t id,
                           uint32_t user_confirmed) {
    struct zd_bp_download *item;
    if (!dl)
        return BP_EINVAL;
    item = dl_find(dl, id);
    if (!item)
        return BP_ENOENT;
    if (item->state == ZD_BP_DL_DANGEROUS) {
        item->state = ZD_BP_DL_BLOCKED;
        ++dl->stats.blocked;
        return BP_EPERM;
    }
    if (item->state != ZD_BP_DL_CLEAN)
        return BP_EBUSY;
    if (item->executable) {
        if (!user_confirmed) {
            ++dl->stats.exec_confirm_required;
            return BP_EPERM;
        }
        item->user_confirmed = 1;
        item->state = ZD_BP_DL_RELEASED;
        ++dl->stats.exec_released_confirmed;
        ++dl->stats.released;
        return 0;
    }
    if (!user_confirmed)
        return BP_EPERM;
    item->user_confirmed = 1;
    item->state = ZD_BP_DL_RELEASED;
    ++dl->stats.released;
    return 0;
}

int zd_bp_download_may_open(const struct zd_bp_downloads *dl, uint32_t id) {
    const struct zd_bp_download *item;
    uint32_t i;
    if (!dl)
        return 0;
    item = 0;
    for (i = 0; i < ZD_BP_DL_MAX; ++i)
        if (dl->items[i].in_use && dl->items[i].id == id)
            item = &dl->items[i];
    if (!item)
        return 0;
    if (item->executable)
        return 0; /* executables are never opened by the browser */
    return item->state == ZD_BP_DL_RELEASED ? 1 : 0;
}

const struct zd_bp_download *zd_bp_download_find(
    const struct zd_bp_downloads *dl, uint32_t id) {
    uint32_t i;
    if (!dl)
        return 0;
    for (i = 0; i < ZD_BP_DL_MAX; ++i)
        if (dl->items[i].in_use && dl->items[i].id == id)
            return &dl->items[i];
    return 0;
}

/* ---- popups ---- */

void zd_bp_popups_init(struct zd_bp_popups *popups) {
    uint32_t i;
    if (!popups)
        return;
    for (i = 0; i < ZD_BP_POPUP_SLOTS; ++i) {
        popups->origins[i].in_use = 0;
        popups->origins[i].origin[0] = 0;
        popups->origins[i].granted_in_window = 0;
        popups->origins[i].window_start = 0;
    }
    popups->budget = ZD_BP_POPUP_BUDGET;
    popups->window_ticks = ZD_BP_POPUP_WINDOW_TICKS;
    popups->stats.requested = 0;
    popups->stats.granted = 0;
    popups->stats.denied_no_gesture = 0;
    popups->stats.denied_budget = 0;
}

int zd_bp_popup_request(struct zd_bp_popups *popups,
                        const struct zd_bp_origin *origin, uint64_t now_tick,
                        uint32_t user_gesture) {
    uint32_t i, slot = ZD_BP_POPUP_SLOTS;
    if (!popups || !zd_bp_origin_valid(origin) || origin->opaque)
        return BP_EINVAL;
    ++popups->stats.requested;
    /* A popup needs a user gesture; an unsolicited popup is denied. */
    if (!user_gesture) {
        ++popups->stats.denied_no_gesture;
        return BP_EPERM;
    }
    for (i = 0; i < ZD_BP_POPUP_SLOTS; ++i) {
        if (popups->origins[i].in_use &&
            bp_eq(popups->origins[i].origin, origin->canonical)) {
            slot = i;
            break;
        }
        if (!popups->origins[i].in_use && slot == ZD_BP_POPUP_SLOTS)
            slot = i;
    }
    if (slot == ZD_BP_POPUP_SLOTS)
        return BP_ENOSPC;
    if (!popups->origins[slot].in_use) {
        popups->origins[slot].in_use = 1;
        bp_copy(popups->origins[slot].origin, ZD_BP_ORIGIN_CAP,
                origin->canonical);
        popups->origins[slot].granted_in_window = 0;
        popups->origins[slot].window_start = now_tick;
    }
    if (now_tick >= popups->origins[slot].window_start &&
        now_tick - popups->origins[slot].window_start >=
            popups->window_ticks) {
        popups->origins[slot].window_start = now_tick;
        popups->origins[slot].granted_in_window = 0;
    }
    if (popups->origins[slot].granted_in_window >= popups->budget) {
        ++popups->stats.denied_budget;
        return BP_EAGAIN;
    }
    ++popups->origins[slot].granted_in_window;
    ++popups->stats.granted;
    return 0;
}

/* ---- background limits ---- */

void zd_bp_background_init(struct zd_bp_background *bg) {
    uint32_t i;
    if (!bg)
        return;
    for (i = 0; i < ZD_BP_POPUP_SLOTS; ++i) {
        bg->origins[i].in_use = 0;
        bg->origins[i].origin[0] = 0;
        bg->origins[i].count = 0;
    }
    bg->total = 0;
    bg->max_per_origin = ZD_BP_BG_MAX_PER_ORIGIN;
    bg->max_total = ZD_BP_BG_MAX_TOTAL;
    bg->stats.registered = 0;
    bg->stats.unregistered = 0;
    bg->stats.denied = 0;
    bg->stats.begun = 0;
    bg->stats.completed = 0;
    bg->stats.cancelled = 0;
    bg->stats.timed_out = 0;
    bg->stats.suspended = 0;
    bg->stats.resumed = 0;
    for (i = 0; i < ZD_BP_BG_MAX_INFLIGHT; ++i) {
        bg->work[i].token = 0;
        bg->work[i].state = 0;
        bg->work[i].cancelled = 0;
        bg->work[i].steps_done = 0;
        bg->work[i].steps_total = 0;
        bg->work[i].deadline = 0;
        bg->work[i].origin[0] = 0;
    }
    bg->next_token = 1;
}

int zd_bp_background_register(struct zd_bp_background *bg,
                              const struct zd_bp_origin *origin) {
    uint32_t i, slot = ZD_BP_POPUP_SLOTS;
    if (!bg || !zd_bp_origin_valid(origin) || origin->opaque)
        return BP_EINVAL;
    if (bg->total >= bg->max_total) {
        ++bg->stats.denied;
        return BP_ENOSPC;
    }
    for (i = 0; i < ZD_BP_POPUP_SLOTS; ++i) {
        if (bg->origins[i].in_use &&
            bp_eq(bg->origins[i].origin, origin->canonical)) {
            slot = i;
            break;
        }
        if (!bg->origins[i].in_use && slot == ZD_BP_POPUP_SLOTS)
            slot = i;
    }
    if (slot == ZD_BP_POPUP_SLOTS)
        return BP_ENOSPC;
    if (!bg->origins[slot].in_use) {
        bg->origins[slot].in_use = 1;
        bp_copy(bg->origins[slot].origin, ZD_BP_ORIGIN_CAP,
                origin->canonical);
        bg->origins[slot].count = 0;
    }
    if (bg->origins[slot].count >= bg->max_per_origin) {
        ++bg->stats.denied;
        return BP_ENOSPC;
    }
    ++bg->origins[slot].count;
    ++bg->total;
    ++bg->stats.registered;
    return 0;
}

int zd_bp_background_unregister(struct zd_bp_background *bg,
                                const struct zd_bp_origin *origin) {
    uint32_t i;
    if (!bg || !zd_bp_origin_valid(origin))
        return BP_EINVAL;
    for (i = 0; i < ZD_BP_POPUP_SLOTS; ++i) {
        if (bg->origins[i].in_use &&
            bp_eq(bg->origins[i].origin, origin->canonical) &&
            bg->origins[i].count > 0) {
            --bg->origins[i].count;
            if (bg->total > 0)
                --bg->total;
            ++bg->stats.unregistered;
            if (bg->origins[i].count == 0) {
                /* Last registration gone: its in-flight work items are
                 * cancelled immediately (slots freed, counted). */
                uint32_t w;
                for (w = 0; w < ZD_BP_BG_MAX_INFLIGHT; ++w) {
                    if (bg->work[w].token &&
                        bp_eq(bg->work[w].origin, origin->canonical)) {
                        bg->work[w].token = 0;
                        bg->work[w].state = 0;
                        ++bg->stats.cancelled;
                    }
                }
            }
            return 0;
        }
    }
    return BP_ENOENT;
}

uint32_t zd_bp_timer_interval(uint32_t background) {
    return background ? ZD_BP_BG_TIMER_INTERVAL : ZD_BP_FG_TIMER_INTERVAL;
}

static struct zd_bp_bg_work *bp_bg_find_work(struct zd_bp_background *bg,
                                             uint32_t token) {
    uint32_t i;
    if (!bg || !token)
        return 0;
    for (i = 0; i < ZD_BP_BG_MAX_INFLIGHT; ++i)
        if (bg->work[i].token == token)
            return &bg->work[i];
    return 0;
}

static void bp_bg_finish_work(struct zd_bp_bg_work *work) {
    work->token = 0;
    work->state = 0;
    work->cancelled = 0;
    work->steps_done = 0;
    work->steps_total = 0;
    work->deadline = 0;
    work->origin[0] = 0;
}

int zd_bp_background_begin_work(struct zd_bp_background *bg,
                                const struct zd_bp_origin *origin,
                                uint32_t steps_total,
                                uint64_t budget_ticks, uint64_t now_tick,
                                uint32_t *token_out) {
    uint32_t i, slot = ZD_BP_BG_MAX_INFLIGHT;
    struct zd_bp_bg_work *work;
    if (!bg || !zd_bp_origin_valid(origin) || origin->opaque ||
        !token_out || steps_total == 0 ||
        steps_total > ZD_BP_BG_MAX_STEPS)
        return BP_EINVAL;
    *token_out = 0;
    /* Work requires a live background registration for the origin. */
    for (i = 0; i < ZD_BP_POPUP_SLOTS; ++i) {
        if (bg->origins[i].in_use && bg->origins[i].count > 0 &&
            bp_eq(bg->origins[i].origin, origin->canonical))
            break;
    }
    if (i == ZD_BP_POPUP_SLOTS)
        return BP_ENOENT;
    for (i = 0; i < ZD_BP_BG_MAX_INFLIGHT; ++i) {
        if (!bg->work[i].token) {
            slot = i;
            break;
        }
    }
    if (slot == ZD_BP_BG_MAX_INFLIGHT)
        return BP_EBUSY;
    work = &bg->work[slot];
    if (bg->next_token == 0)
        bg->next_token = 1;
    work->token = bg->next_token++;
    work->state = ZD_BP_BG_WORK_RUNNING;
    work->cancelled = 0;
    work->steps_done = 0;
    work->steps_total = steps_total;
    work->deadline = budget_ticks ? now_tick + budget_ticks : 0;
    bp_copy(work->origin, ZD_BP_ORIGIN_CAP, origin->canonical);
    ++bg->stats.begun;
    *token_out = work->token;
    return 0;
}

int zd_bp_background_work_step(struct zd_bp_background *bg,
                               uint32_t token, uint64_t now_tick) {
    struct zd_bp_bg_work *work = bp_bg_find_work(bg, token);
    if (!work)
        return BP_ENOENT;
    if (work->cancelled) {
        ++bg->stats.cancelled;
        bp_bg_finish_work(work);
        return BP_ECANCELED;
    }
    if (work->state == ZD_BP_BG_WORK_SUSPENDED)
        return BP_EAGAIN;
    if (work->deadline && now_tick > work->deadline) {
        ++bg->stats.timed_out;
        bp_bg_finish_work(work);
        return BP_ETIMEDOUT;
    }
    ++work->steps_done;
    if (work->steps_done >= work->steps_total) {
        ++bg->stats.completed;
        bp_bg_finish_work(work);
        return 0;
    }
    return 1;
}

int zd_bp_background_suspend(struct zd_bp_background *bg, uint32_t token) {
    struct zd_bp_bg_work *work = bp_bg_find_work(bg, token);
    if (!work)
        return BP_ENOENT;
    if (work->state != ZD_BP_BG_WORK_RUNNING)
        return BP_EAGAIN;
    work->state = ZD_BP_BG_WORK_SUSPENDED;
    ++bg->stats.suspended;
    return 0;
}

int zd_bp_background_resume(struct zd_bp_background *bg, uint32_t token) {
    struct zd_bp_bg_work *work = bp_bg_find_work(bg, token);
    if (!work)
        return BP_ENOENT;
    if (work->state != ZD_BP_BG_WORK_SUSPENDED)
        return BP_EAGAIN;
    work->state = ZD_BP_BG_WORK_RUNNING;
    ++bg->stats.resumed;
    return 0;
}

int zd_bp_background_cancel(struct zd_bp_background *bg, uint32_t token) {
    struct zd_bp_bg_work *work = bp_bg_find_work(bg, token);
    if (!work)
        return BP_ENOENT;
    work->cancelled = 1;
    return 0;
}

int zd_bp_background_work_query(const struct zd_bp_background *bg,
                                uint32_t token, uint32_t *state_out,
                                uint32_t *steps_done_out) {
    uint32_t i;
    if (!bg || !token)
        return BP_ENOENT;
    for (i = 0; i < ZD_BP_BG_MAX_INFLIGHT; ++i) {
        if (bg->work[i].token == token) {
            if (state_out)
                *state_out = bg->work[i].state;
            if (steps_done_out)
                *steps_done_out = bg->work[i].steps_done;
            return 0;
        }
    }
    return BP_ENOENT;
}

/* ---- renderers ---- */

void zd_bp_renderers_init(struct zd_bp_renderers *rs) {
    uint32_t i;
    if (!rs)
        return;
    for (i = 0; i < ZD_BP_RENDERER_MAX; ++i) {
        rs->items[i].in_use = 0;
        rs->items[i].id = 0;
        rs->items[i].tab_id = 0;
        rs->items[i].origin[0] = 0;
        rs->items[i].bytes = 0;
        rs->items[i].limit = ZD_BP_RENDERER_MEMORY_LIMIT;
        rs->items[i].oom_killed = 0;
    }
    rs->next_id = 1;
    rs->total_bytes = 0;
    rs->total_limit = ZD_BP_RENDERER_TOTAL_LIMIT;
    rs->per_renderer_limit = ZD_BP_RENDERER_MEMORY_LIMIT;
    rs->stats.created = 0;
    rs->stats.destroyed = 0;
    rs->stats.per_limit_rejections = 0;
    rs->stats.total_limit_rejections = 0;
    rs->stats.oom_events = 0;
}

static struct zd_bp_renderer *renderer_find(struct zd_bp_renderers *rs,
                                            uint32_t id) {
    uint32_t i;
    for (i = 0; i < ZD_BP_RENDERER_MAX; ++i)
        if (rs->items[i].in_use && rs->items[i].id == id)
            return &rs->items[i];
    return 0;
}

int zd_bp_renderer_create(struct zd_bp_renderers *rs, uint32_t tab_id,
                          const struct zd_bp_origin *origin,
                          uint32_t *id_out) {
    uint32_t i;
    if (!rs || !zd_bp_origin_valid(origin))
        return BP_EINVAL;
    for (i = 0; i < ZD_BP_RENDERER_MAX; ++i) {
        if (!rs->items[i].in_use) {
            rs->items[i].in_use = 1;
            rs->items[i].id = rs->next_id++;
            if (rs->items[i].id == 0)
                rs->items[i].id = rs->next_id++;
            rs->items[i].tab_id = tab_id;
            bp_copy(rs->items[i].origin, ZD_BP_ORIGIN_CAP, origin->canonical);
            rs->items[i].bytes = 0;
            rs->items[i].limit = rs->per_renderer_limit;
            rs->items[i].oom_killed = 0;
            ++rs->stats.created;
            if (id_out)
                *id_out = rs->items[i].id;
            return 0;
        }
    }
    return BP_ENOSPC;
}

int zd_bp_renderer_charge(struct zd_bp_renderers *rs, uint32_t id,
                          uint64_t bytes) {
    struct zd_bp_renderer *r = renderer_find(rs, id);
    if (!r)
        return BP_ENOENT;
    if (r->oom_killed)
        return BP_EBUSY;
    {
        uint64_t limit = rs->per_renderer_limit;
        if (r->limit && r->limit < limit)
            limit = r->limit;
        r->limit = limit;
        if (bytes > limit || r->bytes > limit - bytes) {
        /* Per-renderer memory limit: the renderer is killed (OOM), its
         * memory is released, and the caller sees -28. */
        r->oom_killed = 1;
        if (rs->total_bytes >= r->bytes)
            rs->total_bytes -= r->bytes;
        else
            rs->total_bytes = 0;
        r->bytes = 0;
        ++rs->stats.per_limit_rejections;
        ++rs->stats.oom_events;
        return BP_ENOSPC;
        }
    }
    if (bytes > rs->total_limit || rs->total_bytes > rs->total_limit - bytes) {
        ++rs->stats.total_limit_rejections;
        return BP_ENOSPC;
    }
    r->bytes += bytes;
    rs->total_bytes += bytes;
    return 0;
}

int zd_bp_renderer_release(struct zd_bp_renderers *rs, uint32_t id) {
    struct zd_bp_renderer *r = renderer_find(rs, id);
    if (!r)
        return BP_ENOENT;
    if (rs->total_bytes >= r->bytes)
        rs->total_bytes -= r->bytes;
    else
        rs->total_bytes = 0;
    r->bytes = 0;
    return 0;
}

const struct zd_bp_renderer *zd_bp_renderer_find(
    const struct zd_bp_renderers *rs, uint32_t id) {
    uint32_t i;
    if (!rs)
        return 0;
    for (i = 0; i < ZD_BP_RENDERER_MAX; ++i)
        if (rs->items[i].in_use && rs->items[i].id == id)
            return &rs->items[i];
    return 0;
}

/* ---- crash loops ---- */

void zd_bp_crashes_init(struct zd_bp_crashes *crashes) {
    uint32_t i;
    if (!crashes)
        return;
    for (i = 0; i < ZD_BP_CRASH_SLOTS; ++i) {
        crashes->origins[i].in_use = 0;
        crashes->origins[i].origin[0] = 0;
        crashes->origins[i].crashes = 0;
        crashes->origins[i].window_start = 0;
        crashes->origins[i].crash_loop = 0;
        crashes->origins[i].backoff_until = 0;
        crashes->origins[i].backoff_ticks = 0;
        crashes->origins[i].total_crashes = 0;
    }
    crashes->window_ticks = ZD_BP_CRASH_WINDOW_TICKS;
    crashes->limit = ZD_BP_CRASH_LIMIT;
    crashes->stats.reported = 0;
    crashes->stats.loop_entered = 0;
    crashes->stats.auto_reloads_suppressed = 0;
    crashes->stats.auto_reloads_allowed = 0;
    crashes->stats.user_reloads = 0;
}

static struct zd_bp_crash_state *crash_slot(struct zd_bp_crashes *crashes,
                                            const struct zd_bp_origin *origin) {
    uint32_t i, free_slot = ZD_BP_CRASH_SLOTS;
    for (i = 0; i < ZD_BP_CRASH_SLOTS; ++i) {
        if (crashes->origins[i].in_use &&
            bp_eq(crashes->origins[i].origin, origin->canonical))
            return &crashes->origins[i];
        if (!crashes->origins[i].in_use && free_slot == ZD_BP_CRASH_SLOTS)
            free_slot = i;
    }
    if (free_slot == ZD_BP_CRASH_SLOTS)
        return 0;
    crashes->origins[free_slot].in_use = 1;
    bp_copy(crashes->origins[free_slot].origin, ZD_BP_ORIGIN_CAP,
            origin->canonical);
    crashes->origins[free_slot].crashes = 0;
    crashes->origins[free_slot].window_start = 0;
    crashes->origins[free_slot].crash_loop = 0;
    crashes->origins[free_slot].backoff_until = 0;
    crashes->origins[free_slot].backoff_ticks = 0;
    crashes->origins[free_slot].total_crashes = 0;
    return &crashes->origins[free_slot];
}

int zd_bp_crash_report(struct zd_bp_crashes *crashes,
                       const struct zd_bp_origin *origin, uint64_t now_tick) {
    struct zd_bp_crash_state *s;
    if (!crashes || !zd_bp_origin_valid(origin) || origin->opaque)
        return BP_EINVAL;
    s = crash_slot(crashes, origin);
    if (!s)
        return BP_ENOSPC;
    ++crashes->stats.reported;
    ++s->total_crashes;
    if (s->crashes == 0 ||
        (now_tick >= s->window_start &&
         now_tick - s->window_start >= crashes->window_ticks)) {
        s->window_start = now_tick;
        s->crashes = 0;
    }
    ++s->crashes;
    if (s->crashes >= crashes->limit) {
        /* Crash loop: auto-reload is suppressed and the backoff doubles. */
        if (!s->crash_loop) {
            ++crashes->stats.loop_entered;
            s->backoff_ticks = ZD_BP_CRASH_BASE_BACKOFF_TICKS;
        } else if (s->backoff_ticks < 100000U) {
            s->backoff_ticks *= 2U;
        }
        s->crash_loop = 1;
        s->backoff_until = now_tick + s->backoff_ticks;
        ++crashes->stats.auto_reloads_suppressed;
        return 0;
    }
    ++crashes->stats.auto_reloads_allowed;
    return 1;
}

int zd_bp_crash_may_reload(const struct zd_bp_crashes *crashes,
                           const struct zd_bp_origin *origin,
                           uint64_t now_tick) {
    uint32_t i;
    if (!crashes || !zd_bp_origin_valid(origin))
        return 0;
    for (i = 0; i < ZD_BP_CRASH_SLOTS; ++i) {
        if (crashes->origins[i].in_use &&
            bp_eq(crashes->origins[i].origin, origin->canonical)) {
            if (!crashes->origins[i].crash_loop)
                return 1;
            return now_tick >= crashes->origins[i].backoff_until ? 1 : 0;
        }
    }
    return 1;
}

int zd_bp_crash_user_reload(struct zd_bp_crashes *crashes,
                            const struct zd_bp_origin *origin,
                            uint64_t now_tick) {
    uint32_t i;
    if (!crashes || !zd_bp_origin_valid(origin) || origin->opaque)
        return BP_EINVAL;
    for (i = 0; i < ZD_BP_CRASH_SLOTS; ++i) {
        if (crashes->origins[i].in_use &&
            bp_eq(crashes->origins[i].origin, origin->canonical)) {
            if (crashes->origins[i].crash_loop &&
                now_tick < crashes->origins[i].backoff_until)
                return BP_EBUSY;
            crashes->origins[i].crash_loop = 0;
            crashes->origins[i].crashes = 0;
            crashes->origins[i].window_start = now_tick;
            crashes->origins[i].backoff_until = 0;
            crashes->origins[i].backoff_ticks = 0;
            ++crashes->stats.user_reloads;
            return 0;
        }
    }
    ++crashes->stats.user_reloads;
    return 0;
}

int zd_bp_crash_in_loop(const struct zd_bp_crashes *crashes,
                        const struct zd_bp_origin *origin) {
    uint32_t i;
    if (!crashes || !zd_bp_origin_valid(origin))
        return 0;
    for (i = 0; i < ZD_BP_CRASH_SLOTS; ++i)
        if (crashes->origins[i].in_use &&
            bp_eq(crashes->origins[i].origin, origin->canonical))
            return crashes->origins[i].crash_loop ? 1 : 0;
    return 0;
}

/* ---- browser update rollback ---- */

void zd_bp_update_init(struct zd_bp_update *upd, const char *initial_version) {
    if (!upd)
        return;
    upd->active = 1;
    bp_copy(upd->current, ZD_BP_UPDATE_VERSION_CAP,
            initial_version && initial_version[0] ? initial_version : "0.0.0");
    upd->previous[0] = 0;
    upd->failed[0] = 0;
    upd->current_healthy = 1;
    upd->updates = 0;
    upd->rollbacks = 0;
    upd->stats.activated = 0;
    upd->stats.health_passed = 0;
    upd->stats.health_failed = 0;
    upd->stats.rollback_events = 0;
    upd->stats.rejected_versions = 0;
    upd->stats.rollback_failures = 0;
}

int zd_bp_update_activate(struct zd_bp_update *upd, const char *version) {
    if (!upd || !upd->active || !version || !version[0] ||
        bp_len(version) >= ZD_BP_UPDATE_VERSION_CAP)
        return BP_EINVAL;
    if (bp_eq(version, upd->current))
        return BP_EINVAL;
    if (upd->failed[0] && bp_eq(version, upd->failed)) {
        /* A build that failed its health check is never re-activated. */
        ++upd->stats.rejected_versions;
        return BP_EPERM;
    }
    bp_copy(upd->previous, ZD_BP_UPDATE_VERSION_CAP, upd->current);
    bp_copy(upd->current, ZD_BP_UPDATE_VERSION_CAP, version);
    upd->current_healthy = 0;
    ++upd->updates;
    ++upd->stats.activated;
    return 0;
}

int zd_bp_update_health(struct zd_bp_update *upd, int healthy) {
    if (!upd || !upd->active)
        return BP_EINVAL;
    if (healthy) {
        upd->current_healthy = 1;
        ++upd->stats.health_passed;
        return 0;
    }
    ++upd->stats.health_failed;
    upd->current_healthy = 0;
    if (!upd->previous[0]) {
        /* First build failed: nothing to roll back to. */
        bp_copy(upd->failed, ZD_BP_UPDATE_VERSION_CAP, upd->current);
        ++upd->stats.rollback_failures;
        return BP_EBUSY;
    }
    bp_copy(upd->failed, ZD_BP_UPDATE_VERSION_CAP, upd->current);
    bp_copy(upd->current, ZD_BP_UPDATE_VERSION_CAP, upd->previous);
    upd->previous[0] = 0;
    upd->current_healthy = 1;
    ++upd->rollbacks;
    ++upd->stats.rollback_events;
    return 1;
}

const char *zd_bp_update_version(const struct zd_bp_update *upd) {
    return upd ? upd->current : "";
}

/* ---- malformed-content validators ---- */

static void scan_reset(struct zd_bp_scan_result *out) {
    if (!out)
        return;
    out->tokens = 0;
    out->rejected = 0;
    out->truncated = 0;
    out->scripts = 0;
    out->event_handlers = 0;
    out->dangerous_urls = 0;
    out->max_depth = 0;
}

static int ci_match_at(const char *data, uint32_t len, uint32_t pos,
                       const char *needle) {
    uint32_t i = 0;
    while (needle[i]) {
        if (pos + i >= len)
            return 0;
        if (bp_lower(data[pos + i]) != bp_lower(needle[i]))
            return 0;
        ++i;
    }
    return 1;
}

int zd_bp_scan_html(const char *data, uint32_t len,
                    struct zd_bp_scan_result *out) {
    uint32_t i = 0, depth = 0;
    uint32_t scan_len;
    if (!out)
        return BP_EINVAL;
    if (!data)
        return BP_EINVAL;
    scan_reset(out);
    scan_len = len > ZD_BP_SCAN_MAX_BYTES ? ZD_BP_SCAN_MAX_BYTES : len;
    if (scan_len < len)
        out->truncated = 1;
    while (i < scan_len) {
        if (data[i] != '<') {
            ++i;
            continue;
        }
        ++out->tokens;
        if (i + 1 < scan_len && data[i + 1] == '/') {
            if (depth > 0)
                --depth;
            i += 2;
            continue;
        }
        if (i + 1 < scan_len && data[i + 1] == '!') {
            /* comment/doctype: skip to the next '>' */
            i += 2;
            while (i < scan_len && data[i] != '>')
                ++i;
            ++i;
            continue;
        }
        {
            uint32_t name_start = i + 1;
            uint32_t j = name_start;
            while (j < scan_len &&
                   ((data[j] >= 'a' && data[j] <= 'z') ||
                    (data[j] >= 'A' && data[j] <= 'Z') ||
                    (data[j] >= '0' && data[j] <= '9')))
                ++j;
            ++depth;
            if (depth > out->max_depth)
                out->max_depth = depth;
            if (depth > 128) {
                ++out->rejected; /* excessive nesting: fail closed */
                return BP_EINVAL;
            }
            if (j - name_start == 6 &&
                ci_match_at(data, scan_len, name_start, "script")) {
                ++out->scripts;
                /* skip the script body to its closing tag */
                while (j + 8 < scan_len &&
                       !ci_match_at(data, scan_len, j, "</script"))
                    ++j;
                i = j;
                continue;
            }
            /* attributes until '>' */
            while (j < scan_len && data[j] != '>') {
                if ((data[j] == 'o' || data[j] == 'O') && j + 1 < scan_len &&
                    (data[j + 1] == 'n' || data[j + 1] == 'N')) {
                    /* on* event-handler attribute */
                    uint32_t k = j + 2;
                    while (k < scan_len &&
                           ((data[k] >= 'a' && data[k] <= 'z') ||
                            (data[k] >= 'A' && data[k] <= 'Z')))
                        ++k;
                    if (k > j + 2 && k < scan_len &&
                        (data[k] == ' ' || data[k] == '=' ||
                         data[k] == '\t' || data[k] == '\n'))
                        ++out->event_handlers;
                }
                if ((data[j] == 'j' || data[j] == 'J') &&
                    ci_match_at(data, scan_len, j, "javascript:"))
                    ++out->dangerous_urls;
                ++j;
            }
            i = j + 1;
        }
    }
    return 0;
}

int zd_bp_sanitize_html(const char *data, uint32_t len, char *out,
                        uint32_t cap) {
    uint32_t i = 0, o = 0;
    uint32_t scan_len;
    if (!data || !out || cap == 0)
        return BP_EINVAL;
    scan_len = len > ZD_BP_SCAN_MAX_BYTES ? ZD_BP_SCAN_MAX_BYTES : len;
    while (i < scan_len) {
        if (data[i] != '<') {
            if (o + 1 < cap)
                out[o++] = data[i];
            ++i;
            continue;
        }
        /* <script ...> ... </script> block: dropped entirely. */
        if (i + 8 < scan_len &&
            ci_match_at(data, scan_len, i + 1, "script")) {
            uint32_t j = i + 7;
            while (j + 9 <= scan_len &&
                   !ci_match_at(data, scan_len, j, "</script>"))
                ++j;
            if (j + 9 <= scan_len)
                i = j + 9;
            else
                i = scan_len; /* unterminated script: drop to the end */
            continue;
        }
        /* Find the end of this tag. */
        {
            uint32_t tag_end = i + 1;
            while (tag_end < scan_len && data[tag_end] != '>')
                ++tag_end;
            /* Closing tags, comments, doctypes: copied as-is (no hazard). */
            if (tag_end < scan_len &&
                (data[i + 1] == '/' || data[i + 1] == '!' || data[i + 1] == '?')) {
                uint32_t k = i;
                while (k <= tag_end && o + 1 < cap)
                    out[o++] = data[k++];
                i = (tag_end < scan_len) ? tag_end + 1 : scan_len;
                continue;
            }
            /* Opening tag: emit '<' and the tag name. */
            if (o + 1 < cap)
                out[o++] = '<';
            {
                uint32_t k = i + 1;
                while (k < tag_end && data[k] != ' ' && data[k] != '\t' &&
                       data[k] != '\n' && data[k] != '\r' && data[k] != '/') {
                    if (o + 1 < cap)
                        out[o++] = data[k];
                    ++k;
                }
                /* Attributes: copy the safe ones verbatim, drop on* handlers
                 * and javascript: URLs. */
                while (k < tag_end) {
                    while (k < tag_end && (data[k] == ' ' || data[k] == '\t' ||
                                           data[k] == '\n' || data[k] == '\r'))
                        ++k;
                    if (k >= tag_end || data[k] == '/')
                        break;
                    {
                        uint32_t name_start = k;
                        uint32_t name_end, value_start = 0, value_end = 0;
                        int skip = 0, has_value = 0;
                        while (k < tag_end && data[k] != '=' && data[k] != ' ' &&
                               data[k] != '\t' && data[k] != '\n' &&
                               data[k] != '\r' && data[k] != '/')
                            ++k;
                        name_end = k;
                        if (name_end == name_start) {
                            /* stray '=' or punctuation: skip one byte */
                            ++k;
                            continue;
                        }
                        if ((data[name_start] == 'o' || data[name_start] == 'O') &&
                            name_end - name_start > 1 &&
                            (data[name_start + 1] == 'n' ||
                             data[name_start + 1] == 'N')) {
                            skip = 1; /* on* event handler */
                        }
                        if (k < tag_end && data[k] == '=') {
                            char quote = 0;
                            has_value = 1;
                            ++k;
                            if (k < tag_end && (data[k] == '"' || data[k] == '\'')) {
                                quote = data[k++];
                            }
                            value_start = k;
                            if (quote) {
                                while (k < tag_end && data[k] != quote)
                                    ++k;
                                value_end = k;
                                if (k < tag_end)
                                    ++k; /* consume closing quote */
                            } else {
                                while (k < tag_end && data[k] != ' ' &&
                                       data[k] != '\t' && data[k] != '\n' &&
                                       data[k] != '\r' && data[k] != '/')
                                    ++k;
                                value_end = k;
                            }
                            if (value_start < value_end &&
                                ci_match_at(data, scan_len, value_start,
                                            "javascript:"))
                                skip = 1;
                        }
                        if (skip)
                            continue;
                        if (o + 1 < cap)
                            out[o++] = ' ';
                        {
                            uint32_t x = name_start;
                            while (x < name_end && o + 1 < cap)
                                out[o++] = data[x++];
                        }
                        if (has_value) {
                            if (o + 1 < cap)
                                out[o++] = '=';
                            if (o + 1 < cap)
                                out[o++] = '"';
                            {
                                uint32_t x = value_start;
                                while (x < value_end && o + 2 < cap)
                                    out[o++] = data[x++];
                            }
                            if (o + 1 < cap)
                                out[o++] = '"';
                        }
                    }
                }
                if (o + 1 < cap)
                    out[o++] = '>';
                i = (tag_end < scan_len) ? tag_end + 1 : scan_len;
            }
        }
    }
    if (cap > 0) {
        if (o >= cap)
            o = cap - 1;
        out[o] = 0;
    }
    return (int)o;
}

int zd_bp_scan_css(const char *data, uint32_t len,
                   struct zd_bp_scan_result *out) {
    uint32_t i = 0, depth = 0;
    uint32_t scan_len;
    if (!out)
        return BP_EINVAL;
    if (!data)
        return BP_EINVAL;
    scan_reset(out);
    scan_len = len > ZD_BP_SCAN_MAX_BYTES ? ZD_BP_SCAN_MAX_BYTES : len;
    if (scan_len < len)
        out->truncated = 1;
    while (i < scan_len) {
        char c = data[i];
        if (c == '/' && i + 1 < scan_len && data[i + 1] == '*') {
            /* comment: must terminate inside the bounded scan */
            uint32_t j = i + 2;
            while (j + 1 < scan_len &&
                   !(data[j] == '*' && data[j + 1] == '/'))
                ++j;
            if (j + 1 >= scan_len) {
                ++out->rejected;
                return BP_EINVAL;
            }
            i = j + 2;
            continue;
        }
        if (c == '{') {
            ++depth;
            ++out->tokens;
            if (depth > out->max_depth)
                out->max_depth = depth;
            if (depth > 64) {
                ++out->rejected;
                return BP_EINVAL;
            }
        } else if (c == '}') {
            if (depth == 0) {
                ++out->rejected;
                return BP_EINVAL;
            }
            --depth;
        } else if ((c == 'e' || c == 'E') &&
                   ci_match_at(data, scan_len, i, "expression(")) {
            ++out->dangerous_urls;
            ++out->rejected;
            return BP_EINVAL;
        } else if ((c == 'j' || c == 'J') &&
                   ci_match_at(data, scan_len, i, "javascript:")) {
            ++out->dangerous_urls;
            ++out->rejected;
            return BP_EINVAL;
        }
        ++i;
    }
    if (depth != 0) {
        ++out->rejected;
        return BP_EINVAL; /* unbalanced braces */
    }
    return 0;
}

int zd_bp_scan_js(const char *data, uint32_t len,
                  struct zd_bp_scan_result *out) {
    uint32_t i = 0, depth = 0, token_run = 0;
    uint32_t scan_len;
    if (!out)
        return BP_EINVAL;
    if (!data)
        return BP_EINVAL;
    scan_reset(out);
    scan_len = len > ZD_BP_SCAN_MAX_BYTES ? ZD_BP_SCAN_MAX_BYTES : len;
    if (scan_len < len)
        out->truncated = 1;
    while (i < scan_len) {
        char c = data[i];
        if (c == '/' && i + 1 < scan_len && data[i + 1] == '/') {
            while (i < scan_len && data[i] != '\n')
                ++i;
            continue;
        }
        if (c == '/' && i + 1 < scan_len && data[i + 1] == '*') {
            uint32_t j = i + 2;
            while (j + 1 < scan_len &&
                   !(data[j] == '*' && data[j + 1] == '/'))
                ++j;
            if (j + 1 >= scan_len) {
                ++out->rejected;
                return BP_EINVAL;
            }
            i = j + 2;
            continue;
        }
        if (c == '"' || c == '\'') {
            char quote = c;
            uint32_t j = i + 1;
            while (j < scan_len && data[j] != quote) {
                if (data[j] == '\\')
                    ++j;
                ++j;
            }
            if (j >= scan_len) {
                ++out->rejected;
                return BP_EINVAL; /* unterminated string */
            }
            i = j + 1;
            token_run = 0;
            continue;
        }
        if (c == '{') {
            ++depth;
            if (depth > out->max_depth)
                out->max_depth = depth;
            if (depth > 64) {
                ++out->rejected;
                return BP_EINVAL;
            }
            ++out->tokens;
        } else if (c == '}') {
            if (depth == 0) {
                ++out->rejected;
                return BP_EINVAL;
            }
            --depth;
        }
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
            ++token_run;
            if (token_run > 64) {
                /* no single token may run unbounded */
                ++out->rejected;
                return BP_EINVAL;
            }
        } else {
            token_run = 0;
        }
        ++i;
    }
    if (depth != 0) {
        ++out->rejected;
        return BP_EINVAL;
    }
    return 0;
}

static uint32_t le32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int zd_bp_scan_media(const unsigned char *data, uint32_t len,
                     struct zd_bp_scan_result *out) {
    if (!out)
        return BP_EINVAL;
    if (!data)
        return BP_EINVAL;
    scan_reset(out);
    if (len < 8) {
        ++out->rejected;
        return BP_EINVAL;
    }
    if ((data[0] == 'R' && data[1] == 'I' && data[2] == 'F' && data[3] == 'F') &&
        len >= 12 && data[8] == 'W' && data[9] == 'A' && data[10] == 'V' &&
        data[11] == 'E') {
        /* RIFF/WAVE: declared payload length must fit the buffer. */
        uint32_t size = le32(data + 4);
        ++out->tokens;
        if (size > 0xFFFFFFF0U || size + 8U > len) {
            ++out->rejected;
            return BP_EINVAL;
        }
        return 0;
    }
    /* ISO-BMFF (mp4/mov): walk boxes, every declared size must fit. */
    {
        uint32_t pos = 0;
        while (pos + 8 <= len) {
            uint32_t size = le32(data + pos);
            ++out->tokens;
            if (size == 0)
                break; /* extends to the end of the file: valid */
            if (size == 1) {
                if (pos + 16 > len) {
                    ++out->rejected;
                    return BP_EINVAL;
                }
                size = le32(data + pos + 8); /* low 32 bits (bounded check) */
                if (size < 16) {
                    ++out->rejected;
                    return BP_EINVAL;
                }
            }
            if (size < 8 || size > len - pos) {
                ++out->rejected;
                return BP_EINVAL;
            }
            pos += size;
        }
        return 0;
    }
}

int zd_bp_scan_font_glyph(uint32_t code) {
    /* The compiled-in 8x8 font covers printable ASCII 0x20..0x7E. */
    return (code >= 0x20U && code <= 0x7EU) ? 1 : 0;
}

/* ---- renderer sandbox ---- */

uint32_t zd_bp_renderer_sandbox_mask(void) {
    /* Display output only: no filesystem, no network, no spawn, no device. */
    return 1u << ZD_SB_DISPLAY;
}

int zd_bp_renderer_sandbox_provision(struct zd_sandbox *sb) {
    if (!sb)
        return BP_EINVAL;
    return zd_sandbox_define(sb, "renderer", zd_bp_renderer_sandbox_mask());
}

int zd_bp_renderer_sandbox_check(struct zd_sandbox *sb, int cls) {
    if (!sb)
        return -1; /* fail closed, matching the sandbox core's deny code */
    return zd_sandbox_check(sb, "renderer", cls);
}
