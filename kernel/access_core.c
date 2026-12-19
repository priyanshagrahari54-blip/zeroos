#include "access_core.h"
#include "verify_core.h"
#include "kstring.h"

/* Bounded string equality that does not depend on the kernel's kstring.c
 * so this core links into host tests unchanged. */
static int access_streq(const char *left, const char *right, uint32_t limit) {
    uint32_t i;
    if (!left || !right)
        return 0;
    for (i = 0; i < limit; ++i) {
        if (left[i] != right[i])
            return 0;
        if (left[i] == 0)
            return 1;
    }
    return 0;
}

/* ------------------------------------------------------------ credentials */

int zeroos_cred_set(struct zeroos_cred *cred, uint32_t uid, uint32_t gid) {
    if (!cred)
        return ZEROOS_ACCESS_EINVAL;
    /* One-way: once the credential has dropped to a non-root identity it
     * cannot be raised back, regardless of who asks. The kernel's SETCRED
     * already refuses non-root callers; this closes the case where a
     * privileged helper holds a stale credential object. */
    if (cred->uid != 0)
        return ZEROOS_ACCESS_EPERM;
    cred->uid = uid;
    cred->gid = gid;
    return ZEROOS_ACCESS_OK;
}

int zeroos_cred_is_root(const struct zeroos_cred *cred) {
    return cred && cred->uid == 0;
}

/* ------------------------------------------------------------ file access */

int zeroos_access_check(uint32_t uid, uint32_t gid, uint32_t mode,
                        uint32_t inode_uid, uint32_t inode_gid, uint32_t may) {
    uint32_t bits;
    if (may & ~(ZEROOS_ACCESS_MAY_READ | ZEROOS_ACCESS_MAY_WRITE |
                ZEROOS_ACCESS_MAY_EXEC))
        return ZEROOS_ACCESS_EINVAL;
    if (uid == 0)
        return ZEROOS_ACCESS_OK;
    if (uid == inode_uid)
        bits = (mode >> 6) & 7U;
    else if (gid == inode_gid)
        bits = (mode >> 3) & 7U;
    else
        bits = mode & 7U;
    return (bits & may) == may ? ZEROOS_ACCESS_OK : ZEROOS_ACCESS_EACCES;
}

int zeroos_access_follow_symlink(uint32_t uid, uint32_t gid, uint32_t mode,
                                 uint32_t inode_uid, uint32_t inode_gid) {
    /* Following a symlink is a directory-search operation on the link's
     * parent chain: a link may only be followed by a principal that could
     * search the directory holding it. We check EXEC on the link's own mode,
     * which is what the link carries from its creation directory. */
    if (zeroos_access_check(uid, gid, mode, inode_uid, inode_gid,
                            ZEROOS_ACCESS_MAY_EXEC) != ZEROOS_ACCESS_OK)
        return ZEROOS_ACCESS_EACCES;
    return ZEROOS_ACCESS_OK;
}

uint32_t zeroos_access_sanitize_mode(uint32_t requester_uid, uint32_t mode) {
    uint32_t clean = mode & 07777U;
    if (requester_uid != 0)
        clean &= ~06000U;          /* non-root cannot set setuid/setgid */
    return clean;
}

/* ------------------------------------------------------- password records */

static const uint8_t password_magic[8] = { 'Z','A','U','T','-','v','1',0 };

void zeroos_access_hash_password(const uint8_t salt[ZEROOS_ACCESS_SALT_LEN],
                                 const char *password, uint32_t length,
                                 uint32_t iterations,
                                 uint8_t digest[ZEROOS_ACCESS_HASH_LEN]) {
    uint8_t block[ZEROOS_SHA256_LEN];
    struct zeroos_sha256_ctx ctx;
    uint32_t i;

    /* H0 = SHA-256(salt || password || BE32(iterations)) */
    zeroos_sha256_init(&ctx);
    zeroos_sha256_update(&ctx, salt, ZEROOS_ACCESS_SALT_LEN);
    if (password && length) {
        uint32_t chunk = length;
        while (chunk) {
            uint32_t step = chunk > 64U ? 64U : chunk;
            zeroos_sha256_update(&ctx, (const uint8_t *)password, step);
            password += step;
            chunk -= step;
        }
    }
    {
        uint8_t count[4];
        count[0] = (uint8_t)(iterations >> 24);
        count[1] = (uint8_t)(iterations >> 16);
        count[2] = (uint8_t)(iterations >> 8);
        count[3] = (uint8_t)iterations;
        zeroos_sha256_update(&ctx, count, sizeof(count));
    }
    zeroos_sha256_final(&ctx, block);
    /* Iterate: Hn = SHA-256(H(n-1) || salt || BE32(n)). */
    for (i = 1; i < iterations; ++i) {
        uint8_t counter[4];
        counter[0] = (uint8_t)(i >> 24);
        counter[1] = (uint8_t)(i >> 16);
        counter[2] = (uint8_t)(i >> 8);
        counter[3] = (uint8_t)i;
        zeroos_sha256_init(&ctx);
        zeroos_sha256_update(&ctx, block, ZEROOS_SHA256_LEN);
        zeroos_sha256_update(&ctx, salt, ZEROOS_ACCESS_SALT_LEN);
        zeroos_sha256_update(&ctx, counter, sizeof(counter));
        zeroos_sha256_final(&ctx, block);
    }
    memcpy(digest, block, ZEROOS_ACCESS_HASH_LEN);
    memset(block, 0, sizeof(block));
}

int zeroos_access_password_encode(uint8_t record[ZEROOS_ACCESS_PASSWORD_RECORD],
                                  const uint8_t salt[ZEROOS_ACCESS_SALT_LEN],
                                  uint32_t iterations,
                                  const uint8_t hash[ZEROOS_ACCESS_HASH_LEN]) {
    if (!record || !salt || !hash || iterations < ZEROOS_ACCESS_ITERATIONS_MIN ||
        iterations > ZEROOS_ACCESS_ITERATIONS_MAX)
        return ZEROOS_ACCESS_EINVAL;
    memset(record, 0, ZEROOS_ACCESS_PASSWORD_RECORD);
    memcpy(record, password_magic, sizeof(password_magic));
    memcpy(record + 8, salt, ZEROOS_ACCESS_SALT_LEN);
    record[24] = (uint8_t)(iterations >> 24);
    record[25] = (uint8_t)(iterations >> 16);
    record[26] = (uint8_t)(iterations >> 8);
    record[27] = (uint8_t)iterations;
    memcpy(record + 28, hash, ZEROOS_ACCESS_HASH_LEN);
    return ZEROOS_ACCESS_OK;
}

int zeroos_access_password_decode(
    const uint8_t record[ZEROOS_ACCESS_PASSWORD_RECORD],
    uint8_t salt_out[ZEROOS_ACCESS_SALT_LEN], uint32_t *iterations_out,
    uint8_t hash_out[ZEROOS_ACCESS_HASH_LEN]) {
    uint32_t iterations;
    uint32_t i;

    if (!record)
        return ZEROOS_ACCESS_EINVAL;
    if (memcmp(record, password_magic, sizeof(password_magic)) != 0)
        return ZEROOS_ACCESS_EINVAL;
    iterations = ((uint32_t)record[24] << 24) | ((uint32_t)record[25] << 16) |
                 ((uint32_t)record[26] << 8) | (uint32_t)record[27];
    if (iterations < ZEROOS_ACCESS_ITERATIONS_MIN ||
        iterations > ZEROOS_ACCESS_ITERATIONS_MAX)
        return ZEROOS_ACCESS_EINVAL;
    for (i = 60; i < ZEROOS_ACCESS_PASSWORD_RECORD; ++i)
        if (record[i] != 0)
            return ZEROOS_ACCESS_EINVAL;
    if (salt_out)
        memcpy(salt_out, record + 8, ZEROOS_ACCESS_SALT_LEN);
    if (iterations_out)
        *iterations_out = iterations;
    if (hash_out)
        memcpy(hash_out, record + 28, ZEROOS_ACCESS_HASH_LEN);
    return ZEROOS_ACCESS_OK;
}

int zeroos_access_compare(const uint8_t *left, const uint8_t *right,
                          uint64_t length) {
    uint8_t difference = 0;
    uint64_t i;
    if (!left || !right)
        return -1;
    for (i = 0; i < length; ++i)
        difference |= (uint8_t)(left[i] ^ right[i]);
    return difference;
}

int zeroos_access_password_verify(
    const uint8_t record[ZEROOS_ACCESS_PASSWORD_RECORD],
    const char *password, uint32_t length) {
    uint8_t salt[ZEROOS_ACCESS_SALT_LEN];
    uint8_t hash[ZEROOS_ACCESS_HASH_LEN];
    uint8_t computed[ZEROOS_ACCESS_HASH_LEN];
    uint32_t iterations;
    int result;

    if (!record || (!password && length))
        return ZEROOS_ACCESS_EINVAL;
    if (zeroos_access_password_decode(record, salt, &iterations, hash) !=
        ZEROOS_ACCESS_OK)
        return ZEROOS_ACCESS_EINVAL;
    zeroos_access_hash_password(salt, password, length, iterations, computed);
    result = zeroos_access_compare(hash, computed, ZEROOS_ACCESS_HASH_LEN);
    memset(hash, 0, sizeof(hash));
    memset(computed, 0, sizeof(computed));
    return result == 0 ? ZEROOS_ACCESS_OK : ZEROOS_ACCESS_EAUTH;
}

/* --------------------------------------------------------- authentication */

void zeroos_access_userdb_init(struct zeroos_access_userdb *db) {
    if (!db)
        return;
    memset(db, 0, sizeof(*db));
}

static int account_name_ok(const char *name) {
    uint32_t i;
    if (!name || name[0] == 0)
        return 0;
    for (i = 0; i < ZEROOS_ACCESS_USERNAME_MAX; ++i) {
        if (name[i] == 0)
            return 1;
        if ((unsigned char)name[i] < 0x20 || (unsigned char)name[i] > 0x7e)
            return 0;
    }
    return 0;
}

int zeroos_access_userdb_add(struct zeroos_access_userdb *db,
                             const char *name, uint32_t uid, uint32_t gid,
                             const uint8_t record[ZEROOS_ACCESS_PASSWORD_RECORD]) {
    uint32_t i, length = 0;

    if (!db || !account_name_ok(name) || !record)
        return ZEROOS_ACCESS_EINVAL;
    if (zeroos_access_password_decode(record, 0, 0, 0) != ZEROOS_ACCESS_OK)
        return ZEROOS_ACCESS_EINVAL;
    for (i = 0; i < ZEROOS_ACCESS_MAX_USERS; ++i) {
        if (!db->accounts[i].used)
            continue;
        if (db->accounts[i].uid == uid)
            return ZEROOS_ACCESS_EINVAL;
        if (access_streq(db->accounts[i].name, name, ZEROOS_ACCESS_USERNAME_MAX))
            return ZEROOS_ACCESS_EINVAL;
    }
    while (length < ZEROOS_ACCESS_USERNAME_MAX && name[length])
        ++length;
    for (i = 0; i < ZEROOS_ACCESS_MAX_USERS; ++i) {
        struct zeroos_access_account *account = &db->accounts[i];
        if (account->used)
            continue;
        memset(account, 0, sizeof(*account));
        account->used = 1;
        account->auth_enabled = 1;
        account->uid = uid;
        account->gid = gid;
        memcpy(account->name, name, length);
        account->name[length] = 0;
        memcpy(account->password, record, ZEROOS_ACCESS_PASSWORD_RECORD);
        ++db->count;
        return ZEROOS_ACCESS_OK;
    }
    return ZEROOS_ACCESS_ELIMIT;
}

const struct zeroos_access_account *zeroos_access_userdb_find(
    const struct zeroos_access_userdb *db, const char *name) {
    uint32_t i;
    if (!db || !account_name_ok(name))
        return 0;
    for (i = 0; i < ZEROOS_ACCESS_MAX_USERS; ++i) {
        if (!db->accounts[i].used)
            continue;
        if (access_streq(db->accounts[i].name, name, ZEROOS_ACCESS_USERNAME_MAX))
            return &db->accounts[i];
    }
    return 0;
}

int zeroos_access_authenticate(struct zeroos_access_userdb *db,
                               const char *name, const char *password,
                               uint32_t length, uint32_t now,
                               struct zeroos_access_account **out_account) {
    struct zeroos_access_account *account;
    uint32_t i;
    int result;

    if (!db || !account_name_ok(name) || (!password && length))
        return ZEROOS_ACCESS_EINVAL;
    account = 0;
    for (i = 0; i < ZEROOS_ACCESS_MAX_USERS; ++i) {
        if (!db->accounts[i].used)
            continue;
        if (access_streq(db->accounts[i].name, name, ZEROOS_ACCESS_USERNAME_MAX)) {
            account = &db->accounts[i];
            break;
        }
    }
    if (!account)
        return ZEROOS_ACCESS_ENOENT;
    /* Lockout uses a signed wrap-safe compare so a tick counter rollover
     * cannot unlock an account early. */
    if (account->locked_until != 0 &&
        (int32_t)(now - account->locked_until) < 0)
        return ZEROOS_ACCESS_ELOCKED;
    account->locked_until = 0;
    result = zeroos_access_password_verify(account->password, password, length);
    if (result != ZEROOS_ACCESS_OK) {
        ++account->failures;
        if (account->failures >= ZEROOS_ACCESS_LOCKOUT_MAX) {
            account->failures = 0;
            account->locked_until = now + ZEROOS_ACCESS_LOCKOUT_TICKS;
        }
        return result == ZEROOS_ACCESS_EINVAL ? ZEROOS_ACCESS_EAUTH : result;
    }
    account->failures = 0;
    if (out_account)
        *out_account = account;
    return ZEROOS_ACCESS_OK;
}

/* Lost-credential recovery. This is the one defined way back into an account
 * whose password is gone: an out-of-band, root-only reset of the stored
 * record. It never asks for the old password (that is what was lost), never
 * bypasses the record validator, and clears the failure counter and lockout
 * window so a locked account is not left unreachable after the reset. */
int zeroos_access_userdb_recover_password(
    struct zeroos_access_userdb *db, uint32_t actor_uid, const char *name,
    const uint8_t record[ZEROOS_ACCESS_PASSWORD_RECORD],
    struct zeroos_access_account **out_account) {
    struct zeroos_access_account *account = 0;
    uint32_t i;

    if (!db || !account_name_ok(name) || !record)
        return ZEROOS_ACCESS_EINVAL;
    /* Fail closed on the actor before touching any account state. */
    if (actor_uid != 0)
        return ZEROOS_ACCESS_EPERM;
    if (zeroos_access_password_decode(record, 0, 0, 0) != ZEROOS_ACCESS_OK)
        return ZEROOS_ACCESS_EINVAL;
    for (i = 0; i < ZEROOS_ACCESS_MAX_USERS; ++i) {
        if (!db->accounts[i].used)
            continue;
        if (access_streq(db->accounts[i].name, name, ZEROOS_ACCESS_USERNAME_MAX)) {
            account = &db->accounts[i];
            break;
        }
    }
    if (!account)
        return ZEROOS_ACCESS_ENOENT;
    memcpy(account->password, record, ZEROOS_ACCESS_PASSWORD_RECORD);
    account->auth_enabled = 1;
    account->failures = 0;
    account->locked_until = 0;
    ++account->recovery_resets;
    if (out_account)
        *out_account = account;
    return ZEROOS_ACCESS_OK;
}

/* ------------------------------------------------------------------ sessions */

void zeroos_session_table_init(struct zeroos_session_table *table) {
    if (!table)
        return;
    memset(table, 0, sizeof(*table));
}

static int session_name_ok(const char *name) {
    uint32_t i;
    if (!name)
        return 0;
    for (i = 0; i < ZEROOS_ACCESS_SESSION_NAME_MAX; ++i) {
        if (name[i] == 0)
            return i > 0;
        if ((unsigned char)name[i] < 0x20 || (unsigned char)name[i] > 0x7e)
            return 0;
    }
    return 0;
}

int32_t zeroos_session_console_slot(const struct zeroos_session_table *table) {
    uint32_t i;
    if (!table)
        return -1;
    for (i = 0; i < ZEROOS_ACCESS_MAX_SESSIONS; ++i) {
        const struct zeroos_session *session = &table->sessions[i];
        if (session->state == ZEROOS_SESSION_ACTIVE &&
            (session->capabilities & ZEROOS_SESSION_CAP_DISPLAY) != 0)
            return (int32_t)i;
    }
    return -1;
}

int zeroos_session_open(struct zeroos_session_table *table, const char *name,
                        uint32_t uid, uint32_t gid, uint64_t capabilities,
                        uint32_t now, uint32_t *slot_out) {
    uint32_t i, length = 0;
    if (!table || !session_name_ok(name) ||
        (capabilities & ~ZEROOS_SESSION_CAP_ALL) != 0)
        return ZEROOS_ACCESS_EINVAL;
    while (name[length])
        ++length;
    for (i = 0; i < ZEROOS_ACCESS_MAX_SESSIONS; ++i) {
        struct zeroos_session *session = &table->sessions[i];
        if (session->state == ZEROOS_SESSION_ACTIVE ||
            session->state == ZEROOS_SESSION_LOCKED)
            continue;
        uint32_t next_generation;
        /* The generation counter survives slot reuse: it is read before the
         * slot is cleared so a handle minted for a previous occupant can
         * never alias a new session. */
        next_generation = session->generation + 1U;
        if (next_generation == 0)
            next_generation = 1U;
        memset(session, 0, sizeof(*session));
        session->generation = next_generation;
        /* Fast user switching: at most one ACTIVE session owns the console.
         * A second DISPLAY session is authenticated and live in the table
         * but starts LOCKED (zero effective capabilities) until a switch
         * brings it to the console. */
        session->state = ((capabilities & ZEROOS_SESSION_CAP_DISPLAY) != 0 &&
                          zeroos_session_console_slot(table) >= 0)
                             ? ZEROOS_SESSION_LOCKED
                             : ZEROOS_SESSION_ACTIVE;
        session->uid = uid;
        session->gid = gid;
        session->name_len = (uint16_t)length;
        memcpy(session->name, name, length);
        session->name[length] = 0;
        session->capabilities = capabilities;
        session->created_tick = now;
        session->last_activity_tick = now;
        if (slot_out)
            *slot_out = i;
        return ZEROOS_ACCESS_OK;
    }
    return ZEROOS_ACCESS_ELIMIT;
}

static struct zeroos_session *session_slot(struct zeroos_session_table *table,
                                           uint32_t slot) {
    if (!table || slot >= ZEROOS_ACCESS_MAX_SESSIONS)
        return 0;
    if (table->sessions[slot].state == ZEROOS_SESSION_FREE)
        return 0;
    return &table->sessions[slot];
}

int zeroos_session_lock(struct zeroos_session_table *table, uint32_t slot) {
    struct zeroos_session *session = session_slot(table, slot);
    if (!session)
        return ZEROOS_ACCESS_EBADF;
    if (session->state == ZEROOS_SESSION_LOGGED_OUT)
        return ZEROOS_ACCESS_EPERM;
    if (session->state == ZEROOS_SESSION_LOCKED)
        return ZEROOS_ACCESS_OK;          /* idempotent */
    session->state = ZEROOS_SESSION_LOCKED;
    return ZEROOS_ACCESS_OK;
}

int zeroos_session_unlock(struct zeroos_session_table *table, uint32_t slot) {
    struct zeroos_session *session = session_slot(table, slot);
    if (!session)
        return ZEROOS_ACCESS_EBADF;
    if (session->state == ZEROOS_SESSION_LOGGED_OUT)
        return ZEROOS_ACCESS_EPERM;
    if ((session->capabilities & ZEROOS_SESSION_CAP_DISPLAY) != 0 &&
        zeroos_session_console_slot(table) >= 0 &&
        (uint32_t)zeroos_session_console_slot(table) != slot)
        return ZEROOS_ACCESS_EPERM;       /* console owned: switch instead */
    session->state = ZEROOS_SESSION_ACTIVE;
    return ZEROOS_ACCESS_OK;
}

int zeroos_session_switch_console(struct zeroos_session_table *table,
                                  uint32_t to_slot) {
    struct zeroos_session *target;
    int32_t owner;
    if (!table || to_slot >= ZEROOS_ACCESS_MAX_SESSIONS)
        return ZEROOS_ACCESS_EBADF;
    target = &table->sessions[to_slot];
    if (target->state == ZEROOS_SESSION_FREE)
        return ZEROOS_ACCESS_EBADF;
    if (target->state == ZEROOS_SESSION_LOGGED_OUT ||
        (target->capabilities & ZEROOS_SESSION_CAP_DISPLAY) == 0)
        return ZEROOS_ACCESS_EINVAL;
    owner = zeroos_session_console_slot(table);
    if (owner == (int32_t)to_slot)
        return ZEROOS_ACCESS_OK;          /* already on the console */
    if (owner >= 0) {
        /* The outgoing owner stays live and keeps its identity, but leaves
         * the console: LOCKED means its effective capability mask is zero
         * until it switches back. */
        table->sessions[owner].state = ZEROOS_SESSION_LOCKED;
    }
    target->state = ZEROOS_SESSION_ACTIVE;
    return ZEROOS_ACCESS_OK;
}

int zeroos_session_logout(struct zeroos_session_table *table, uint32_t slot) {
    struct zeroos_session *session = session_slot(table, slot);
    if (!session)
        return ZEROOS_ACCESS_EBADF;
    if (session->state == ZEROOS_SESSION_LOGGED_OUT)
        return ZEROOS_ACCESS_OK;          /* idempotent */
    session->state = ZEROOS_SESSION_LOGGED_OUT;
    session->capabilities = 0;
    return ZEROOS_ACCESS_OK;
}

uint64_t zeroos_session_effective_caps(const struct zeroos_session_table *table,
                                       uint32_t slot) {
    if (!table || slot >= ZEROOS_ACCESS_MAX_SESSIONS ||
        table->sessions[slot].state != ZEROOS_SESSION_ACTIVE)
        return 0;
    return table->sessions[slot].capabilities;
}

int zeroos_session_has_cap(const struct zeroos_session_table *table,
                           uint32_t slot, uint64_t capability) {
    if (!table || slot >= ZEROOS_ACCESS_MAX_SESSIONS)
        return ZEROOS_ACCESS_EBADF;
    if (table->sessions[slot].state == ZEROOS_SESSION_FREE)
        return ZEROOS_ACCESS_EBADF;
    if (capability == 0 || (capability & (capability - 1ULL)) != 0 ||
        (capability & ~ZEROOS_SESSION_CAP_ALL) != 0)
        return ZEROOS_ACCESS_EINVAL;
    if ((zeroos_session_effective_caps(table, slot) & capability) != 0)
        return ZEROOS_ACCESS_OK;
    return ZEROOS_ACCESS_EPERM;
}

uint64_t zeroos_session_revoke(struct zeroos_session_table *table,
                               uint32_t slot, uint64_t capability_mask) {
    uint64_t removed;
    struct zeroos_session *session = session_slot(table, slot);
    if (!session)
        return 0;
    capability_mask &= ZEROOS_SESSION_CAP_ALL;
    removed = session->capabilities & capability_mask;
    session->capabilities &= ~capability_mask;
    return removed;
}

int zeroos_session_idle(const struct zeroos_session_table *table, uint32_t slot,
                        uint32_t now, uint32_t max_idle_ticks) {
    if (!table || slot >= ZEROOS_ACCESS_MAX_SESSIONS)
        return 1;
    if (table->sessions[slot].state != ZEROOS_SESSION_ACTIVE)
        return 1;
    return (uint32_t)(now - table->sessions[slot].last_activity_tick) >
           max_idle_ticks;
}

void zeroos_session_touch(struct zeroos_session_table *table, uint32_t slot,
                          uint32_t now) {
    if (!table || slot >= ZEROOS_ACCESS_MAX_SESSIONS)
        return;
    if (table->sessions[slot].state == ZEROOS_SESSION_ACTIVE)
        table->sessions[slot].last_activity_tick = now;
}

/* -------------------------------------------------------- shutdown ordering */

void zeroos_shutdown_init(struct zeroos_shutdown_state *state) {
    if (!state)
        return;
    memset(state, 0, sizeof(*state));
}

uint32_t zeroos_shutdown_next_phase(const struct zeroos_shutdown_state *state) {
    if (!state)
        return ZEROOS_SHUTDOWN_PHASE_COUNT;
    return state->current_phase < ZEROOS_SHUTDOWN_PHASE_COUNT ?
           state->current_phase : ZEROOS_SHUTDOWN_PHASE_COUNT;
}

int zeroos_shutdown_step(struct zeroos_shutdown_state *state, int outcome,
                         uint32_t max_attempts) {
    if (!state || state->current_phase >= ZEROOS_SHUTDOWN_PHASE_COUNT)
        return ZEROOS_ACCESS_EINVAL;
    if (outcome != ZEROOS_SHUTDOWN_STEP_OK &&
        outcome != ZEROOS_SHUTDOWN_STEP_AGAIN &&
        outcome != ZEROOS_SHUTDOWN_STEP_FAIL)
        return ZEROOS_ACCESS_EINVAL;
    if (max_attempts == 0)
        max_attempts = 1;
    state->entered[state->current_phase] = 1;
    ++state->attempts;
    if (outcome == ZEROOS_SHUTDOWN_STEP_OK) {
        state->completed[state->current_phase] = 1;
        ++state->current_phase;
        state->attempts = 0;      /* each phase gets its own retry budget */
        return ZEROOS_SHUTDOWN_STEP_OK;
    }
    if (outcome == ZEROOS_SHUTDOWN_STEP_FAIL ||
        state->attempts >= max_attempts) {
        if (!state->forced)
            ++state->escalations;
        state->forced = 1;
        return ZEROOS_SHUTDOWN_STEP_FAIL;
    }
    /* Retry with remaining budget: report FAIL only on the last allowed
     * attempt, otherwise AGAIN so the caller knows to re-run the phase. */
    return ZEROOS_SHUTDOWN_STEP_AGAIN;
}

int zeroos_shutdown_complete(const struct zeroos_shutdown_state *state) {
    if (!state)
        return 0;
    return state->current_phase >= ZEROOS_SHUTDOWN_PHASE_COUNT;
}

const char *zeroos_shutdown_phase_name(uint32_t phase) {
    switch (phase) {
    case ZEROOS_SHUTDOWN_STOP_NEW_WORK: return "stop-new-work";
    case ZEROOS_SHUTDOWN_DRAIN_WORKERS: return "drain-workers";
    case ZEROOS_SHUTDOWN_CANCEL_TIMERS: return "cancel-timers";
    case ZEROOS_SHUTDOWN_FLUSH_STORAGE: return "flush-storage";
    case ZEROOS_SHUTDOWN_CLOSE_NETWORK: return "close-network";
    case ZEROOS_SHUTDOWN_STOP_DISPLAY: return "stop-display";
    case ZEROOS_SHUTDOWN_REVOKE_CAPS: return "revoke-caps";
    case ZEROOS_SHUTDOWN_POWER_OFF: return "power-off";
    default: return "unknown";
    }
}

/* ---------------------------------------------------------------- self-test */

static int access_core_fail(const char *what, int line) {
    (void)what;
    (void)line;
    return -1;
}

/* Test-only note: the kernel self-test below is line-numbered; when it fails
 * during host testing the printed line localizes the check. */

#define AC_CHECK(cond) do { if (!(cond)) return access_core_fail(#cond, __LINE__); } while (0)

int zeroos_access_core_self_test(void) {
    struct zeroos_cred cred = { 0, 0 };
    struct zeroos_access_userdb db;
    struct zeroos_access_account *account = 0;
    struct zeroos_session_table sessions;
    struct zeroos_shutdown_state shutdown;
    uint8_t salt[ZEROOS_ACCESS_SALT_LEN];
    uint8_t hash[ZEROOS_ACCESS_HASH_LEN];
    uint8_t record[ZEROOS_ACCESS_PASSWORD_RECORD];
    uint32_t i, slot = 0;

    /* Credentials: root may set, non-root may not escalate. */
    AC_CHECK(zeroos_cred_is_root(&cred) == 1);
    AC_CHECK(zeroos_cred_set(&cred, 1000, 1000) == ZEROOS_ACCESS_OK);
    AC_CHECK(cred.uid == 1000 && cred.gid == 1000);
    AC_CHECK(zeroos_cred_is_root(&cred) == 0);
    AC_CHECK(zeroos_cred_set(&cred, 0, 0) == ZEROOS_ACCESS_EPERM);
    AC_CHECK(cred.uid == 1000);
    AC_CHECK(zeroos_cred_set(0, 0, 0) == ZEROOS_ACCESS_EINVAL);

    /* File access: owner/group/other + root bypass. */
    AC_CHECK(zeroos_access_check(0, 0, 0600, 0, 0, ZEROOS_ACCESS_MAY_READ) ==
             ZEROOS_ACCESS_OK);
    AC_CHECK(zeroos_access_check(0, 0, 0000, 1000, 1000,
                                 ZEROOS_ACCESS_MAY_EXEC) == ZEROOS_ACCESS_OK);
    AC_CHECK(zeroos_access_check(1000, 1000, 0600, 1000, 1000,
                                 ZEROOS_ACCESS_MAY_READ) == ZEROOS_ACCESS_OK);
    AC_CHECK(zeroos_access_check(1000, 1000, 0600, 1000, 1000,
                                 ZEROOS_ACCESS_MAY_WRITE) == ZEROOS_ACCESS_OK);
    AC_CHECK(zeroos_access_check(1000, 1000, 0600, 1000, 1000,
                                 ZEROOS_ACCESS_MAY_EXEC) == ZEROOS_ACCESS_EACCES);
    AC_CHECK(zeroos_access_check(1001, 2000, 0640, 1000, 2000,
                                 ZEROOS_ACCESS_MAY_READ) == ZEROOS_ACCESS_OK);
    AC_CHECK(zeroos_access_check(1001, 2000, 0640, 1000, 2000,
                                 ZEROOS_ACCESS_MAY_WRITE) == ZEROOS_ACCESS_EACCES);
    AC_CHECK(zeroos_access_check(1001, 2001, 0644, 1000, 2000,
                                 ZEROOS_ACCESS_MAY_READ) == ZEROOS_ACCESS_OK);
    AC_CHECK(zeroos_access_check(1001, 2001, 0644, 1000, 2000,
                                 ZEROOS_ACCESS_MAY_WRITE) == ZEROOS_ACCESS_EACCES);
    AC_CHECK(zeroos_access_check(1000, 1000, 0755, 0, 0, 8U) ==
             ZEROOS_ACCESS_EINVAL);
    AC_CHECK(zeroos_access_follow_symlink(1000, 1000, 0555, 0, 0) ==
             ZEROOS_ACCESS_OK);
    AC_CHECK(zeroos_access_follow_symlink(1000, 1000, 0444, 0, 0) ==
             ZEROOS_ACCESS_EACCES);
    AC_CHECK(zeroos_access_sanitize_mode(0, 07777U) == 07777U);
    AC_CHECK(zeroos_access_sanitize_mode(1000, 06777U) == 00777U);

    /* Password records: deterministic, fail-closed decode, constant time. */
    for (i = 0; i < ZEROOS_ACCESS_SALT_LEN; ++i)
        salt[i] = (uint8_t)(0x11U + i);
    zeroos_access_hash_password(salt, "correct horse", 13,
                                ZEROOS_ACCESS_ITERATIONS, hash);
    AC_CHECK(zeroos_access_password_encode(record, salt,
                                           ZEROOS_ACCESS_ITERATIONS,
                                           hash) == ZEROOS_ACCESS_OK);
    AC_CHECK(zeroos_access_password_decode(record, 0, 0, 0) == ZEROOS_ACCESS_OK);
    AC_CHECK(zeroos_access_password_verify(record, "correct horse", 13) ==
             ZEROOS_ACCESS_OK);
    AC_CHECK(zeroos_access_password_verify(record, "correct horsf", 13) ==
             ZEROOS_ACCESS_EAUTH);
    AC_CHECK(zeroos_access_password_verify(record, "correct", 7) ==
             ZEROOS_ACCESS_EAUTH);
    {
        uint8_t tampered[ZEROOS_ACCESS_PASSWORD_RECORD];
        memcpy(tampered, record, sizeof(tampered));
        tampered[28] ^= 0x01;
        AC_CHECK(zeroos_access_password_verify(tampered, "correct horse", 13) ==
                 ZEROOS_ACCESS_EAUTH);
        tampered[0] = 'X';
        AC_CHECK(zeroos_access_password_verify(tampered, "correct horse", 13) ==
                 ZEROOS_ACCESS_EINVAL);
        memcpy(tampered, record, sizeof(tampered));
        tampered[63] = 0x7f;
        AC_CHECK(zeroos_access_password_decode(tampered, 0, 0, 0) ==
                 ZEROOS_ACCESS_EINVAL);
        memcpy(tampered, record, sizeof(tampered));
        tampered[24] = 0x7f;    /* iteration count above the cap */
        AC_CHECK(zeroos_access_password_decode(tampered, 0, 0, 0) ==
                 ZEROOS_ACCESS_EINVAL);
    }
    AC_CHECK(zeroos_access_compare((const uint8_t *)"abcd", (const uint8_t *)"abcd", 4) == 0);
    AC_CHECK(zeroos_access_compare((const uint8_t *)"abcd", (const uint8_t *)"abce", 4) != 0);
    AC_CHECK(zeroos_access_compare(0, (const uint8_t *)"a", 1) != 0);

    /* Authentication: lockout after repeated failures, then unlock by time. */
    zeroos_access_userdb_init(&db);
    AC_CHECK(zeroos_access_userdb_add(&db, "alice", 1000, 1000, record) ==
             ZEROOS_ACCESS_OK);
    AC_CHECK(zeroos_access_userdb_add(&db, "alice", 1001, 1000, record) ==
             ZEROOS_ACCESS_EINVAL);
    AC_CHECK(zeroos_access_userdb_add(&db, "bob", 1000, 1000, record) ==
             ZEROOS_ACCESS_EINVAL);
    AC_CHECK(zeroos_access_userdb_add(&db, "", 1002, 1002, record) ==
             ZEROOS_ACCESS_EINVAL);
    {
        uint8_t bad_record[ZEROOS_ACCESS_PASSWORD_RECORD];
        memset(bad_record, 0, sizeof(bad_record));
        AC_CHECK(zeroos_access_userdb_add(&db, "bad", 1002, 1002, bad_record) ==
                 ZEROOS_ACCESS_EINVAL);
    }
    AC_CHECK(zeroos_access_userdb_find(&db, "alice") != 0);
    AC_CHECK(zeroos_access_userdb_find(&db, "carol") == 0);
    AC_CHECK(zeroos_access_authenticate(&db, "carol", "x", 1, 0, &account) ==
             ZEROOS_ACCESS_ENOENT);
    AC_CHECK(zeroos_access_authenticate(&db, "alice", "wrong", 5, 0, &account) ==
             ZEROOS_ACCESS_EAUTH);
    AC_CHECK(zeroos_access_authenticate(&db, "alice", "correct horse", 13, 1,
                                        &account) == ZEROOS_ACCESS_OK);
    AC_CHECK(account != 0 && account->uid == 1000);
    for (i = 0; i < ZEROOS_ACCESS_LOCKOUT_MAX; ++i)
        AC_CHECK(zeroos_access_authenticate(&db, "alice", "wrong", 5, 2,
                                            &account) == ZEROOS_ACCESS_EAUTH);
    /* Even the right password is refused while locked. */
    AC_CHECK(zeroos_access_authenticate(&db, "alice", "correct horse", 13, 3,
                                        &account) == ZEROOS_ACCESS_ELOCKED);
    AC_CHECK(zeroos_access_authenticate(&db, "alice", "correct horse", 13,
                                        2 + ZEROOS_ACCESS_LOCKOUT_TICKS + 1,
                                        &account) == ZEROOS_ACCESS_OK);

    /* Lost-credential recovery: root-only, fail-closed, clears the lockout. */
    AC_CHECK(zeroos_access_userdb_recover_password(&db, 1000, "alice", record,
                                                   0) == ZEROOS_ACCESS_EPERM);
    AC_CHECK(zeroos_access_userdb_recover_password(&db, 0, "carol", record,
                                                   0) == ZEROOS_ACCESS_ENOENT);
    {
        uint8_t bad_record[ZEROOS_ACCESS_PASSWORD_RECORD];
        memset(bad_record, 0, sizeof(bad_record));
        AC_CHECK(zeroos_access_userdb_recover_password(&db, 0, "alice",
                                                       bad_record, 0) ==
                 ZEROOS_ACCESS_EINVAL);
    }
    AC_CHECK(zeroos_access_userdb_recover_password(&db, 0, "alice", record,
                                                   &account) ==
             ZEROOS_ACCESS_OK);
    AC_CHECK(account != 0 && account->recovery_resets == 1 &&
             account->failures == 0 && account->locked_until == 0 &&
             account->auth_enabled == 1);
    AC_CHECK(zeroos_access_authenticate(&db, "alice", "correct horse", 13, 40,
                                        &account) == ZEROOS_ACCESS_OK);

    /* Fast user switching: one console owner, concurrent sessions. */
    {
        struct zeroos_session_table switch_table;
        uint32_t first = 0, second = 0;
        zeroos_session_table_init(&switch_table);
        AC_CHECK(zeroos_session_console_slot(&switch_table) == -1);
        AC_CHECK(zeroos_session_open(&switch_table, "alice", 1000, 1000,
                                     ZEROOS_SESSION_CAP_FILES |
                                     ZEROOS_SESSION_CAP_DISPLAY, 40,
                                     &first) == ZEROOS_ACCESS_OK);
        AC_CHECK(zeroos_session_console_slot(&switch_table) == (int32_t)first);
        AC_CHECK(zeroos_session_open(&switch_table, "bob", 1001, 1000,
                                     ZEROOS_SESSION_CAP_FILES |
                                     ZEROOS_SESSION_CAP_DISPLAY, 41,
                                     &second) == ZEROOS_ACCESS_OK);
        AC_CHECK(switch_table.sessions[second].state == ZEROOS_SESSION_LOCKED);
        AC_CHECK(zeroos_session_effective_caps(&switch_table, second) == 0);
        AC_CHECK(zeroos_session_unlock(&switch_table, second) ==
                 ZEROOS_ACCESS_EPERM);
        AC_CHECK(zeroos_session_switch_console(&switch_table, second) ==
                 ZEROOS_ACCESS_OK);
        AC_CHECK(zeroos_session_console_slot(&switch_table) == (int32_t)second);
        AC_CHECK(switch_table.sessions[first].state == ZEROOS_SESSION_LOCKED);
        AC_CHECK(zeroos_session_switch_console(&switch_table, first) ==
                 ZEROOS_ACCESS_OK);
        AC_CHECK(zeroos_session_console_slot(&switch_table) == (int32_t)first);
        AC_CHECK(zeroos_session_switch_console(&switch_table, 99) ==
                 ZEROOS_ACCESS_EBADF);
        AC_CHECK(zeroos_session_logout(&switch_table, first) ==
                 ZEROOS_ACCESS_OK);
        AC_CHECK(zeroos_session_console_slot(&switch_table) == -1);
        AC_CHECK(zeroos_session_switch_console(&switch_table, first) ==
                 ZEROOS_ACCESS_EINVAL);
    }

    /* Sessions: open, capability checks, lock suspends, logout revokes. */
    zeroos_session_table_init(&sessions);
    AC_CHECK(zeroos_session_open(&sessions, "alice", 1000, 1000,
                                 ZEROOS_SESSION_CAP_FILES | ZEROOS_SESSION_CAP_NET,
                                 10, &slot) == ZEROOS_ACCESS_OK);
    AC_CHECK(zeroos_session_has_cap(&sessions, slot, ZEROOS_SESSION_CAP_FILES) ==
             ZEROOS_ACCESS_OK);
    AC_CHECK(zeroos_session_has_cap(&sessions, slot, ZEROOS_SESSION_CAP_POWER) ==
             ZEROOS_ACCESS_EPERM);
    AC_CHECK(zeroos_session_effective_caps(&sessions, slot) ==
             (ZEROOS_SESSION_CAP_FILES | ZEROOS_SESSION_CAP_NET));
    AC_CHECK(zeroos_session_lock(&sessions, slot) == ZEROOS_ACCESS_OK);
    AC_CHECK(zeroos_session_effective_caps(&sessions, slot) == 0);
    AC_CHECK(zeroos_session_has_cap(&sessions, slot, ZEROOS_SESSION_CAP_FILES) ==
             ZEROOS_ACCESS_EPERM);
    AC_CHECK(zeroos_session_unlock(&sessions, slot) == ZEROOS_ACCESS_OK);
    AC_CHECK(zeroos_session_has_cap(&sessions, slot, ZEROOS_SESSION_CAP_NET) ==
             ZEROOS_ACCESS_OK);
    AC_CHECK(zeroos_session_revoke(&sessions, slot, ZEROOS_SESSION_CAP_NET) ==
             ZEROOS_SESSION_CAP_NET);
    AC_CHECK(zeroos_session_effective_caps(&sessions, slot) ==
             ZEROOS_SESSION_CAP_FILES);
    AC_CHECK(zeroos_session_logout(&sessions, slot) == ZEROOS_ACCESS_OK);
    AC_CHECK(zeroos_session_effective_caps(&sessions, slot) == 0);
    AC_CHECK(zeroos_session_unlock(&sessions, slot) == ZEROOS_ACCESS_EPERM);
    AC_CHECK(zeroos_session_has_cap(&sessions, slot, ZEROOS_SESSION_CAP_FILES) ==
             ZEROOS_ACCESS_EPERM);
    AC_CHECK(zeroos_session_idle(&sessions, slot, 100000, 10) == 1);
    AC_CHECK(zeroos_session_open(&sessions, "root", 0, 0,
                                 ZEROOS_SESSION_CAP_ALL, 50, &slot) ==
             ZEROOS_ACCESS_OK);
    AC_CHECK(zeroos_session_idle(&sessions, slot, 55, 10) == 0);
    zeroos_session_touch(&sessions, slot, 55);
    AC_CHECK(zeroos_session_idle(&sessions, slot, 60, 10) == 0);
    AC_CHECK(zeroos_session_idle(&sessions, slot, 66, 10) == 1);
    AC_CHECK(zeroos_session_open(&sessions, "bad", 0, 0, 1ULL << 40, 0, &slot) ==
             ZEROOS_ACCESS_EINVAL);
    AC_CHECK(zeroos_session_lock(&sessions, 99) == ZEROOS_ACCESS_EBADF);
    AC_CHECK(zeroos_session_has_cap(&sessions, slot, 0) == ZEROOS_ACCESS_EINVAL ||
             zeroos_session_has_cap(&sessions, slot, 0) == ZEROOS_ACCESS_EBADF);

    /* Shutdown ordering: strict phase progression, escalation on failure. */
    zeroos_shutdown_init(&shutdown);
    AC_CHECK(zeroos_shutdown_next_phase(&shutdown) ==
             ZEROOS_SHUTDOWN_STOP_NEW_WORK);
    AC_CHECK(zeroos_shutdown_step(&shutdown, ZEROOS_SHUTDOWN_STEP_AGAIN, 3) ==
             ZEROOS_SHUTDOWN_STEP_AGAIN);
    AC_CHECK(zeroos_shutdown_step(&shutdown, ZEROOS_SHUTDOWN_STEP_AGAIN, 3) ==
             ZEROOS_SHUTDOWN_STEP_AGAIN);
    AC_CHECK(zeroos_shutdown_step(&shutdown, ZEROOS_SHUTDOWN_STEP_AGAIN, 3) ==
             ZEROOS_SHUTDOWN_STEP_FAIL);
    AC_CHECK(shutdown.forced == 1 && shutdown.escalations == 1);
    AC_CHECK(zeroos_shutdown_step(&shutdown, ZEROOS_SHUTDOWN_STEP_OK, 3) ==
             ZEROOS_SHUTDOWN_STEP_OK);
    for (i = 1; i < ZEROOS_SHUTDOWN_PHASE_COUNT; ++i) {
        AC_CHECK(zeroos_shutdown_next_phase(&shutdown) == i);
        AC_CHECK(zeroos_shutdown_step(&shutdown, ZEROOS_SHUTDOWN_STEP_OK, 3) ==
                 ZEROOS_SHUTDOWN_STEP_OK);
    }
    AC_CHECK(zeroos_shutdown_complete(&shutdown) == 1);
    AC_CHECK(zeroos_shutdown_next_phase(&shutdown) ==
             ZEROOS_SHUTDOWN_PHASE_COUNT);
    AC_CHECK(zeroos_shutdown_step(&shutdown, ZEROOS_SHUTDOWN_STEP_OK, 3) ==
             ZEROOS_ACCESS_EINVAL);
    for (i = 0; i < ZEROOS_SHUTDOWN_PHASE_COUNT; ++i)
        AC_CHECK(zeroos_shutdown_phase_name(i)[0] != 0);
    return 0;
}
