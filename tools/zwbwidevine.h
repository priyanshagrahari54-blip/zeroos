/* zwbwidevine.h — Google Widevine CDM integration (win32).
 *
 * We do NOT implement DRM ourselves.  We locate and load the
 * widevinecdm.dll that ships with the user's own Google Chrome
 * installation and drive it through Google's public CDM host interface
 * (cdm::Host_12, Chromium content_decryption_module.h, BSD-3-Clause).
 *
 * What works (honest):
 *   - find + load Google's CDM DLL from Chrome's install dirs
 *   - create + initialize a real CDM instance (correct Host vtable, so
 *     the DLL never calls into garbage — the old code had a wrong host
 *     layout and could crash)
 *   - real EME session flow: generateRequest -> CDM creates a session and
 *     produces a REAL Widevine license challenge -> 'message' event to the
 *     page -> page POSTs it to the license server -> update(response) ->
 *     keys become usable ('keystatuseschange')
 *   - session close, session id, key status callbacks
 *
 * What does NOT work yet (honest, needs the media pipeline):
 *   - feeding encrypted media through Decrypt()/DecryptAndDecodeFrame()
 *     into the video renderer (DirectShow path has no EME/MSE integration)
 *   - therefore real Netflix VIDEO playback is not supported yet; the EME
 *     license handshake is real, playback of decrypted streams is the next
 *     milestone
 */
#ifndef ZWBWIDEVINE_H
#define ZWBWIDEVINE_H

#include <stdint.h>

/* Search Chrome install dirs + LoadLibrary the CDM + create and
 * initialize a real CDM instance.  Returns 1 when a real CDM is loaded
 * and initialized, 0 when Chrome/CDM is not present (stub). */
int zwb_widevine_init(void);

/* 1 when the CDM DLL is loaded in this process. */
int zwb_widevine_available(void);

/* 1 when the CDM instance was created AND Initialize() reported success. */
int zwb_widevine_ready(void);

/* Full path of the loaded DLL ("" when none). */
const char *zwb_widevine_path(void);

/* CDM version string from GetCdmVersion() ("" when unknown). */
const char *zwb_widevine_version(void);

/* Honest multi-line status text for about:security / about:help. */
const char *zwb_widevine_status_text(void);

/* ---- real EME session pipeline (used by the JS bridge) ----
 * All calls are safe when no CDM is loaded (return <0 / 0). */

/* Create a temporary session and generate a license request from the
 * initData bytes.  Returns 0 ok (session id arrives via the event
 * queue), <0 on error. */
int zwb_widevine_session_request(const uint8_t *init_data, uint32_t len);

/* Feed a license response into the session.  0 ok, <0 error. */
int zwb_widevine_session_update(const char *session_id,
                                 const uint8_t *response, uint32_t len);

/* Close + remove a session. */
int zwb_widevine_session_close(const char *session_id);

/* ---- event queue (CDM host callbacks -> JS 'message' events) ---- */
#define ZWB_CDM_EV_NEWSESSION 1
#define ZWB_CDM_EV_MESSAGE    2  /* license request / renewal / release */
#define ZWB_CDM_EV_RESOLVE    3  /* promise resolved */
#define ZWB_CDM_EV_REJECT     4  /* promise rejected (exception) */
#define ZWB_CDM_EV_KEYS       5  /* key statuses changed */
#define ZWB_CDM_EV_EXPIRY     6
#define ZWB_CDM_EV_CLOSED     7

struct zwb_cdm_event {
    int type;
    uint32_t promise_id;
    char session_id[96];
    uint32_t msg_type;         /* MessageType for MESSAGE events */
    uint8_t msg[8192];         /* license challenge bytes */
    uint32_t msg_len;
    uint32_t exception;        /* Exception for REJECT events */
    int has_usable_key;        /* KEYS events */
};

/* number of pending events / pop event i (0 = ok) / clear queue */
int zwb_widevine_event_count(void);
int zwb_widevine_event_get(int i, struct zwb_cdm_event *out);
void zwb_widevine_events_clear(void);

void zwb_widevine_shutdown(void);

#endif
