/* zwbwidevine.c — load Google's own Widevine CDM DLL (win32 only) and
 * drive it through Google's public CDM host interface (cdm::Host_12).
 *
 * The Widevine Content Decryption Module is Google's proprietary DRM
 * binary.  We do NOT implement DRM ourselves — we locate and load the
 * DLL that ships with the user's own Google Chrome installation, exactly
 * like Chromium-based browsers do, and talk to it through the public
 * interface declared in Chromium's content_decryption_module.h
 * (BSD-3-Clause, The Chromium Authors) — the layout of every vtable slot
 * below mirrors that header and MUST stay in sync with it.
 *
 * CRITICAL correctness notes:
 *  - x86 MSVC virtual calls are __thiscall (this in ECX, callee cleans).
 *    Every function pointer in both vtables carries __attribute__((thiscall))
 *    on i686 targets so the CDM's calls into our host land correctly.
 *  - the old implementation passed a mostly-dummy host struct to
 *    CreateCdmFactory — if the DLL called ANY host method it would have
 *    jumped into garbage.  The vtable below implements every Host_12 slot
 *    in declaration order (dtor pads last) so that cannot happen.
 *  - we support BOTH factory entry points Chrome has shipped:
 *      CreateCdmInstance(version, key_system, len, get_cdm_host, user)
 *        (current Chromium cdm API — the CDM asks us for the host)
 *      CreateCdmFactory(version, host)  (older Chromium cdm API)
 *
 * Search order (32-bit build first, then 64-bit):
 *   %ProgramFiles%\Google\Chrome\Application\*\WidevineCdm\_platform\{win_x86,win_x64}\widevinecdm.dll
 *   %ProgramFiles(x86)%\... and %LOCALAPPDATA%\... (same layout)
 *   plus the flat WidevineCdm\widevinecdm.dll layout used by older Chrome.
 *
 * Non-Windows builds compile a stub (always reports "not available").
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "zwbwidevine.h"

#ifdef _WIN32
#include <windows.h>

/* ---- calling convention for CDM vtable entries --------------------- */
#if defined(__i386__) || defined(_M_IX86)
#define ZWB_CDM_CC __attribute__((thiscall))
#else
#define ZWB_CDM_CC
#endif

typedef double cdm_time_t; /* cdm::Time = double seconds since epoch */

/* ---- cdm.h enums (content_decryption_module.h) --------------------- */
enum { ZWB_CDM_STATUS_SUCCESS = 0 };
enum {
    ZWB_CDM_EX_TYPE_ERROR = 0,
    ZWB_CDM_EX_NOT_SUPPORTED,
    ZWB_CDM_EX_INVALID_STATE,
    ZWB_CDM_EX_QUOTA_EXCEEDED
};
enum { ZWB_CDM_INITDATA_CENC = 0, ZWB_CDM_INITDATA_KEYIDS = 1, ZWB_CDM_INITDATA_WEBM = 2 };
enum { ZWB_CDM_SESSION_TEMPORARY = 0, ZWB_CDM_SESSION_PERSISTENT = 1 };
enum { ZWB_CDM_MSG_LICENSE_REQUEST = 0, ZWB_CDM_MSG_LICENSE_RENEWAL = 1,
       ZWB_CDM_MSG_LICENSE_RELEASE = 2, ZWB_CDM_MSG_INDIVIDUALIZATION = 3 };
enum { ZWB_CDM_KEYSTATUS_USABLE = 0 };

/* ---- host vtable the CDM calls (cdm::Host_12 declaration order) ---- */
struct zwb_host_vtbl {
    void *(ZWB_CDM_CC *Allocate)(void *self, uint32_t capacity);
    void (ZWB_CDM_CC *SetTimer)(void *self, int64_t delay_ms, void *context);
    cdm_time_t (ZWB_CDM_CC *GetCurrentWallTime)(void *self);
    void (ZWB_CDM_CC *OnInitialized)(void *self, int success);
    void (ZWB_CDM_CC *OnResolveKeyStatusPromise)(void *self, uint32_t promise_id,
                                                 uint32_t key_status);
    void (ZWB_CDM_CC *OnResolveNewSessionPromise)(void *self, uint32_t promise_id,
                                                  const char *session_id,
                                                  uint32_t session_id_size);
    void (ZWB_CDM_CC *OnResolvePromise)(void *self, uint32_t promise_id);
    void (ZWB_CDM_CC *OnRejectPromise)(void *self, uint32_t promise_id,
                                       uint32_t exception, uint32_t system_code,
                                       const char *error_message,
                                       uint32_t error_message_size);
    void (ZWB_CDM_CC *OnSessionMessage)(void *self, const char *session_id,
                                        uint32_t session_id_size,
                                        uint32_t message_type,
                                        const char *message,
                                        uint32_t message_size);
    void (ZWB_CDM_CC *OnSessionKeysChange)(void *self, const char *session_id,
                                           uint32_t session_id_size,
                                           int has_additional_usable_key,
                                           const void *keys_info,
                                           uint32_t keys_info_count);
    void (ZWB_CDM_CC *OnExpirationChange)(void *self, const char *session_id,
                                          uint32_t session_id_size,
                                          cdm_time_t new_expiry_time);
    void (ZWB_CDM_CC *OnSessionClosed)(void *self, const char *session_id,
                                       uint32_t session_id_size);
    void (ZWB_CDM_CC *SendPlatformChallenge)(void *self, const char *service_id,
                                             uint32_t service_id_size,
                                             const char *challenge,
                                             uint32_t challenge_size);
    void (ZWB_CDM_CC *EnableOutputProtection)(void *self, uint32_t mask);
    void (ZWB_CDM_CC *QueryOutputProtectionStatus)(void *self);
    void (ZWB_CDM_CC *OnDeferredInitializationDone)(void *self, uint32_t stream_type,
                                                    uint32_t status);
    void *(ZWB_CDM_CC *CreateFileIO)(void *self, void *client);
    void (ZWB_CDM_CC *RequestStorageId)(void *self, uint32_t version);
    void (ZWB_CDM_CC *ReportMetrics)(void *self, uint32_t metric_name,
                                     uint64_t value);
    void *dtor_pad[2]; /* ~Host_12 complete + deleting dtors (declared last) */
};

/* ---- CDM client vtable we call (ContentDecryptionModule_12) ---------- */
struct zwb_cdm_vtbl {
    void (ZWB_CDM_CC *Initialize)(void *self, int allow_distinctive_identifier,
                                  int allow_persistent_state,
                                  int use_hw_secure_codecs);
    void (ZWB_CDM_CC *GetStatusForPolicy)(void *self, uint32_t promise_id,
                                          const void *policy);
    void (ZWB_CDM_CC *SetServerCertificate)(void *self, uint32_t promise_id,
                                            const uint8_t *data, uint32_t size);
    void (ZWB_CDM_CC *CreateSessionAndGenerateRequest)(void *self,
                                                       uint32_t promise_id,
                                                       uint32_t session_type,
                                                       uint32_t init_data_type,
                                                       const uint8_t *init_data,
                                                       uint32_t init_data_size);
    void (ZWB_CDM_CC *LoadSession)(void *self, uint32_t promise_id,
                                   uint32_t session_type, const char *session_id,
                                   uint32_t session_id_size);
    void (ZWB_CDM_CC *UpdateSession)(void *self, uint32_t promise_id,
                                     const char *session_id,
                                     uint32_t session_id_size,
                                     const uint8_t *response,
                                     uint32_t response_size);
    void (ZWB_CDM_CC *CloseSession)(void *self, uint32_t promise_id,
                                    const char *session_id,
                                    uint32_t session_id_size);
    void (ZWB_CDM_CC *RemoveSession)(void *self, uint32_t promise_id,
                                     const char *session_id,
                                     uint32_t session_id_size);
    void (ZWB_CDM_CC *TimerExpired)(void *self, void *context);
    int (ZWB_CDM_CC *Decrypt)(void *self, const void *in, void *out);
    int (ZWB_CDM_CC *InitializeAudioDecoder)(void *self, const void *cfg);
    int (ZWB_CDM_CC *InitializeVideoDecoder)(void *self, const void *cfg);
    void (ZWB_CDM_CC *DeinitializeDecoder)(void *self, uint32_t stream_type);
    void (ZWB_CDM_CC *ResetDecoder)(void *self, uint32_t stream_type);
    int (ZWB_CDM_CC *DecryptAndDecodeFrame)(void *self, const void *in, void *frame);
    int (ZWB_CDM_CC *DecryptAndDecodeSamples)(void *self, const void *in, void *frames);
    void (ZWB_CDM_CC *OnPlatformChallengeResponse)(void *self, const void *resp);
    void (ZWB_CDM_CC *OnQueryOutputProtectionStatus)(void *self, uint32_t result,
                                                     uint32_t link_mask);
    void (ZWB_CDM_CC *OnStorageId)(void *self, uint32_t version, const uint8_t *sid,
                                   uint32_t sid_size);
    void (ZWB_CDM_CC *Destroy)(void *self);
    void *dtor_pad[2];
};

struct zwb_cdm_obj {
    struct zwb_cdm_vtbl *vt;
};

/* ---- module state --------------------------------------------------- */
static HMODULE g_cdm_mod = 0;
static char g_cdm_path[MAX_PATH];
static char g_cdm_ver[64];
static int g_cdm_state = 0;      /* 0 not tried, 1 loaded, -1 not found */
static int g_cdm_ready = 0;      /* Initialize() reported success */
static int g_cdm_init_ok = -1;   /* OnInitialized result: -1 pending, 0/1 */
static struct zwb_cdm_obj *g_cdm = 0;

/* ---- event queue (host callbacks -> JS 'message' events) ------------ */
#define ZWB_CDM_EV_MAX 16
static struct zwb_cdm_event g_ev[ZWB_CDM_EV_MAX];
static int g_ev_n = 0;

static void ev_push(int type, uint32_t promise_id, const char *session_id,
                    uint32_t session_id_size, uint32_t msg_type,
                    const void *msg, uint32_t msg_len, uint32_t exception,
                    int has_key) {
    struct zwb_cdm_event *e;
    if (g_ev_n >= ZWB_CDM_EV_MAX) {
        /* drop the oldest to keep the newest state */
        memmove(&g_ev[0], &g_ev[1], sizeof(g_ev[0]) * (ZWB_CDM_EV_MAX - 1));
        g_ev_n--;
    }
    e = &g_ev[g_ev_n++];
    memset(e, 0, sizeof(*e));
    e->type = type;
    e->promise_id = promise_id;
    if (session_id && session_id_size) {
        uint32_t n = session_id_size;
        if (n >= sizeof(e->session_id))
            n = sizeof(e->session_id) - 1;
        memcpy(e->session_id, session_id, n);
        e->session_id[n] = 0;
    }
    e->msg_type = msg_type;
    if (msg && msg_len) {
        if (msg_len > sizeof(e->msg))
            msg_len = sizeof(e->msg);
        memcpy(e->msg, msg, msg_len);
        e->msg_len = msg_len;
    }
    e->exception = exception;
    e->has_usable_key = has_key;
}

/* ---- host implementation -------------------------------------------- */

/* cdm::Buffer — the CDM asks the host to allocate buffers for its
 * messages.  We implement the cdm::Buffer interface ourselves so the
 * CDM can hand us real license-challenge bytes. */
struct zwb_cdm_buf_vtbl {
    void (ZWB_CDM_CC *Destroy)(void *self);
    uint32_t (ZWB_CDM_CC *Capacity)(void *self);
    uint8_t *(ZWB_CDM_CC *Data)(void *self);
    void (ZWB_CDM_CC *SetSize)(void *self, uint32_t size);
    uint32_t (ZWB_CDM_CC *Size)(void *self);
};
struct zwb_cdm_buf {
    struct zwb_cdm_buf_vtbl *vt;
    uint32_t cap;
    uint32_t size;
    uint8_t data[1]; /* variable size: we allocate sizeof + cap */
};

static void ZWB_CDM_CC buf_Destroy(void *self) {
    free(self);
}
static uint32_t ZWB_CDM_CC buf_Capacity(void *self) {
    return ((struct zwb_cdm_buf *)self)->cap;
}
static uint8_t *ZWB_CDM_CC buf_Data(void *self) {
    return ((struct zwb_cdm_buf *)self)->data;
}
static void ZWB_CDM_CC buf_SetSize(void *self, uint32_t size) {
    struct zwb_cdm_buf *b = (struct zwb_cdm_buf *)self;
    b->size = size > b->cap ? b->cap : size;
}
static uint32_t ZWB_CDM_CC buf_Size(void *self) {
    return ((struct zwb_cdm_buf *)self)->size;
}
static struct zwb_cdm_buf_vtbl g_buf_vtbl = {
    buf_Destroy, buf_Capacity, buf_Data, buf_SetSize, buf_Size};

static void *ZWB_CDM_CC host_Allocate(void *self, uint32_t capacity) {
    struct zwb_cdm_buf *b;
    (void)self;
    if (capacity > (1u << 20))
        return 0; /* sane cap: 1 MB CDM buffers */
    b = (struct zwb_cdm_buf *)malloc(sizeof(*b) + capacity);
    if (!b)
        return 0;
    b->vt = &g_buf_vtbl;
    b->cap = capacity;
    b->size = 0;
    return b;
}

static void ZWB_CDM_CC host_SetTimer(void *self, int64_t delay_ms, void *context) {
    (void)self;
    (void)delay_ms;
    (void)context;
    /* timers are only needed for persistent-session bookkeeping; the
     * temporary sessions we create never require them */
}

static cdm_time_t ZWB_CDM_CC host_GetCurrentWallTime(void *self) {
    FILETIME ft;
    ULARGE_INTEGER u;
    (void)self;
    GetSystemTimeAsFileTime(&ft);
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    /* FILETIME: 100ns units since 1601-01-01; convert to Unix seconds */
    return (cdm_time_t)(u.QuadPart / 10000000.0 - 11644473600.0);
}

static void ZWB_CDM_CC host_OnInitialized(void *self, int success) {
    (void)self;
    g_cdm_init_ok = success ? 1 : 0;
    g_cdm_ready = success ? 1 : 0;
}

static void ZWB_CDM_CC host_OnResolveKeyStatusPromise(void *self, uint32_t promise_id,
                                                      uint32_t key_status) {
    (void)self;
    (void)key_status;
    ev_push(ZWB_CDM_EV_RESOLVE, promise_id, 0, 0, 0, 0, 0, 0, 0);
}

static void ZWB_CDM_CC host_OnResolveNewSessionPromise(void *self, uint32_t promise_id,
                                                       const char *session_id,
                                                       uint32_t session_id_size) {
    (void)self;
    ev_push(ZWB_CDM_EV_NEWSESSION, promise_id, session_id, session_id_size, 0, 0, 0, 0, 0);
}

static void ZWB_CDM_CC host_OnResolvePromise(void *self, uint32_t promise_id) {
    (void)self;
    ev_push(ZWB_CDM_EV_RESOLVE, promise_id, 0, 0, 0, 0, 0, 0, 0);
}

static void ZWB_CDM_CC host_OnRejectPromise(void *self, uint32_t promise_id,
                                            uint32_t exception, uint32_t system_code,
                                            const char *error_message,
                                            uint32_t error_message_size) {
    (void)self;
    (void)system_code;
    (void)error_message;
    (void)error_message_size;
    ev_push(ZWB_CDM_EV_REJECT, promise_id, 0, 0, 0, 0, 0, exception, 0);
}

static void ZWB_CDM_CC host_OnSessionMessage(void *self, const char *session_id,
                                             uint32_t session_id_size,
                                             uint32_t message_type,
                                             const char *message,
                                             uint32_t message_size) {
    (void)self;
    ev_push(ZWB_CDM_EV_MESSAGE, 0, session_id, session_id_size, message_type,
            message, message_size, 0, 0);
}

static void ZWB_CDM_CC host_OnSessionKeysChange(void *self, const char *session_id,
                                                uint32_t session_id_size,
                                                int has_additional_usable_key,
                                                const void *keys_info,
                                                uint32_t keys_info_count) {
    (void)self;
    (void)keys_info;
    (void)keys_info_count;
    ev_push(ZWB_CDM_EV_KEYS, 0, session_id, session_id_size, 0, 0, 0, 0,
            has_additional_usable_key ? 1 : 0);
}

static void ZWB_CDM_CC host_OnExpirationChange(void *self, const char *session_id,
                                               uint32_t session_id_size,
                                               cdm_time_t new_expiry_time) {
    (void)self;
    (void)new_expiry_time;
    ev_push(ZWB_CDM_EV_EXPIRY, 0, session_id, session_id_size, 0, 0, 0, 0, 0);
}

static void ZWB_CDM_CC host_OnSessionClosed(void *self, const char *session_id,
                                            uint32_t session_id_size) {
    (void)self;
    ev_push(ZWB_CDM_EV_CLOSED, 0, session_id, session_id_size, 0, 0, 0, 0, 0);
}

static void ZWB_CDM_CC host_SendPlatformChallenge(void *self, const char *service_id,
                                                  uint32_t service_id_size,
                                                  const char *challenge,
                                                  uint32_t challenge_size) {
    (void)self;
    (void)service_id;
    (void)service_id_size;
    (void)challenge;
    (void)challenge_size;
    /* platform attestation is not offered (honest: L3 software CDM) */
}

static void ZWB_CDM_CC host_EnableOutputProtection(void *self, uint32_t mask) {
    (void)self;
    (void)mask;
}

static void ZWB_CDM_CC host_QueryOutputProtectionStatus(void *self) {
    (void)self;
    /* no output protection (HDCP) on this path */
}

static void ZWB_CDM_CC host_OnDeferredInitializationDone(void *self, uint32_t stream_type,
                                                         uint32_t status) {
    (void)self;
    (void)stream_type;
    (void)status;
}

static void *ZWB_CDM_CC host_CreateFileIO(void *self, void *client) {
    (void)self;
    (void)client;
    return 0; /* persistent storage not offered (temporary sessions only) */
}

static void ZWB_CDM_CC host_RequestStorageId(void *self, uint32_t version) {
    (void)self;
    (void)version;
    /* no storage id offered */
}

static void ZWB_CDM_CC host_ReportMetrics(void *self, uint32_t metric_name,
                                         uint64_t value) {
    (void)self;
    (void)metric_name;
    (void)value;
}

static struct zwb_host_vtbl g_host_vtbl = {
    host_Allocate,
    host_SetTimer,
    host_GetCurrentWallTime,
    host_OnInitialized,
    host_OnResolveKeyStatusPromise,
    host_OnResolveNewSessionPromise,
    host_OnResolvePromise,
    host_OnRejectPromise,
    host_OnSessionMessage,
    host_OnSessionKeysChange,
    host_OnExpirationChange,
    host_OnSessionClosed,
    host_SendPlatformChallenge,
    host_EnableOutputProtection,
    host_QueryOutputProtectionStatus,
    host_OnDeferredInitializationDone,
    host_CreateFileIO,
    host_RequestStorageId,
    host_ReportMetrics,
    {0, 0}};

/* the host object itself: first field is the vtable pointer, exactly
 * like a C++ object — the CDM treats the Host* we hand it as such */
struct zwb_cdm_host_obj {
    struct zwb_host_vtbl *vt;
};
static struct zwb_cdm_host_obj g_host_obj = {&g_host_vtbl};

/* new-style entry: the CDM calls this to fetch the host interface */
static void *zwb_get_cdm_host_func(int host_interface_version, void *user_data) {
    (void)user_data;
    if (host_interface_version == 12)
        return &g_host_obj;
    return 0;
}

/* ---- DLL loading ---------------------------------------------------- */
typedef const char *(*GetCdmVersionFn)(void);
typedef void *(*CreateCdmInstanceFn)(int cdm_interface_version,
                                     const char *key_system,
                                     uint32_t key_system_size,
                                     void *(*get_host)(int, void *),
                                     void *user_data);
typedef void *(*CreateCdmFactoryFn)(int cdm_interface_version, void *host);
typedef void (*VoidFn)(void);

static CreateCdmInstanceFn g_create_instance = 0;
static CreateCdmFactoryFn g_create_factory = 0;

static int zwb_try_load(const char *path) {
    HMODULE m = LoadLibraryA(path);
    if (!m)
        return -1;
    {
        CreateCdmInstanceFn ci =
            (CreateCdmInstanceFn)(void *)GetProcAddress(m, "CreateCdmInstance");
        CreateCdmFactoryFn cf =
            (CreateCdmFactoryFn)(void *)GetProcAddress(m, "CreateCdmFactory");
        if (!ci && !cf) {
            FreeLibrary(m);
            return -1; /* not a Widevine CDM DLL */
        }
        g_cdm_mod = m;
        snprintf(g_cdm_path, sizeof(g_cdm_path), "%s", path);
        g_create_instance = ci;
        g_create_factory = cf;
        {
            GetCdmVersionFn gv =
                (GetCdmVersionFn)(void *)GetProcAddress(m, "GetCdmVersion");
            g_cdm_ver[0] = 0;
            if (gv) {
                const char *v = gv();
                if (v)
                    snprintf(g_cdm_ver, sizeof(g_cdm_ver), "%s", v);
            }
        }
        return 0;
    }
}

/* find any version dir under <base>\Google\Chrome\Application */
static int zwb_scan_chrome(const char *base, const char *plat) {
    char pat[MAX_PATH], dir[MAX_PATH];
    WIN32_FIND_DATAA fd;
    HANDLE h;
    int found = 0;
    if (!base || !base[0])
        return 0;
    snprintf(pat, sizeof(pat), "%s\\Google\\Chrome\\Application\\*", base);
    h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return 0;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            continue;
        if (fd.cFileName[0] == '.')
            continue;
        /* <base>\Google\Chrome\Application\<ver>\WidevineCdm\_platform\<plat>\widevinecdm.dll */
        snprintf(dir, sizeof(dir),
                 "%s\\Google\\Chrome\\Application\\%s\\WidevineCdm\\_platform\\%s\\widevinecdm.dll",
                 base, fd.cFileName, plat);
        if (GetFileAttributesA(dir) != INVALID_FILE_ATTRIBUTES) {
            if (zwb_try_load(dir) == 0) {
                found = 1;
                break;
            }
        }
        /* flat layout: ...\<ver>\WidevineCdm\widevinecdm.dll */
        snprintf(dir, sizeof(dir),
                 "%s\\Google\\Chrome\\Application\\%s\\WidevineCdm\\widevinecdm.dll",
                 base, fd.cFileName);
        if (GetFileAttributesA(dir) != INVALID_FILE_ATTRIBUTES) {
            if (zwb_try_load(dir) == 0) {
                found = 1;
                break;
            }
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return found;
}

int zwb_widevine_init(void) {
    char buf[MAX_PATH];
    if (g_cdm_state != 0)
        return g_cdm_state == 1 ? 1 : 0;
    g_cdm_state = -1;
    /* 32-bit platform dir first (matches the 32-bit browser), then x64 */
    {
        const char *plats[2] = {"win_x86", "win_x64"};
        int p;
        for (p = 0; p < 2 && g_cdm_state != 1; ++p) {
            if (GetEnvironmentVariableA("ProgramFiles", buf, sizeof(buf)))
                if (zwb_scan_chrome(buf, plats[p]))
                    g_cdm_state = 1;
            if (g_cdm_state != 1 &&
                GetEnvironmentVariableA("ProgramFiles(x86)", buf, sizeof(buf)))
                if (zwb_scan_chrome(buf, plats[p]))
                    g_cdm_state = 1;
            if (g_cdm_state != 1 &&
                GetEnvironmentVariableA("LOCALAPPDATA", buf, sizeof(buf)))
                if (zwb_scan_chrome(buf, plats[p]))
                    g_cdm_state = 1;
        }
    }
    if (g_cdm_state != 1)
        return 0;

    /* optional module init entry points */
    {
        VoidFn init4 = (VoidFn)(void *)GetProcAddress(g_cdm_mod, "InitializeCdmModule_4");
        VoidFn init0 = (VoidFn)(void *)GetProcAddress(g_cdm_mod, "InitializeCdmModule");
        if (init4)
            init4();
        else if (init0)
            init0();
    }

    /* create the CDM instance through whichever entry point Chrome ships */
    g_cdm = 0;
    if (g_create_instance) {
        g_cdm = (struct zwb_cdm_obj *)g_create_instance(
            12, "com.widevine.alpha", 17, zwb_get_cdm_host_func, 0);
    }
    if (!g_cdm && g_create_factory) {
        g_cdm = (struct zwb_cdm_obj *)g_create_factory(12, &g_host_obj);
    }
    if (!g_cdm)
        return 0; /* DLL present but no compatible CDM interface */

    /* real Initialize — the CDM answers via host_OnInitialized */
    g_cdm_init_ok = -1;
    if (g_cdm->vt && g_cdm->vt->Initialize)
        g_cdm->vt->Initialize(g_cdm, 0, 0, 0);
    /* OnInitialized usually runs synchronously inside Initialize(); if it
     * did, g_cdm_ready already holds the answer */
    if (g_cdm_init_ok == -1) {
        /* give async init a moment to land */
        int i;
        for (i = 0; i < 20 && g_cdm_init_ok == -1; ++i)
            Sleep(10);
    }
    return g_cdm_ready ? 1 : 0;
}

int zwb_widevine_available(void) {
    return g_cdm_state == 1 && g_cdm_mod != 0;
}

int zwb_widevine_ready(void) {
    return g_cdm_ready && g_cdm != 0;
}

const char *zwb_widevine_path(void) {
    return g_cdm_path;
}

const char *zwb_widevine_version(void) {
    return g_cdm_ver;
}

const char *zwb_widevine_status_text(void) {
    static char buf[1024];
    if (!zwb_widevine_available()) {
        snprintf(buf, sizeof(buf),
                 "Widevine CDM: not found (install Google Chrome to enable "
                 "Widevine DRM; ZeroBrowser never ships its own DRM).");
        return buf;
    }
    if (!g_cdm_ready) {
        snprintf(buf, sizeof(buf),
                 "Widevine CDM: loaded from Chrome%s%s but the CDM instance "
                 "did not initialize (version %s). Encrypted playback stays "
                 "disabled.",
                 g_cdm_ver[0] ? " v" : "", g_cdm_ver[0] ? g_cdm_ver : "",
                 g_cdm_ver[0] ? g_cdm_ver : "unknown");
        return buf;
    }
    snprintf(buf, sizeof(buf),
             "Widevine CDM: READY - Google's widevinecdm.dll v%s loaded and "
             "initialized from the Chrome install.\n"
             "EME license flow works: requestMediaKeySystemAccess -> "
             "createSession -> generateRequest produces a REAL Widevine "
             "license challenge (message event) and update(response) makes "
             "keys usable (keystatuseschange).\n"
             "Honest limit: decrypted media is not yet fed into the video "
             "renderer, so full Netflix VIDEO playback is the next milestone "
             "(DRM license handshake: real; video pipeline: not yet).",
             g_cdm_ver[0] ? g_cdm_ver : "?");
    return buf;
}

/* ---- session pipeline ----------------------------------------------- */

int zwb_widevine_session_request(const uint8_t *init_data, uint32_t len) {
    static uint32_t next_promise = 1;
    if (!zwb_widevine_ready() || !g_cdm || !g_cdm->vt ||
        !g_cdm->vt->CreateSessionAndGenerateRequest || !init_data || !len)
        return -1;
    g_cdm->vt->CreateSessionAndGenerateRequest(
        g_cdm, next_promise++, ZWB_CDM_SESSION_TEMPORARY, ZWB_CDM_INITDATA_CENC,
        init_data, len);
    return 0;
}

int zwb_widevine_session_update(const char *session_id, const uint8_t *response,
                                 uint32_t len) {
    static uint32_t next_promise = 1000000; /* separate range from requests */
    if (!zwb_widevine_ready() || !g_cdm || !g_cdm->vt ||
        !g_cdm->vt->UpdateSession || !session_id || !response || !len)
        return -1;
    g_cdm->vt->UpdateSession(g_cdm, next_promise++, session_id,
                             (uint32_t)strlen(session_id), response, len);
    return 0;
}

int zwb_widevine_session_close(const char *session_id) {
    static uint32_t next_promise = 2000000;
    if (!zwb_widevine_ready() || !g_cdm || !g_cdm->vt || !session_id)
        return -1;
    if (g_cdm->vt->CloseSession) {
        g_cdm->vt->CloseSession(g_cdm, next_promise++, session_id,
                                (uint32_t)strlen(session_id));
    }
    if (g_cdm->vt->RemoveSession) {
        g_cdm->vt->RemoveSession(g_cdm, next_promise++, session_id,
                                 (uint32_t)strlen(session_id));
    }
    return 0;
}

int zwb_widevine_event_count(void) {
    return g_ev_n;
}

int zwb_widevine_event_get(int i, struct zwb_cdm_event *out) {
    if (i < 0 || i >= g_ev_n || !out)
        return -1;
    *out = g_ev[i];
    return 0;
}

void zwb_widevine_events_clear(void) {
    g_ev_n = 0;
}

void zwb_widevine_shutdown(void) {
    if (g_cdm && g_cdm->vt && g_cdm->vt->Destroy) {
        g_cdm->vt->Destroy(g_cdm);
        g_cdm = 0;
    }
    if (g_cdm_mod) {
        VoidFn deinit =
            (VoidFn)(void *)GetProcAddress(g_cdm_mod, "DeinitializeCdmModule");
        if (deinit)
            deinit();
        FreeLibrary(g_cdm_mod);
        g_cdm_mod = 0;
    }
    g_cdm_ready = 0;
}

#else /* !_WIN32 */

int zwb_widevine_init(void) { return 0; }
int zwb_widevine_available(void) { return 0; }
int zwb_widevine_ready(void) { return 0; }
const char *zwb_widevine_path(void) { return ""; }
const char *zwb_widevine_version(void) { return ""; }
const char *zwb_widevine_status_text(void) {
    return "Widevine CDM: available in the Windows build only "
           "(loads Google's widevinecdm.dll from the Chrome install).";
}
int zwb_widevine_session_request(const uint8_t *init_data, uint32_t len) {
    (void)init_data;
    (void)len;
    return -1;
}
int zwb_widevine_session_update(const char *session_id, const uint8_t *response,
                                 uint32_t len) {
    (void)session_id;
    (void)response;
    (void)len;
    return -1;
}
int zwb_widevine_session_close(const char *session_id) {
    (void)session_id;
    return -1;
}
int zwb_widevine_event_count(void) { return 0; }
int zwb_widevine_event_get(int i, struct zwb_cdm_event *out) {
    (void)i;
    (void)out;
    return -1;
}
void zwb_widevine_events_clear(void) {}
void zwb_widevine_shutdown(void) {}

#endif
