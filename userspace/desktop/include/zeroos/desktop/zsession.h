#ifndef ZEROOS_DESKTOP_ZSESSION_H
#define ZEROOS_DESKTOP_ZSESSION_H

/* zsession — session save/restore for the web engine (Sprint 6).
 *
 * Serializes used engine pages (url, title, scroll, zoom, per-tab
 * history) into a caller-provided blob and restores them into a fresh
 * engine.  Little-endian, length-prefixed, cursor-parsed: every field is
 * bounds-checked against the blob length and the engine caps — forged
 * length fields are rejected, never trusted.  Zero heap.
 *
 * Incognito engines refuse both save and restore (-ZD_EPERM): private
 * sessions leave no traces (Sprint 6 incognito contract).
 */

#include <zeroos/desktop/common.h>
#include <zeroos/desktop/webengine.h>

#define ZD_SESSION_MAGIC   0x5a534553u /* "ZSES" */
#define ZD_SESSION_VERSION 1u

/* Worst-case blob for the current engine caps:
 * 8 pages x (2+511) + (2+63) + 4 + 2 + 2 + 6 x (2+511) + header
 * = about 30 KB — size your buffer with ZD_SESSION_BLOB_MAX. */
#define ZD_SESSION_BLOB_MAX 30720u

/* Serialize every used page of `e` into `blob`.  Returns 0, -ZD_EINVAL,
 * -ZD_EPERM (private engine), or -ZD_EOVERFLOW (cap too small). */
int zd_session_save(const struct zd_webengine *e, uint8_t *blob,
                    uint32_t cap, uint32_t *out_len);

/* Parse `blob` and rebuild e->pages (existing pages are dropped).
 * Restored pages come back IDLE with tab_id 0 — the caller re-attaches
 * tabs and re-navigates (cache may answer without the network).
 * Returns the number of pages restored (0 = empty session), or
 * negative: -ZD_EINVAL (bad args / malformed blob), -ZD_EPERM
 * (private engine), -ZD_EOVERFLOW (forged length fields). */
int zd_session_restore(struct zd_webengine *e, const uint8_t *blob,
                       uint32_t len);

#endif
