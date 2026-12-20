#include "access.h"
#include "shutdown.h"
#include "ipc.h"
#include "shmem.h"
#include "process.h"
#include "syscall.h"
#include "sync.h"
#include "task.h"
#include "timer.h"
#include "kstring.h"

/*
 * Kernel access-control layer. See kernel/access.h for the policy summary.
 *
 * Locking: `access_lock` is an IRQ-saving leaf spinlock guarding the session
 * table and every counter. Shutdown phases either read the shutdown state
 * through its own helper or use the non-blocking helpers in kernel/shutdown.c,
 * which take no access_lock.
 */

static struct spinlock access_lock;
static uint8_t access_initialized;
static uint32_t access_denied_grants;
static uint32_t access_denied_caps_denied;
static uint32_t access_next_handle_generation = 1;

/* ------------------------------------------------------------------ */
/* Sessions                                                            */

static struct zeroos_session_table session_table;
static uint8_t access_session_initialized;

int access_session_open(struct process *owner, const char *name,
                        uint32_t name_len, uint32_t uid, uint32_t gid,
                        uint64_t capabilities, uint64_t *handle_out) {
    char local_name[ZEROOS_ACCESS_SESSION_NAME_MAX + 1U];
    uint32_t slot = 0;
    uint32_t now = (uint32_t)timer_ticks();
    uint64_t flags;
    int result;

    if (!owner || !handle_out || !name || name_len == 0 ||
        name_len > ZEROOS_ACCESS_SESSION_NAME_MAX)
        return -ZEROOS_EINVAL;
    if (capabilities & ~ZEROOS_SESSION_CAP_ALL)
        return -ZEROOS_EINVAL;
    if (shutdown_refusing_work())
        return -ZEROOS_EPERM;           /* no new sessions during shutdown */
    /* Only root may open a session for another identity. */
    if (owner->uid != 0 && (uid != owner->uid || gid != owner->gid))
        return -ZEROOS_EPERM;
    for (uint32_t i = 0; i < name_len; ++i) {
        unsigned char c = (unsigned char)name[i];
        if (c == 0 || c < 0x20 || c > 0x7e)
            return -ZEROOS_EINVAL;
        local_name[i] = name[i];
    }
    local_name[name_len] = 0;

    flags = spin_lock_irqsave(&access_lock);
    if (access_process_is_bound(owner)) {
        spin_unlock_irqrestore(&access_lock, flags);
        return -ZEROOS_EBUSY;
    }
    result = zeroos_session_open(&session_table, local_name, uid, gid,
                                 capabilities, now, &slot);
    if (result != ZEROOS_ACCESS_OK) {
        spin_unlock_irqrestore(&access_lock, flags);
        return result == ZEROOS_ACCESS_ELIMIT ? -ZEROOS_ENOMEM :
                                                -ZEROOS_EINVAL;
    }
    owner->session_slot = (int32_t)slot;
    owner->session_generation = session_table.sessions[slot].generation;
    owner->session_owner = 1;
    *handle_out = ((uint64_t)session_table.sessions[slot].generation << 8) |
                  ((uint64_t)slot + 1ULL);
    spin_unlock_irqrestore(&access_lock, flags);
    (void)access_next_handle_generation;
    return 0;
}

static int session_decode(const struct process *owner, uint64_t handle,
                          uint32_t *slot_out) {
    uint32_t encoded_slot = (uint32_t)(handle & 0xffULL);
    if (!owner->session_owner)
        return -ZEROOS_EPERM;
    uint64_t generation = handle >> 8;
    if (encoded_slot == 0 || encoded_slot > ZEROOS_ACCESS_MAX_SESSIONS ||
        generation == 0 || generation > 0xffffffffULL)
        return -ZEROOS_EBADF;
    uint32_t slot = encoded_slot - 1U;
    if (owner->session_slot != (int32_t)slot ||
        owner->session_generation != (uint32_t)generation ||
        session_table.sessions[slot].generation != (uint32_t)generation ||
        session_table.sessions[slot].state == ZEROOS_SESSION_FREE)
        return -ZEROOS_EBADF;
    *slot_out = slot;
    return 0;
}

/* Revoke every delegated handle held by processes bound to `slot` with
 * generation `generation`. Used when fast user switching locks the outgoing
 * console owner: its session is already LOCKED (no capability check can
 * pass), and this closes its existing handle grants too. Runs outside
 * access_lock because the IPC/shmem revoke paths take their own locks. */
static void access_revoke_slot_holders(uint32_t slot, uint32_t generation) {
    uint32_t count = process_count();
    for (uint32_t i = 0; i < count; ++i) {
        struct process *process = process_at(i);
        if (!process)
            continue;
        if (process->session_slot == (int32_t)slot &&
            process->session_generation == generation)
            (void)access_revoke_process_caps(process);
    }
}

int access_session_ctl(struct process *owner, uint64_t handle, uint32_t action) {
    uint32_t slot = 0;
    uint64_t flags;
    int result;
    int32_t previous_console = -1;
    uint32_t previous_generation = 0;
    int32_t opened_console;

    if (!owner)
        return -ZEROOS_EPERM;
    if (action != ZEROOS_SESSION_ACTION_LOCK &&
        action != ZEROOS_SESSION_ACTION_UNLOCK &&
        action != ZEROOS_SESSION_ACTION_LOGOUT &&
        action != ZEROOS_SESSION_ACTION_DETACH &&
        action != ZEROOS_SESSION_ACTION_SWITCH)
        return -ZEROOS_EINVAL;
    flags = spin_lock_irqsave(&access_lock);
    result = session_decode(owner, handle, &slot);
    if (result != 0) {
        spin_unlock_irqrestore(&access_lock, flags);
        return result;
    }
    if (action == ZEROOS_SESSION_ACTION_SWITCH) {
        /* Fast user switching: bring the caller's own session (which must
         * be live and have requested DISPLAY) to the console. The outgoing
         * console owner is locked, never logged out, so it can switch back
         * without re-authenticating; no capability is added by the switch. */
        opened_console = zeroos_session_console_slot(&session_table);
        previous_console = opened_console;
        if (opened_console >= 0)
            previous_generation =
                session_table.sessions[opened_console].generation;
        result = zeroos_session_switch_console(&session_table, slot);
        if (result != ZEROOS_ACCESS_OK) {
            spin_unlock_irqrestore(&access_lock, flags);
            if (result == ZEROOS_ACCESS_EPERM)
                return -ZEROOS_EPERM;
            if (result == ZEROOS_ACCESS_EINVAL)
                return -ZEROOS_EINVAL;
            return -ZEROOS_EBADF;
        }
        spin_unlock_irqrestore(&access_lock, flags);
        if (previous_console >= 0 && previous_console != (int32_t)slot)
            access_revoke_slot_holders((uint32_t)previous_console,
                                       previous_generation);
        return 0;
    }
    if (action == ZEROOS_SESSION_ACTION_DETACH) {
        /* Only a root process may detach, and only once its session is
         * LOGGED_OUT with zero capabilities: detaching never restores
         * privilege, it just returns the boot service to its unbound
         * kernel identity. */
        if (owner->uid != 0 ||
            session_table.sessions[slot].state != ZEROOS_SESSION_LOGGED_OUT ||
            session_table.sessions[slot].capabilities != 0) {
            spin_unlock_irqrestore(&access_lock, flags);
            return -ZEROOS_EPERM;
        }
        owner->session_slot = -1;
        owner->session_generation = 0;
        owner->session_owner = 0;
        spin_unlock_irqrestore(&access_lock, flags);
        return 0;
    }
    if (action == ZEROOS_SESSION_ACTION_LOCK)
        result = zeroos_session_lock(&session_table, slot);
    else if (action == ZEROOS_SESSION_ACTION_UNLOCK)
        result = zeroos_session_unlock(&session_table, slot);
    else
        result = zeroos_session_logout(&session_table, slot);
    spin_unlock_irqrestore(&access_lock, flags);
    /* Revocation takes the IPC/shmem locks, so it runs outside access_lock. */
    if (result == ZEROOS_ACCESS_OK &&
        (action == ZEROOS_SESSION_ACTION_LOGOUT ||
         action == ZEROOS_SESSION_ACTION_LOCK))
        (void)access_revoke_process_caps(owner);
    if (result == ZEROOS_ACCESS_EPERM)
        return -ZEROOS_EPERM;
    if (result != ZEROOS_ACCESS_OK)
        return -ZEROOS_EBADF;
    return 0;
}

int access_session_info(struct process *owner,
                        struct zeroos_session_info *info_out) {
    uint32_t slot = 0;
    uint64_t flags;

    if (!owner || !info_out)
        return -ZEROOS_EINVAL;
    memset(info_out, 0, sizeof(*info_out));
    flags = spin_lock_irqsave(&access_lock);
    if (!access_process_is_bound(owner)) {
        info_out->bound = 0;
        info_out->state = ZEROOS_SESSION_FREE;
        spin_unlock_irqrestore(&access_lock, flags);
        return 0;
    }
    slot = (uint32_t)owner->session_slot;
    if (slot >= ZEROOS_ACCESS_MAX_SESSIONS ||
        session_table.sessions[slot].generation != owner->session_generation) {
        spin_unlock_irqrestore(&access_lock, flags);
        return -ZEROOS_EBADF;
    }
    {
        const struct zeroos_session *session = &session_table.sessions[slot];
        info_out->bound = 1;
        info_out->state = session->state;
        info_out->uid = session->uid;
        info_out->gid = session->gid;
        info_out->capabilities = zeroos_session_effective_caps(&session_table,
                                                               slot);
        info_out->granted = session->capabilities;
        info_out->handle = ((uint64_t)session->generation << 8) |
                           ((uint64_t)slot + 1ULL);
    }
    spin_unlock_irqrestore(&access_lock, flags);
    return 0;
}

void access_process_release(struct process *owner) {
    uint32_t slot;
    uint64_t flags;
    if (!owner)
        return;
    flags = spin_lock_irqsave(&access_lock);
    if (owner->session_owner && owner->session_slot >= 0 &&
        (uint32_t)owner->session_slot < ZEROOS_ACCESS_MAX_SESSIONS) {
        slot = (uint32_t)owner->session_slot;
        if (session_table.sessions[slot].generation ==
                owner->session_generation &&
            session_table.sessions[slot].state != ZEROOS_SESSION_FREE)
            (void)zeroos_session_revoke(&session_table, slot,
                                        ZEROOS_SESSION_CAP_ALL);
        if (session_table.sessions[slot].generation ==
                owner->session_generation &&
            session_table.sessions[slot].state != ZEROOS_SESSION_LOGGED_OUT)
            (void)zeroos_session_logout(&session_table, slot);
    }
    owner->session_slot = -1;
    owner->session_generation = 0;
    owner->session_owner = 0;
    spin_unlock_irqrestore(&access_lock, flags);
}

int access_process_is_bound(const struct process *process) {
    return process && process->session_slot >= 0;
}

int access_session_cap(const struct process *process, uint64_t capability) {
    uint32_t slot;
    uint64_t flags;
    int allowed;

    if (!process)
        return -ZEROOS_EPERM;
    if (process->session_slot < 0)
        return 0;                       /* kernel/boot identity: unrestricted */
    flags = spin_lock_irqsave(&access_lock);
    slot = (uint32_t)process->session_slot;
    if (slot >= ZEROOS_ACCESS_MAX_SESSIONS ||
        session_table.sessions[slot].generation != process->session_generation ||
        session_table.sessions[slot].state == ZEROOS_SESSION_FREE) {
        spin_unlock_irqrestore(&access_lock, flags);
        return -ZEROOS_EPERM;
    }
    allowed = (zeroos_session_effective_caps(&session_table, slot) &
               capability) == capability;
    spin_unlock_irqrestore(&access_lock, flags);
    if (!allowed)
        ++access_denied_caps_denied;
    return allowed ? 0 : -ZEROOS_EPERM;
}

int access_check_ipc_grant(const struct process *owner,
                           const struct process *target) {
    if (!owner || !target)
        return -ZEROOS_EINVAL;
    if (owner->uid == target->uid)
        return 0;
    ++access_denied_grants;
    return -ZEROOS_EPERM;
}

int access_check_manage(const struct process *actor,
                        const struct process *target) {
    if (!actor || !target)
        return -ZEROOS_EINVAL;
    if (actor->uid == 0 || actor->uid == target->uid)
        return 0;
    return -ZEROOS_EPERM;
}

uint32_t access_denied_count(void) {
    return access_denied_grants + access_denied_caps_denied;
}

/* ------------------------------------------------------------------ */
/* Shutdown orchestration                                              */

static struct zeroos_shutdown_state shutdown_state;
static uint8_t shutdown_begin_called;

int access_shutdown_run(int (*phase_fn)(uint32_t phase, void *context),
                        void *context, uint32_t max_attempts) {
    uint32_t phase;
    int outcome;
    int result;

    if (!phase_fn)
        return -ZEROOS_EINVAL;
    if (!shutdown_begin_called) {
        zeroos_shutdown_init(&shutdown_state);
        shutdown_begin_called = 1;
    }
    if (max_attempts == 0)
        max_attempts = 1;
    for (;;) {
        phase = zeroos_shutdown_next_phase(&shutdown_state);
        if (phase >= ZEROOS_SHUTDOWN_PHASE_COUNT)
            return 0;
        outcome = phase_fn(phase, context);
        result = zeroos_shutdown_step(&shutdown_state, outcome,
                                      max_attempts);
        if (result == ZEROOS_SHUTDOWN_STEP_FAIL) {
            /* Escalated: the phase is recorded as complete without its
             * blocking step so the remaining mandatory phases still run. */
            (void)zeroos_shutdown_step(&shutdown_state,
                                       ZEROOS_SHUTDOWN_STEP_OK, max_attempts);
        }
        /* STEP_AGAIN leaves the phase current, so the loop retries it with
         * the remaining attempt budget. */
    }
}

uint32_t access_shutdown_phase_attempts(void) {
    return shutdown_state.attempts;
}

uint32_t access_shutdown_escalations(void) {
    return shutdown_state.escalations;
}

const struct zeroos_shutdown_state *access_shutdown_state(void) {
    return &shutdown_state;
}

/* Kernel-side policy self-test: identity inheritance, session binding and
 * gating, and the shutdown ordering loop with a synthetic phase function. */
static int access_shutdown_probe(uint32_t phase, void *context) {
    uint32_t *seen = (uint32_t *)context;
    /* CANCEL_TIMERS is "busy" once (exercises the retry path), DRAIN fails
     * once (exercises escalation, while every later phase still runs). */
    if (phase == ZEROOS_SHUTDOWN_CANCEL_TIMERS && seen[phase] == 0) {
        ++seen[phase];
        return ZEROOS_SHUTDOWN_STEP_AGAIN;
    }
    if (phase == ZEROOS_SHUTDOWN_DRAIN_WORKERS && seen[phase] == 0) {
        ++seen[phase];
        return ZEROOS_SHUTDOWN_STEP_FAIL;
    }
    ++seen[phase];
    return ZEROOS_SHUTDOWN_STEP_OK;
}

int access_shutdown_self_test(void) {
    uint32_t seen[ZEROOS_SHUTDOWN_PHASE_COUNT];
    uint32_t i;

    for (i = 0; i < ZEROOS_SHUTDOWN_PHASE_COUNT; ++i)
        seen[i] = 0;
    shutdown_begin_called = 0;
    if (access_shutdown_run(access_shutdown_probe, seen, 3) != 0)
        return -1;
    for (i = 0; i < ZEROOS_SHUTDOWN_PHASE_COUNT; ++i) {
        if (seen[i] == 0)
            return -1;
        if (i == ZEROOS_SHUTDOWN_CANCEL_TIMERS) {
            if (seen[i] != 2)
                return -1;
        } else if (seen[i] != 1) {
            return -1;
        }
    }
    if (access_shutdown_escalations() != 1)
        return -1;
    if (!zeroos_shutdown_complete(&shutdown_state))
        return -1;
    /* The state machine refuses further steps once complete. */
    if (zeroos_shutdown_step(&shutdown_state, ZEROOS_SHUTDOWN_STEP_OK, 3) !=
        ZEROOS_ACCESS_EINVAL)
        return -1;
    /* Reset for the real shutdown later in the boot. */
    shutdown_begin_called = 0;
    zeroos_shutdown_init(&shutdown_state);
    return 0;
}

/* Revoke every delegated handle (IPC and shared memory) a process holds, so
 * the capabilities are unusable but the process stays alive: a logout tears
 * down exactly what the user was granted. Returns the number of entries
 * revoked, or -1 on a bad argument. */
int access_revoke_process_caps(struct process *owner) {
    int revoked;
    if (!owner)
        return -1;
    revoked = ipc_process_revoke(owner);
    if (revoked < 0)
        return -1;
    if (shmem_process_revoke_handles(owner) < 0)
        return -1;
    return revoked;
}

int access_kernel_policy_self_test(void) {
    /* Synthetic processes (BSS, never on the 16 KiB bootstrap stack): prove
     * the cross-identity grant policy, session binding, capability gating,
     * lock/unlock/logout and release-on-teardown against the live kernel
     * layer. No real process state or IPC table is touched: the revoke
     * helpers scan for the synthetic owner pointer and find nothing. */
    static struct process actor;
    static struct process peer;
    static struct process other;
    static struct process desk_a;
    static struct process desk_b;
    static struct process desk_peer;
    static struct zeroos_session_info info;
    uint64_t handle = 0;
    uint64_t other_handle = 0;
    uint64_t desk_a_handle = 0;
    uint64_t desk_b_handle = 0;

    if (!access_session_initialized)
        return -1;
    memset(&actor, 0, sizeof(actor));
    memset(&peer, 0, sizeof(peer));
    memset(&other, 0, sizeof(other));
    memset(&desk_a, 0, sizeof(desk_a));
    memset(&desk_b, 0, sizeof(desk_b));
    memset(&desk_peer, 0, sizeof(desk_peer));
    actor.session_slot = -1;
    peer.session_slot = -1;
    other.session_slot = -1;
    desk_a.session_slot = -1;
    desk_b.session_slot = -1;
    desk_peer.session_slot = -1;
    other.uid = 1000;
    other.gid = 1000;

    /* Cross-identity grant policy: same-uid allowed, cross-uid refused,
     * root may manage anyone, a user may manage only itself. */
    if (access_check_ipc_grant(&actor, &peer) != 0)
        return -1;
    if (access_check_ipc_grant(&actor, &other) != -ZEROOS_EPERM)
        return -1;
    if (access_check_ipc_grant(0, &peer) != -ZEROOS_EINVAL)
        return -1;
    if (access_check_manage(&actor, &other) != 0)
        return -1;
    if (access_check_manage(&other, &actor) != -ZEROOS_EPERM)
        return -1;
    if (access_check_manage(&other, &other) != 0)
        return -1;

    /* Unbound processes are unrestricted. */
    if (access_process_is_bound(&actor) ||
        access_session_cap(&actor, ZEROOS_SESSION_CAP_ALL) != 0)
        return -1;
    if (access_session_cap(0, ZEROOS_SESSION_CAP_ALL) != -ZEROOS_EPERM)
        return -1;

    /* A session binds the process and gates its capabilities. */
    if (access_session_open(&actor, "root", 4, 0, 0,
                            ZEROOS_SESSION_CAP_FILES, &handle) != 0 ||
        !access_process_is_bound(&actor) || handle == 0)
        return -1;
    if (access_session_cap(&actor, ZEROOS_SESSION_CAP_FILES) != 0)
        return -1;
    if (access_session_cap(&actor, ZEROOS_SESSION_CAP_NET) != -ZEROOS_EPERM)
        return -1;
    /* A second session for the same process is refused. */
    if (access_session_open(&actor, "root", 4, 0, 0,
                            ZEROOS_SESSION_CAP_ALL, &handle) != -ZEROOS_EBUSY)
        return -1;
    /* Info reflects the binding; an unbound process reports bound=0. */
    if (access_session_info(&actor, &info) != 0 || info.bound != 1 ||
        info.state != ZEROOS_SESSION_STATE_ACTIVE ||
        info.capabilities != ZEROOS_SESSION_CAP_FILES || info.handle != handle)
        return -1;
    if (access_session_info(&peer, &info) != 0 || info.bound != 0 ||
        info.state != ZEROOS_SESSION_STATE_FREE)
        return -1;
    if (access_session_info(0, &info) != -ZEROOS_EINVAL)
        return -1;

    /* A non-root process may only open a session for its own identity. */
    if (access_session_open(&other, "user", 4, 0, 0,
                            ZEROOS_SESSION_CAP_ALL, &handle) != -ZEROOS_EPERM)
        return -1;
    if (access_session_open(&other, "user", 4, 1000, 1000,
                            ZEROOS_SESSION_CAP_FILES, &other_handle) != 0 ||
        other_handle == 0 || other_handle == handle)
        return -1;

    /* Bad inputs are refused. */
    if (access_session_open(&peer, "x", 0, 0, 0, 0, &handle) != -ZEROOS_EINVAL)
        return -1;
    if (access_session_open(&peer, "x", 1, 0, 0, 0xffffULL, &handle) !=
        -ZEROOS_EINVAL)
        return -1;
    if (access_session_open(&peer, "x", 1, 0, 0, 0, 0) != -ZEROOS_EINVAL)
        return -1;

    /* Lock: every capability class is denied, even granted ones. */
    if (access_session_ctl(&actor, handle, ZEROOS_SESSION_ACTION_LOCK) != 0)
        return -1;
    if (access_session_cap(&actor, ZEROOS_SESSION_CAP_FILES) != -ZEROOS_EPERM)
        return -1;
    if (access_session_ctl(&actor, handle, ZEROOS_SESSION_ACTION_UNLOCK) != 0)
        return -1;
    if (access_session_cap(&actor, ZEROOS_SESSION_CAP_FILES) != 0)
        return -1;

    /* Logout: capabilities are permanently zero. */
    if (access_session_ctl(&actor, handle, ZEROOS_SESSION_ACTION_LOGOUT) != 0)
        return -1;
    if (access_session_cap(&actor, ZEROOS_SESSION_CAP_FILES) != -ZEROOS_EPERM)
        return -1;
    if (access_session_ctl(&actor, handle, ZEROOS_SESSION_ACTION_UNLOCK) !=
        -ZEROOS_EPERM)
        return -1;
    /* A forged/stale handle is rejected. */
    if (access_session_ctl(&actor, handle + 256ULL,
                           ZEROOS_SESSION_ACTION_LOCK) != -ZEROOS_EBADF)
        return -1;
    if (access_session_ctl(&actor, handle, 99) != -ZEROOS_EINVAL)
        return -1;

    /* A child that shares the session binding is gated by it but cannot
     * control it: only the opener may lock/logout/revoke. */
    peer.session_slot = actor.session_slot;
    peer.session_generation = actor.session_generation;
    peer.session_owner = 0;
    if (access_process_is_bound(&peer) != 1)
        return -1;
    if (access_session_cap(&peer, ZEROOS_SESSION_CAP_FILES) != -ZEROOS_EPERM)
        return -1;
    if (access_session_ctl(&peer, handle, ZEROOS_SESSION_ACTION_LOCK) !=
            -ZEROOS_EPERM ||
        access_session_ctl(&peer, handle, ZEROOS_SESSION_ACTION_DETACH) !=
            -ZEROOS_EPERM)
        return -1;
    /* A child teardown releases only its own binding, not the session: the
     * owner stays bound and the session is still LOGGED_OUT. */
    access_process_release(&peer);
    if (access_process_is_bound(&peer) ||
        !access_process_is_bound(&actor))
        return -1;
    if (access_session_ctl(&actor, handle, ZEROOS_SESSION_ACTION_LOCK) !=
        -ZEROOS_EPERM)
        return -1;

    /* Fast user switching: two concurrent DISPLAY sessions, one console
     * owner at a time, switched by the owning process without re-auth. */
    if (access_session_open(&desk_a, "alice", 5, 0, 0,
                            ZEROOS_SESSION_CAP_FILES |
                            ZEROOS_SESSION_CAP_DISPLAY, &desk_a_handle) != 0 ||
        desk_a_handle == 0)
        return -1;
    if (access_session_cap(&desk_a, ZEROOS_SESSION_CAP_DISPLAY) != 0)
        return -1;
    /* The second user logs in while the first owns the console: live in the
     * table, but on no console and with zero effective capabilities. */
    if (access_session_open(&desk_b, "bob", 3, 0, 0,
                            ZEROOS_SESSION_CAP_FILES |
                            ZEROOS_SESSION_CAP_DISPLAY, &desk_b_handle) != 0 ||
        desk_b_handle == 0 || desk_b_handle == desk_a_handle)
        return -1;
    if (access_session_info(&desk_b, &info) != 0 ||
        info.bound != 1 || info.state != ZEROOS_SESSION_STATE_LOCKED ||
        info.capabilities != 0)
        return -1;
    if (access_session_cap(&desk_b, ZEROOS_SESSION_CAP_DISPLAY) != -ZEROOS_EPERM)
        return -1;
    /* A locked display session cannot unlock itself onto the console. */
    if (access_session_ctl(&desk_b, desk_b_handle,
                           ZEROOS_SESSION_ACTION_UNLOCK) != -ZEROOS_EPERM)
        return -1;
    /* A child that inherited the binding is gated but cannot switch. */
    desk_peer.session_slot = desk_b.session_slot;
    desk_peer.session_generation = desk_b.session_generation;
    desk_peer.session_owner = 0;
    if (access_session_ctl(&desk_peer, desk_b_handle,
                           ZEROOS_SESSION_ACTION_SWITCH) != -ZEROOS_EPERM)
        return -1;
    /* Bob switches the console to himself: alice stays live and keeps her
     * identity but is locked with zero capabilities. */
    if (access_session_ctl(&desk_b, desk_b_handle,
                           ZEROOS_SESSION_ACTION_SWITCH) != 0)
        return -1;
    if (access_session_info(&desk_b, &info) != 0 ||
        info.state != ZEROOS_SESSION_STATE_ACTIVE ||
        info.capabilities != (ZEROOS_SESSION_CAP_FILES |
                              ZEROOS_SESSION_CAP_DISPLAY))
        return -1;
    if (access_session_info(&desk_a, &info) != 0 ||
        info.state != ZEROOS_SESSION_STATE_LOCKED || info.capabilities != 0 ||
        info.uid != 0)
        return -1;
    if (access_session_cap(&desk_a, ZEROOS_SESSION_CAP_FILES) != -ZEROOS_EPERM)
        return -1;
    /* Switching back is the same call from alice's process. */
    if (access_session_ctl(&desk_a, desk_a_handle,
                           ZEROOS_SESSION_ACTION_SWITCH) != 0)
        return -1;
    if (access_session_info(&desk_a, &info) != 0 ||
        info.state != ZEROOS_SESSION_STATE_ACTIVE)
        return -1;
    if (access_session_info(&desk_b, &info) != 0 ||
        info.state != ZEROOS_SESSION_STATE_LOCKED)
        return -1;
    /* A forged handle and a bad action stay refused. */
    if (access_session_ctl(&desk_a, desk_a_handle + 256ULL,
                           ZEROOS_SESSION_ACTION_SWITCH) != -ZEROOS_EBADF)
        return -1;
    /* Switching away from the console, then logging out, releases it. */
    if (access_session_ctl(&desk_b, 0, ZEROOS_SESSION_ACTION_SWITCH) !=
        -ZEROOS_EBADF)
        return -1;
    if (access_session_ctl(&desk_a, desk_a_handle,
                           ZEROOS_SESSION_ACTION_LOGOUT) != 0)
        return -1;
    /* After the console owner logs out, the locked display session may take
     * the console through the switch action (no re-authentication). */
    if (access_session_ctl(&desk_b, desk_b_handle,
                           ZEROOS_SESSION_ACTION_SWITCH) != 0)
        return -1;
    if (access_session_info(&desk_b, &info) != 0 ||
        info.state != ZEROOS_SESSION_STATE_ACTIVE)
        return -1;
    /* A session that did not request DISPLAY is refused as a switch target;
     * `other` holds a FILES-only session and is refused from its own owner. */
    if (access_session_ctl(&other, other_handle,
                           ZEROOS_SESSION_ACTION_SWITCH) != -ZEROOS_EINVAL)
        return -1;
    if (access_session_info(&desk_b, &info) != 0 ||
        info.state != ZEROOS_SESSION_STATE_ACTIVE)
        return -1;        /* a refused switch leaves the console owner intact */
    access_process_release(&desk_peer);
    access_process_release(&desk_a);
    access_process_release(&desk_b);

    /* Release on teardown clears the binding and frees the slot for reuse. */
    access_process_release(&actor);
    if (access_process_is_bound(&actor))
        return -1;
    if (access_session_info(&actor, &info) != 0 || info.bound != 0)
        return -1;
    access_process_release(&other);
    access_process_release(0);
    /* Release revokes and logs the session out: no slot is left ACTIVE or
     * LOCKED, and every slot carries zero capabilities. */
    for (uint32_t i = 0; i < ZEROOS_ACCESS_MAX_SESSIONS; ++i) {
        const struct zeroos_session *session = &session_table.sessions[i];
        if (session->state == ZEROOS_SESSION_ACTIVE ||
            session->state == ZEROOS_SESSION_LOCKED)
            return -1;
        if (session->capabilities != 0)
            return -1;
    }
    return 0;
}

int access_system_init(void) {
    spinlock_init_rank(&access_lock,LOCK_RANK_ACCESS);
    access_initialized = 0;
    access_session_initialized = 0;
    access_denied_grants = 0;
    access_denied_caps_denied = 0;
    shutdown_begin_called = 0;
    zeroos_shutdown_init(&shutdown_state);
    zeroos_session_table_init(&session_table);
    access_session_initialized = 1;
    if (zeroos_access_core_self_test() != 0)
        return -1;
    if (access_shutdown_self_test() != 0)
        return -1;
    if (access_kernel_policy_self_test() != 0)
        return -1;
    /* Self-test denials are intentional; do not count them as runtime
     * policy denials. */
    access_denied_grants = 0;
    access_denied_caps_denied = 0;
    access_initialized = 1;
    return 0;
}

int access_self_test(void) {
    return zeroos_access_core_self_test();
}

int access_debug_validate(void) {
    if (!access_initialized)
        return -1;
    if (zeroos_access_core_self_test() != 0)
        return -1;
    return access_kernel_policy_self_test();
}
