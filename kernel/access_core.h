#ifndef ZEROOS_ACCESS_CORE_H
#define ZEROOS_ACCESS_CORE_H

/*
 * ZEROOS access-control core: pure, deterministic policy for the Stage 6
 * security spine (user identity, IPC/FS access control, shutdown ordering).
 *
 * Everything here is side-effect free and host-testable so the policy can be
 * proven without a guest. The kernel layers (kernel/access.c, the VFS, the
 * IPC/shmem revoke paths, the shutdown orchestrator) call into this core.
 *
 * Five independent pieces live together because they are the same policy
 * question ("who may do what, and what happens when a session ends"):
 *
 *   1. Credentials     - (uid, gid) with set/setgid semantics: only uid 0 may
 *                        change identity, and after a non-root identity change
 *                        the caller cannot regain privilege by setting uid 0
 *                        back (it must not have been root before).
 *   2. File access     - POSIX-style owner/group/other mode checks plus the
 *                        symlink-following rule (a symlink is never followed
 *                        when the caller lacks search permission).
 *   3. Passwords       - salted iterated SHA-256 credential records with a
 *                        constant-time comparison and a bounded-algorithm
 *                        fail-closed decoder.
 *   4. Authentication  - a small credential table with a per-account failure
 *                        counter and lockout window so attempts are
 *                        rate-limited.
 *   5. Sessions        - login/logout/lock/unlock state machine that carries
 *                        a capability mask, a session generation and a
 *                        monotonic-create/idle timestamp so a session can be
 *                        revoked on logout or lock.
 *   6. Shutdown order  - the fixed service-shutdown phases (stop new work ->
 *                        drain -> flush -> close network -> stop display ->
 *                        revoke AI/capabilities -> power) with per-service
 *                        status validation.
 *
 * The core never allocates, never logs key material, and never performs I/O.
 * Error returns follow the public ZEROOS errno values as small negative ints
 * (the caller maps them into the kernel's -SE_* space).
 */

#include "types.h"

#define ZEROOS_ACCESS_OK        0
#define ZEROOS_ACCESS_EINVAL   (-1)
#define ZEROOS_ACCESS_EPERM    (-2)
#define ZEROOS_ACCESS_EACCES   (-3)
#define ZEROOS_ACCESS_EBADF    (-4)
#define ZEROOS_ACCESS_ELOCKED  (-5)
#define ZEROOS_ACCESS_ENOENT   (-6)
#define ZEROOS_ACCESS_ELIMIT   (-7)
#define ZEROOS_ACCESS_EAUTH    (-8)

/* ---- 1. credentials -------------------------------------------------- */

struct zeroos_cred {
    uint32_t uid;
    uint32_t gid;
};

/* Only uid 0 may change the credentials. Changing to a non-zero uid is
 * permanent for that credential: a later attempt to set uid back to 0 is
 * refused (one-way for non-root), so a dropped privilege cannot be reclaimed
 * by a buggy caller. Returns 0 on success, ZEROOS_ACCESS_EPERM otherwise. */
int zeroos_cred_set(struct zeroos_cred *cred, uint32_t uid, uint32_t gid);

/* 1 when the credential may perform privileged (root-only) operations. */
int zeroos_cred_is_root(const struct zeroos_cred *cred);

/* ---- 2. file access -------------------------------------------------- */

#define ZEROOS_ACCESS_MAY_EXEC  1U
#define ZEROOS_ACCESS_MAY_WRITE 2U
#define ZEROOS_ACCESS_MAY_READ  4U

/* POSIX permission check: uid 0 bypasses; otherwise owner bits for uid ==
 * inode uid, group bits for gid == inode gid, others otherwise. Returns 0
 * when every requested mask bit is granted, ZEROOS_ACCESS_EACCES otherwise. */
int zeroos_access_check(uint32_t uid, uint32_t gid, uint32_t mode,
                        uint32_t inode_uid, uint32_t inode_gid, uint32_t may);

/* Symlink-following rule: a symlink may only be followed when the caller
 * holds search (exec) permission on the link itself. Returns 0 (follow) or
 * ZEROOS_ACCESS_EACCES (do not follow; the operation reports EACCES). */
int zeroos_access_follow_symlink(uint32_t uid, uint32_t gid, uint32_t mode,
                                 uint32_t inode_uid, uint32_t inode_gid);

/* Mode sanitization for chmod/chown requests: strips bits that a caller may
 * not set (setuid/setgid for non-root) and masks the file-type bits out of
 * the permission field. Returns the permission bits to apply. */
uint32_t zeroos_access_sanitize_mode(uint32_t requester_uid, uint32_t mode);

/* ---- 3. password records --------------------------------------------- */

#define ZEROOS_ACCESS_PASSWORD_MAX 64U
#define ZEROOS_ACCESS_SALT_LEN 16U
#define ZEROOS_ACCESS_HASH_LEN 32U
#define ZEROOS_ACCESS_ITERATIONS 1024U
#define ZEROOS_ACCESS_ITERATIONS_MIN 1U
#define ZEROOS_ACCESS_ITERATIONS_MAX 100000U
#define ZEROOS_ACCESS_PASSWORD_RECORD 64U /* magic(8) salt(16) iter(4) hash(32) reserved(4) */

/* Derive the password hash: iterated SHA-256 over (salt || password) with a
 * simple domain-separated counter fold. Deterministic and host-testable. */
void zeroos_access_hash_password(const uint8_t salt[ZEROOS_ACCESS_SALT_LEN],
                                 const char *password, uint32_t length,
                                 uint32_t iterations,
                                 uint8_t digest[ZEROOS_ACCESS_HASH_LEN]);

/* Encode a credential record: "ZAUT-v1\0" | salt[16] | BE32 iterations |
 * hash[32] | reserved[4] (zero). Returns ZEROOS_ACCESS_OK or _EINVAL. */
int zeroos_access_password_encode(uint8_t record[ZEROOS_ACCESS_PASSWORD_RECORD],
                                  const uint8_t salt[ZEROOS_ACCESS_SALT_LEN],
                                  uint32_t iterations,
                                  const uint8_t hash[ZEROOS_ACCESS_HASH_LEN]);

/* Parse and validate a record. Fail-closed: bad magic, an iteration count
 * outside [MIN, MAX], or a non-zero reserved tail is rejected. On success the
 * decoded fields are written to the out pointers (any may be NULL). */
int zeroos_access_password_decode(
    const uint8_t record[ZEROOS_ACCESS_PASSWORD_RECORD],
    uint8_t salt_out[ZEROOS_ACCESS_SALT_LEN], uint32_t *iterations_out,
    uint8_t hash_out[ZEROOS_ACCESS_HASH_LEN]);

/* Constant-time comparison: 0 when equal, non-zero when different. */
int zeroos_access_compare(const uint8_t *left, const uint8_t *right,
                          uint64_t length);

/* Verify a password against an encoded record. Returns 0 on match,
 * ZEROOS_ACCESS_EAUTH on mismatch, ZEROOS_ACCESS_EINVAL on a malformed
 * record. Never leaks timing through the comparison. */
int zeroos_access_password_verify(
    const uint8_t record[ZEROOS_ACCESS_PASSWORD_RECORD],
    const char *password, uint32_t length);

/* ---- 4. authentication / rate limiting ------------------------------- */

#define ZEROOS_ACCESS_MAX_USERS 8U
#define ZEROOS_ACCESS_USERNAME_MAX 32U
#define ZEROOS_ACCESS_LOCKOUT_MAX 5U
#define ZEROOS_ACCESS_LOCKOUT_TICKS 30U

struct zeroos_access_account {
    uint8_t used;
    uint8_t auth_enabled;  /* 0 for the built-in root account */
    uint16_t reserved;
    uint32_t uid;
    uint32_t gid;
    uint32_t failures;
    uint32_t locked_until; /* monotonic ticks while locked, 0 when free */
    uint32_t recovery_resets; /* credential resets applied via recovery path */
    char name[ZEROOS_ACCESS_USERNAME_MAX];
    uint8_t password[ZEROOS_ACCESS_PASSWORD_RECORD];
};

struct zeroos_access_userdb {
    struct zeroos_access_account accounts[ZEROOS_ACCESS_MAX_USERS];
    uint32_t count;
};

void zeroos_access_userdb_init(struct zeroos_access_userdb *db);

/* Add an account with a pre-encoded password record. Names must be
 * non-empty, NUL-terminated and unique; uids must be unique. Returns 0,
 * _EINVAL or _ELIMIT. */
int zeroos_access_userdb_add(struct zeroos_access_userdb *db,
                             const char *name, uint32_t uid, uint32_t gid,
                             const uint8_t record[ZEROOS_ACCESS_PASSWORD_RECORD]);

/* Look up by name (NUL-terminated, bounded). NULL when absent. */
const struct zeroos_access_account *zeroos_access_userdb_find(
    const struct zeroos_access_userdb *db, const char *name);

/* Authenticate with rate limiting. `now` is a monotonic tick count.
 * While now < locked_until the attempt is refused as _ELOCKED without
 * touching the password. A wrong password increments the failure count and
 * arms a lockout at LOCKOUT_MAX failures; a correct password clears the
 * counter. Returns 0 (success with *out_account filled when non-NULL),
 * _EACCES, _ELOCKED, or _ENOENT. */
int zeroos_access_authenticate(struct zeroos_access_userdb *db,
                               const char *name, const char *password,
                               uint32_t length, uint32_t now,
                               struct zeroos_access_account **out_account);

/* ---- 4a. credential recovery (lost password) -------------------------
 *
 * The single defined recovery path for a lost credential. It is an
 * out-of-band administrator action (root / the Stage 6 recovery environment),
 * never a self-service bypass from the login path, and it fails closed:
 *
 *   - actor_uid must be 0; any other actor (including the account owner)
 *     gets _EPERM;
 *   - the replacement record must decode cleanly (a malformed record is
 *     refused, never written into the account);
 *   - an unknown account name is _ENOENT;
 *   - on success the password record is replaced, auth is re-enabled, the
 *     failure counter and any lockout window are cleared (a lost credential
 *     would otherwise leave the account locked), and recovery_resets is
 *     incremented so the event is observable.
 *
 * Returns 0 (with *out_account filled when non-NULL), _EINVAL, _EPERM or
 * _ENOENT. */
int zeroos_access_userdb_recover_password(
    struct zeroos_access_userdb *db, uint32_t actor_uid, const char *name,
    const uint8_t record[ZEROOS_ACCESS_PASSWORD_RECORD],
    struct zeroos_access_account **out_account);

/* ---- 5. sessions ----------------------------------------------------- */

#define ZEROOS_ACCESS_MAX_SESSIONS 8U
#define ZEROOS_ACCESS_SESSION_NAME_MAX 32U

#define ZEROOS_SESSION_CAP_FILES    (1ULL << 0)
#define ZEROOS_SESSION_CAP_IPC      (1ULL << 1)
#define ZEROOS_SESSION_CAP_NET      (1ULL << 2)
#define ZEROOS_SESSION_CAP_DISPLAY  (1ULL << 3)
#define ZEROOS_SESSION_CAP_POWER    (1ULL << 4)
#define ZEROOS_SESSION_CAP_ALL      (ZEROOS_SESSION_CAP_FILES | \
                                     ZEROOS_SESSION_CAP_IPC | \
                                     ZEROOS_SESSION_CAP_NET | \
                                     ZEROOS_SESSION_CAP_DISPLAY | \
                                     ZEROOS_SESSION_CAP_POWER)

enum zeroos_session_state {
    ZEROOS_SESSION_FREE = 0,
    ZEROOS_SESSION_ACTIVE,
    ZEROOS_SESSION_LOCKED,
    ZEROOS_SESSION_LOGGED_OUT
};

struct zeroos_session {
    uint32_t generation;
    uint32_t uid;
    uint32_t gid;
    uint8_t state;
    uint8_t reserved;
    uint16_t name_len;
    char name[ZEROOS_ACCESS_SESSION_NAME_MAX];
    uint64_t capabilities;
    uint32_t created_tick;
    uint32_t last_activity_tick;
};

struct zeroos_session_table {
    struct zeroos_session sessions[ZEROOS_ACCESS_MAX_SESSIONS];
};

void zeroos_session_table_init(struct zeroos_session_table *table);

/* Open a session for uid/gid with the given capability mask (0 is allowed:
 * a session with no capabilities can do nothing). Returns 0 and writes the
 * slot index to *slot_out.
 *
 * Console rule (fast user switching): at most one ACTIVE session may hold
 * ZEROOS_SESSION_CAP_DISPLAY. A session that requests DISPLAY while another
 * ACTIVE session already owns the console is created LOCKED: it is
 * authenticated and live in the table, but off-screen with an effective
 * capability mask of zero until a switch brings it to the console. */
int zeroos_session_open(struct zeroos_session_table *table, const char *name,
                        uint32_t uid, uint32_t gid, uint64_t capabilities,
                        uint32_t now, uint32_t *slot_out);

/* The slot that currently owns the console (the unique ACTIVE session whose
 * granted mask includes DISPLAY), or -1 when no session is on the console. */
int32_t zeroos_session_console_slot(const struct zeroos_session_table *table);

/* Lock a session: it leaves ACTIVE and its capabilities are suspended (the
 * mask is retained so unlock restores it, but checks fail while locked). */
int zeroos_session_lock(struct zeroos_session_table *table, uint32_t slot);

/* Unlock a session back to ACTIVE. Refused (_EPERM) when the session grants
 * DISPLAY and another session currently owns the console: the console must
 * be handed over with zeroos_session_switch_console() instead. */
int zeroos_session_unlock(struct zeroos_session_table *table, uint32_t slot);

/* Fast user switching: move the console to `to_slot`. Both sessions stay
 * live and keep their identities: the current console owner (if any) is
 * locked so its effective capabilities drop to zero, and the target is
 * unlocked and becomes the console owner. No authentication is repeated and
 * no capability is added. `to_slot` must be a live session (ACTIVE or
 * LOCKED) that grants DISPLAY; switching to the current console owner is an
 * idempotent success. Returns 0, _EBADF (free slot) or _EINVAL (logged out
 * or no DISPLAY grant). */
int zeroos_session_switch_console(struct zeroos_session_table *table,
                                  uint32_t to_slot);

/* Log a session out: state becomes LOGGED_OUT and capabilities are zeroed
 * permanently (a logged-out session can never be re-activated; open a new
 * one). Returns 0, _EINVAL or _EBADF. */
int zeroos_session_logout(struct zeroos_session_table *table, uint32_t slot);

/* Capability query. A LOGGED_OUT session always has effective capabilities
 * zero; a LOCKED session has effective capabilities zero; only ACTIVE
 * sessions expose the granted mask. */
uint64_t zeroos_session_effective_caps(const struct zeroos_session_table *table,
                                       uint32_t slot);

/* Check a single capability bit for the session. 0 when allowed,
 * _EPERM/_EBADF otherwise. */
int zeroos_session_has_cap(const struct zeroos_session_table *table,
                           uint32_t slot, uint64_t capability);

/* Revoke capabilities from a session (e.g. a background service losing its
 * display/net rights after logout). Returns the number of bits cleared. */
uint64_t zeroos_session_revoke(struct zeroos_session_table *table,
                               uint32_t slot, uint64_t capability_mask);

/* Touch activity and report whether the session is idle past `max_idle_ticks`
 * (LOCKED sessions and logged-out sessions report idle). */
int zeroos_session_idle(const struct zeroos_session_table *table, uint32_t slot,
                        uint32_t now, uint32_t max_idle_ticks);
void zeroos_session_touch(struct zeroos_session_table *table, uint32_t slot,
                          uint32_t now);

/* ---- 6. shutdown ordering -------------------------------------------- */

enum zeroos_shutdown_phase {
    ZEROOS_SHUTDOWN_STOP_NEW_WORK = 0,
    ZEROOS_SHUTDOWN_DRAIN_WORKERS = 1,
    ZEROOS_SHUTDOWN_CANCEL_TIMERS = 2,
    ZEROOS_SHUTDOWN_FLUSH_STORAGE = 3,
    ZEROOS_SHUTDOWN_CLOSE_NETWORK = 4,
    ZEROOS_SHUTDOWN_STOP_DISPLAY = 5,
    ZEROOS_SHUTDOWN_REVOKE_CAPS = 6,
    ZEROOS_SHUTDOWN_POWER_OFF = 7,
    ZEROOS_SHUTDOWN_PHASE_COUNT = 8
};

#define ZEROOS_SHUTDOWN_STEP_OK    0
#define ZEROOS_SHUTDOWN_STEP_AGAIN 1
#define ZEROOS_SHUTDOWN_STEP_FAIL  2

struct zeroos_shutdown_state {
    uint32_t current_phase;
    uint8_t completed[ZEROOS_SHUTDOWN_PHASE_COUNT];
    uint8_t entered[ZEROOS_SHUTDOWN_PHASE_COUNT];
    uint8_t forced;
    uint32_t escalations;
    uint32_t attempts;
};

void zeroos_shutdown_init(struct zeroos_shutdown_state *state);

/* The next phase to execute (or ZEROOS_SHUTDOWN_PHASE_COUNT when done). */
uint32_t zeroos_shutdown_next_phase(const struct zeroos_shutdown_state *state);

/* Record the outcome of the current phase: STEP_OK marks it complete and
 * advances, STEP_AGAIN keeps it current and counts a retry, STEP_FAIL keeps
 * it current and counts a failure. After max_attempts the phase escalates to
 * forced (the orchestrator skips the blocking part, e.g. a hung worker or a
 * non-responding device) without skipping the later mandatory phases. */
int zeroos_shutdown_step(struct zeroos_shutdown_state *state, int outcome,
                         uint32_t max_attempts);

/* 1 when every phase has completed. */
int zeroos_shutdown_complete(const struct zeroos_shutdown_state *state);

/* The fixed ordered phase list; never reordered, never partially skipped. */
const char *zeroos_shutdown_phase_name(uint32_t phase);

int zeroos_access_core_self_test(void);

#endif
