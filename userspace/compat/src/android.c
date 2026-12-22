#include <zeroos/compat/android.h>

static uint32_t za_len(const char *s) {
    uint32_t n = 0;
    while (s && s[n])
        ++n;
    return n;
}

static uint32_t za_len_bounded(const char *s, uint32_t cap) {
    uint32_t n=0;
    if (!s)
        return 0;
    while (n<cap && s[n])
        ++n;
    return n;
}

static int za_safe_storage_root(const char *path) {
    uint32_t len=za_len_bounded(path,ZANDROID_PATH_MAX);
    uint32_t start=1;
    if (!path || len<2U || len>=ZANDROID_PATH_MAX || path[0]!='/')
        return 0;
    if (path[len-1U]=='/')
        return 0;
    for (uint32_t i=1; i<=len; ++i) {
        unsigned char ch=(unsigned char)path[i];
        if (ch==0 || ch=='/') {
            uint32_t component_len=i-start;
            if (!component_len ||
                (component_len==1U && path[start]=='.') ||
                (component_len==2U && path[start]=='.' &&
                 path[start+1U]=='.'))
                return 0;
            start=i+1U;
        } else if (ch<0x20U || ch==0x7fU || ch=='\\' || ch==':') {
            return 0;
        }
    }
    return 1;
}

static void za_copy(char *dst, const char *src, uint32_t cap) {
    uint32_t i = 0;
    if (!cap)
        return;
    while (src && src[i] && i + 1 < cap) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = 0;
}

static int za_eq(const char *a, const char *b) {
    uint32_t i = 0;
    while (a && b && a[i] && b[i]) {
        if (a[i] != b[i])
            return 0;
        ++i;
    }
    return (!a && !b) || (a && b && a[i] == 0 && b[i] == 0);
}

static int za_path_has_bad_components(const char *path) {
    uint32_t len=za_len(path);
    uint32_t start=1;
    if (!path || path[0]!='/')
        return 1;
    for (uint32_t i=1; i<=len; ++i) {
        unsigned char ch=(unsigned char)path[i];
        if (ch==0 || ch=='/') {
            uint32_t n=i-start;
            if ((n==1U && path[start]=='.') ||
                (n==2U && path[start]=='.' && path[start+1U]=='.') ||
                (!n && i!=len))
                return 1;
            start=i+1U;
        } else if (ch<0x20U || ch==0x7fU || ch=='\\') {
            return 1;
        }
    }
    return 0;
}

static int za_valid_permission(uint32_t perm_bit) {
    return perm_bit && !(perm_bit & (perm_bit - 1U)) &&
           (perm_bit & ZANDROID_PERM_ALL) != 0;
}

static struct zandroid_app *find_app(struct zandroid_runtime *rt, const char *package_name) {
    if (!rt || !package_name || !package_name[0])
        return 0;
    for (uint32_t i = 0; i < ZANDROID_MAX_APPS; ++i) {
        if (rt->apps[i].used && za_eq(rt->apps[i].apk.package_name, package_name))
            return &rt->apps[i];
    }
    return 0;
}

static uint64_t za_resident_sum(const struct zandroid_runtime *rt,
                                const struct zandroid_app *skip,
                                uint32_t replacement_bytes) {
    uint64_t total=0;
    for (uint32_t i=0; i<ZANDROID_MAX_APPS; ++i) {
        const struct zandroid_app *app=&rt->apps[i];
        if (!app->used || app==skip)
            continue;
        total+=app->resident_bytes;
    }
    return total+replacement_bytes;
}

static uint32_t za_overhead(enum zandroid_runtime_state state) {
    if (state==ZANDROID_RT_DORMANT)
        return 0;
    if (state==ZANDROID_RT_SUSPENDED)
        return ZANDROID_RUNTIME_SUSPENDED_BYTES;
    return ZANDROID_RUNTIME_WARM_BYTES;
}

static int za_total_for(const struct zandroid_runtime *rt,
                        enum zandroid_runtime_state state,
                        uint64_t app_bytes, uint32_t *out_total) {
    uint64_t total=app_bytes+za_overhead(state);
    if (total>UINT32_MAX ||
        (rt->memory_budget_bytes && total>rt->memory_budget_bytes))
        return ZANDROID_NOSPACE;
    if (out_total)
        *out_total=(uint32_t)total;
    return ZANDROID_OK;
}

void zandroid_init(struct zandroid_runtime *rt, const char *storage_root) {
    if (!rt)
        return;
    for (uint32_t i = 0; i < sizeof(*rt); ++i)
        ((uint8_t *)rt)[i] = 0;
    rt->state = ZANDROID_RT_DORMANT;
    rt->total_resident_bytes = 0;
    if (za_safe_storage_root(storage_root))
        za_copy(rt->storage_root, storage_root, sizeof(rt->storage_root));
    else
        za_copy(rt->storage_root, "/data/android", sizeof(rt->storage_root));
}

int zandroid_runtime_wake(struct zandroid_runtime *rt) {
    uint32_t total;
    if (!rt)
        return ZANDROID_BADARG;
    if (rt->state==ZANDROID_RT_DORMANT || rt->state==ZANDROID_RT_SUSPENDED) {
        if (za_total_for(rt,ZANDROID_RT_WARM,
                         za_resident_sum(rt,0,0),&total)!=ZANDROID_OK)
            return ZANDROID_NOSPACE;
        rt->state=ZANDROID_RT_WARM;
        rt->total_resident_bytes=total;
        rt->stats.runtime_wakeups++;
    }
    return ZANDROID_OK;
}

int zandroid_runtime_suspend(struct zandroid_runtime *rt) {
    uint64_t app_bytes=0;
    uint32_t total;
    if (!rt)
        return ZANDROID_BADARG;
    if (rt->state==ZANDROID_RT_DORMANT ||
        rt->state==ZANDROID_RT_SUSPENDED)
        return ZANDROID_OK;

    for (uint32_t i=0; i<ZANDROID_MAX_APPS; ++i) {
        const struct zandroid_app *app=&rt->apps[i];
        if (!app->used)
            continue;
        app_bytes+=(app->state==ZANDROID_APP_RUNNING) ?
                   app->resident_bytes/2U : app->resident_bytes;
    }
    if (za_total_for(rt,ZANDROID_RT_SUSPENDED,app_bytes,&total)!=ZANDROID_OK)
        return ZANDROID_NOSPACE;

    for (uint32_t i=0; i<ZANDROID_MAX_APPS; ++i) {
        struct zandroid_app *app=&rt->apps[i];
        if (app->used && app->state==ZANDROID_APP_RUNNING) {
            app->state=ZANDROID_APP_PAUSED;
            app->resident_bytes/=2U;
        }
    }
    rt->state=ZANDROID_RT_SUSPENDED;
    rt->total_resident_bytes=total;
    return ZANDROID_OK;
}

int zandroid_runtime_stop(struct zandroid_runtime *rt) {
    if (!rt)
        return ZANDROID_BADARG;
    for (uint32_t i=0; i<ZANDROID_MAX_APPS; ++i) {
        if (rt->apps[i].used) {
            rt->apps[i].state=ZANDROID_APP_STOPPED;
            rt->apps[i].resident_bytes=0;
        }
    }
    rt->state=ZANDROID_RT_DORMANT;
    rt->total_resident_bytes=0;
    return ZANDROID_OK;
}

int zandroid_set_memory_budget(struct zandroid_runtime *rt, uint32_t budget_bytes) {
    uint32_t total;
    uint32_t old_budget;
    if (!rt)
        return ZANDROID_BADARG;
    old_budget=rt->memory_budget_bytes;
    rt->memory_budget_bytes=budget_bytes;
    if (za_total_for(rt,rt->state,za_resident_sum(rt,0,0),&total)!=ZANDROID_OK) {
        rt->memory_budget_bytes=old_budget;
        return ZANDROID_NOSPACE;
    }
    rt->total_resident_bytes=total;
    return ZANDROID_OK;
}

int zandroid_set_app_memory_limit(struct zandroid_runtime *rt,
                                  const char *package_name,
                                  uint32_t limit_bytes) {
    struct zandroid_app *app;
    if (!rt || !package_name)
        return ZANDROID_BADARG;
    app=find_app(rt,package_name);
    if (!app)
        return ZANDROID_NOTFOUND;
    if (limit_bytes && app->resident_bytes>limit_bytes)
        return ZANDROID_NOSPACE;
    app->memory_limit_bytes=limit_bytes;
    return ZANDROID_OK;
}

int zandroid_install_apk(struct zandroid_runtime *rt, const struct zandroid_apk_info *apk) {
    if (!rt || !apk || !apk->package_name[0])
        return ZANDROID_BADARG;
    if (apk->target_sdk < 21 || apk->target_sdk > 36)
        return ZANDROID_UNSUPPORTED;
    /* Dual-ABI package metadata gate only: accepting an ABI here does not
     * claim a runtime backend can execute it. */
    if (apk->abi != ZANDROID_ABI_ARM64_V8A &&
        apk->abi != ZANDROID_ABI_X86_64)
        return ZANDROID_UNSUPPORTED;
    if (find_app(rt, apk->package_name))
        return ZANDROID_BADSTATE; /* already installed */

    for (uint32_t i = 0; i < ZANDROID_MAX_APPS; ++i) {
        if (!rt->apps[i].used) {
            rt->apps[i].apk = *apk;
            /* Safe default: every permission, including network, needs a grant. */
            rt->apps[i].apk.granted_perms = 0;
            rt->apps[i].state = ZANDROID_APP_INSTALLED;
            rt->apps[i].uid = 10000 + i;
            rt->apps[i].resident_bytes = 0;
            rt->apps[i].memory_limit_bytes = 0;
            rt->apps[i].crashes = 0;
            rt->apps[i].used = 1;
            rt->stats.apps_installed++;
            return ZANDROID_OK;
        }
    }
    return ZANDROID_NOSPACE;
}

int zandroid_uninstall_app(struct zandroid_runtime *rt, const char *package_name) {
    struct zandroid_app *app = find_app(rt, package_name);
    if (!app)
        return ZANDROID_NOTFOUND;
    if (app->state == ZANDROID_APP_RUNNING ||
        app->state == ZANDROID_APP_PAUSED)
        return ZANDROID_BADSTATE;

    /* Cancel any active notifications from this package */
    for (uint32_t i = 0; i < ZANDROID_MAX_NOTIFICATIONS; ++i) {
        if (rt->notifications[i].active && za_eq(rt->notifications[i].package_name, package_name))
            rt->notifications[i].active = 0;
    }

    app->used = 0;
    app->state = ZANDROID_APP_NONE;
    app->resident_bytes = 0;
    app->memory_limit_bytes = 0;
    app->apk.granted_perms = 0;
    return ZANDROID_OK;
}

int zandroid_start_app(struct zandroid_runtime *rt, const char *package_name, uint32_t initial_heap_bytes) {
    struct zandroid_app *app;
    uint32_t heap_bytes, total;
    uint64_t other_app_bytes;
    int resuming_paused;
    if (!rt || !package_name)
        return ZANDROID_BADARG;
    app=find_app(rt,package_name);
    if (!app)
        return ZANDROID_NOTFOUND;
    if (app->state!=ZANDROID_APP_INSTALLED &&
        app->state!=ZANDROID_APP_STOPPED &&
        app->state!=ZANDROID_APP_PAUSED)
        return ZANDROID_BADSTATE;

    resuming_paused=app->state==ZANDROID_APP_PAUSED;
    heap_bytes=resuming_paused ? app->resident_bytes :
               (initial_heap_bytes ? initial_heap_bytes : (4U*1024U*1024U));
    if (app->memory_limit_bytes && heap_bytes>app->memory_limit_bytes)
        return ZANDROID_NOSPACE;

    other_app_bytes=za_resident_sum(rt,app,heap_bytes);
    if (za_total_for(rt,ZANDROID_RT_ACTIVE,other_app_bytes,&total)!=ZANDROID_OK)
        return ZANDROID_NOSPACE;

    /* Commit state only after the complete admission check succeeds. */
    if (rt->state==ZANDROID_RT_DORMANT || rt->state==ZANDROID_RT_SUSPENDED)
        rt->stats.runtime_wakeups++;
    rt->state=ZANDROID_RT_ACTIVE;
    app->state=ZANDROID_APP_RUNNING;
    app->resident_bytes=heap_bytes;
    rt->total_resident_bytes=total;
    rt->stats.apps_started++;
    return ZANDROID_OK;
}

int zandroid_pause_app(struct zandroid_runtime *rt, const char *package_name) {
    struct zandroid_app *app = find_app(rt, package_name);
    if (!app)
        return ZANDROID_NOTFOUND;
    if (app->state != ZANDROID_APP_RUNNING)
        return ZANDROID_BADSTATE;
    app->state = ZANDROID_APP_PAUSED;
    return ZANDROID_OK;
}

int zandroid_stop_app(struct zandroid_runtime *rt, const char *package_name) {
    struct zandroid_app *app;
    uint32_t total;
    int any_live=0;
    if (!rt || !package_name)
        return ZANDROID_BADARG;
    app=find_app(rt,package_name);
    if (!app)
        return ZANDROID_NOTFOUND;
    if (app->state!=ZANDROID_APP_RUNNING && app->state!=ZANDROID_APP_PAUSED)
        return ZANDROID_BADSTATE;

    app->resident_bytes=0;
    app->state=ZANDROID_APP_STOPPED;
    rt->stats.apps_stopped++;
    for (uint32_t i=0; i<ZANDROID_MAX_APPS; ++i)
        if (rt->apps[i].used &&
            (rt->apps[i].state==ZANDROID_APP_RUNNING ||
             rt->apps[i].state==ZANDROID_APP_PAUSED))
            any_live=1;
    if (!any_live && rt->state!=ZANDROID_RT_SUSPENDED)
        rt->state=ZANDROID_RT_WARM;
    if (za_total_for(rt,rt->state,za_resident_sum(rt,0,0),&total)!=ZANDROID_OK)
        return ZANDROID_NOSPACE; /* should be unreachable after resource release */
    rt->total_resident_bytes=total;
    return ZANDROID_OK;
}

int zandroid_crash_app(struct zandroid_runtime *rt, const char *package_name) {
    struct zandroid_app *app;
    uint32_t total;
    int any_live=0;
    if (!rt || !package_name)
        return ZANDROID_BADARG;
    app=find_app(rt,package_name);
    if (!app)
        return ZANDROID_NOTFOUND;
    if (app->state!=ZANDROID_APP_RUNNING)
        return ZANDROID_BADSTATE;

    app->resident_bytes=0;
    app->state=ZANDROID_APP_STOPPED;
    app->crashes++;
    rt->stats.apps_crashed++;
    for (uint32_t i=0; i<ZANDROID_MAX_APPS; ++i)
        if (rt->apps[i].used &&
            (rt->apps[i].state==ZANDROID_APP_RUNNING ||
             rt->apps[i].state==ZANDROID_APP_PAUSED))
            any_live=1;
    if (!any_live && rt->state!=ZANDROID_RT_SUSPENDED)
        rt->state=ZANDROID_RT_WARM;
    if (za_total_for(rt,rt->state,za_resident_sum(rt,0,0),&total)!=ZANDROID_OK)
        return ZANDROID_NOSPACE; /* should be unreachable after resource release */
    rt->total_resident_bytes=total;
    return ZANDROID_OK; /* fault isolation: runtime does NOT crash */
}

int zandroid_get_app_state(const struct zandroid_runtime *rt, const char *package_name, enum zandroid_app_state *out_state) {
    if (!rt || !package_name || !out_state)
        return ZANDROID_BADARG;
    for (uint32_t i = 0; i < ZANDROID_MAX_APPS; ++i) {
        if (rt->apps[i].used && za_eq(rt->apps[i].apk.package_name, package_name)) {
            *out_state = rt->apps[i].state;
            return ZANDROID_OK;
        }
    }
    return ZANDROID_NOTFOUND;
}

int zandroid_grant_permission(struct zandroid_runtime *rt, const char *package_name, uint32_t perm_bit) {
    struct zandroid_app *app;
    if (!rt || !package_name || !za_valid_permission(perm_bit))
        return ZANDROID_BADARG;
    app = find_app(rt, package_name);
    if (!app)
        return ZANDROID_NOTFOUND;
    if (!(app->apk.requested_perms & perm_bit))
        return ZANDROID_BADARG; /* app did not request this permission */
    app->apk.granted_perms |= perm_bit;
    return ZANDROID_OK;
}

int zandroid_revoke_permission(struct zandroid_runtime *rt, const char *package_name, uint32_t perm_bit) {
    struct zandroid_app *app;
    if (!rt || !package_name || !za_valid_permission(perm_bit))
        return ZANDROID_BADARG;
    app = find_app(rt, package_name);
    if (!app)
        return ZANDROID_NOTFOUND;
    app->apk.granted_perms &= ~perm_bit;
    if (perm_bit==ZANDROID_PERM_POST_NOTIFICATIONS) {
        for (uint32_t i=0; i<ZANDROID_MAX_NOTIFICATIONS; ++i)
            if (rt->notifications[i].active &&
                za_eq(rt->notifications[i].package_name,package_name))
                rt->notifications[i].active=0;
    }
    return ZANDROID_OK;
}

int zandroid_check_permission(const struct zandroid_runtime *rt, const char *package_name, uint32_t perm_bit) {
    if (!rt || !package_name || !za_valid_permission(perm_bit))
        return ZANDROID_BADARG;
    for (uint32_t i = 0; i < ZANDROID_MAX_APPS; ++i) {
        if (rt->apps[i].used && za_eq(rt->apps[i].apk.package_name, package_name)) {
            if (rt->apps[i].apk.granted_perms & perm_bit)
                return ZANDROID_OK;
            ((struct zandroid_runtime *)rt)->stats.permissions_rejected++;
            return ZANDROID_PERMISSION_DENIED;
        }
    }
    return ZANDROID_NOTFOUND;
}

int zandroid_reset_app_permissions(struct zandroid_runtime *rt, const char *package_name) {
    struct zandroid_app *app;
    if (!rt || !package_name)
        return ZANDROID_BADARG;
    app=find_app(rt,package_name);
    if (!app)
        return ZANDROID_NOTFOUND;
    app->apk.granted_perms=0;
    for (uint32_t i=0; i<ZANDROID_MAX_NOTIFICATIONS; ++i)
        if (rt->notifications[i].active &&
            za_eq(rt->notifications[i].package_name,package_name))
            rt->notifications[i].active=0;
    return ZANDROID_OK;
}

int zandroid_reset_app_settings(struct zandroid_runtime *rt, const char *package_name) {
    struct zandroid_app *app;
    int result=zandroid_reset_app_permissions(rt,package_name);
    if (result!=ZANDROID_OK)
        return result;
    app=find_app(rt,package_name);
    if (!app)
        return ZANDROID_NOTFOUND;
    app->memory_limit_bytes=0;
    return ZANDROID_OK;
}

int zandroid_translate_path(struct zandroid_runtime *rt, const char *package_name,
                            const char *guest_path, char *out_path, uint32_t out_cap) {
    struct zandroid_app *app;
    uint32_t root_len, package_len, suffix_len, prefix_len, out_len;
    const char *suffix;
    int shared_path;

    if (!rt || !package_name || !guest_path || !out_path || out_cap<2U)
        return ZANDROID_BADARG;
    app=find_app(rt,package_name);
    if (!app)
        return ZANDROID_NOTFOUND;
    if (za_path_has_bad_components(guest_path)) {
        rt->stats.path_traversals_blocked++;
        return ZANDROID_UNSUPPORTED;
    }

    root_len=za_len(rt->storage_root);
    package_len=za_len(app->apk.package_name);
    shared_path=guest_path[0]=='/' && guest_path[1]=='s' && guest_path[2]=='d' &&
                guest_path[3]=='c' && guest_path[4]=='a' && guest_path[5]=='r' &&
                guest_path[6]=='d' && (guest_path[7]==0 || guest_path[7]=='/');
    if (shared_path) {
        if (zandroid_check_permission(rt,package_name,
                                      ZANDROID_PERM_SHARED_STORAGE)!=ZANDROID_OK)
            return ZANDROID_PERMISSION_DENIED;
        suffix=guest_path+7;
        suffix_len=za_len(suffix);
        prefix_len=root_len+7U; /* "/shared" */
        out_len=prefix_len+suffix_len;
        if (out_len+1U>out_cap)
            return ZANDROID_NOSPACE;
        for (uint32_t i=0; i<root_len; ++i)
            out_path[i]=rt->storage_root[i];
        for (uint32_t i=0; i<7U; ++i)
            out_path[root_len+i]="/shared"[i];
        for (uint32_t i=0; i<suffix_len; ++i)
            out_path[prefix_len+i]=suffix[i];
        out_path[out_len]=0;
        return ZANDROID_OK;
    }

    if (guest_path[0]=='/' && guest_path[1]=='d' && guest_path[2]=='a' &&
        guest_path[3]=='t' && guest_path[4]=='a' &&
        (guest_path[5]==0 || guest_path[5]=='/')) {
        if (guest_path[5]=='/' && guest_path[6]=='d' &&
            guest_path[7]=='a' && guest_path[8]=='t' &&
            guest_path[9]=='a' && guest_path[10]=='/') {
            const char *explicit_pkg=guest_path+11;
            uint32_t i=0;
            while (i<package_len && explicit_pkg[i] &&
                   explicit_pkg[i]==app->apk.package_name[i])
                ++i;
            if (i!=package_len ||
                (explicit_pkg[i] && explicit_pkg[i]!='/')) {
                rt->stats.path_traversals_blocked++;
                return ZANDROID_UNSUPPORTED; /* cannot name another app's data */
            }
            suffix=explicit_pkg+i;
        } else {
            suffix=guest_path+5;
        }
        suffix_len=za_len(suffix);
        prefix_len=root_len+6U+package_len; /* "/data/" + package */
        out_len=prefix_len+suffix_len;
        if (out_len+1U>out_cap)
            return ZANDROID_NOSPACE;
        for (uint32_t i=0; i<root_len; ++i)
            out_path[i]=rt->storage_root[i];
        for (uint32_t i=0; i<6U; ++i)
            out_path[root_len+i]="/data/"[i];
        for (uint32_t i=0; i<package_len; ++i)
            out_path[root_len+6U+i]=app->apk.package_name[i];
        for (uint32_t i=0; i<suffix_len; ++i)
            out_path[prefix_len+i]=suffix[i];
        out_path[out_len]=0;
        return ZANDROID_OK;
    }

    rt->stats.path_traversals_blocked++;
    return ZANDROID_UNSUPPORTED;
}

int zandroid_bridge_submit_frame(struct zandroid_runtime *rt, const char *package_name,
                                 const struct zandroid_gfx_frame *frame) {
    if (!rt || !package_name || !frame)
        return ZANDROID_BADARG;
    struct zandroid_app *app = find_app(rt, package_name);
    if (!app || app->state != ZANDROID_APP_RUNNING)
        return ZANDROID_BADSTATE;
    if (frame->width == 0 || frame->height == 0 || frame->stride < frame->width)
        return ZANDROID_BADARG;

    rt->stats.frames_rendered++;
    return ZANDROID_OK;
}

int zandroid_bridge_post_notification(struct zandroid_runtime *rt, const char *package_name,
                                      uint32_t notif_id, const char *title, const char *text, uint32_t priority) {
    if (!rt || !package_name || !title || !text)
        return ZANDROID_BADARG;
    struct zandroid_app *app = find_app(rt, package_name);
    if (!app)
        return ZANDROID_NOTFOUND;
    /* Requires POST_NOTIFICATIONS permission */
    if (zandroid_check_permission(rt, package_name, ZANDROID_PERM_POST_NOTIFICATIONS) != ZANDROID_OK)
        return ZANDROID_PERMISSION_DENIED;

    for (uint32_t i = 0; i < ZANDROID_MAX_NOTIFICATIONS; ++i) {
        if (!rt->notifications[i].active ||
            (za_eq(rt->notifications[i].package_name, package_name) && rt->notifications[i].notification_id == notif_id)) {
            za_copy(rt->notifications[i].package_name, package_name, sizeof(rt->notifications[i].package_name));
            rt->notifications[i].notification_id = notif_id;
            za_copy(rt->notifications[i].title, title, sizeof(rt->notifications[i].title));
            za_copy(rt->notifications[i].text, text, sizeof(rt->notifications[i].text));
            rt->notifications[i].priority = priority;
            rt->notifications[i].active = 1;
            rt->stats.notifications_posted++;
            return ZANDROID_OK;
        }
    }
    return ZANDROID_NOSPACE;
}

int zandroid_bridge_cancel_notification(struct zandroid_runtime *rt, const char *package_name, uint32_t notif_id) {
    if (!rt || !package_name)
        return ZANDROID_BADARG;
    for (uint32_t i = 0; i < ZANDROID_MAX_NOTIFICATIONS; ++i) {
        if (rt->notifications[i].active &&
            za_eq(rt->notifications[i].package_name, package_name) &&
            rt->notifications[i].notification_id == notif_id) {
            rt->notifications[i].active = 0;
            return ZANDROID_OK;
        }
    }
    return ZANDROID_NOTFOUND;
}

int zandroid_bridge_inject_motion(struct zandroid_runtime *rt, const char *package_name,
                                  const struct zandroid_motion_event *motion) {
    if (!rt || !package_name || !motion)
        return ZANDROID_BADARG;
    struct zandroid_app *app = find_app(rt, package_name);
    if (!app || app->state != ZANDROID_APP_RUNNING)
        return ZANDROID_BADSTATE;
    return ZANDROID_OK;
}
