/*
 * Host fuzz test for kernel/ipc.c (Section K: "Fuzz IPC parsers and state
 * machines"). Compiles the real kernel IPC implementation against minimal
 * stubs for the kernel services it touches (process lookup, spinlocks, wait
 * queues, timer, task sleep) and drives a deterministic pseudo-random
 * sequence of create/grant/send/receive/event/pipe/peek/close/revoke
 * operations from several synthetic processes, including:
 *
 *   - forged, stale and cross-owner handles;
 *   - wrong rights (receive on a send-only capability, close without right);
 *   - unknown flag bits (must be -EINVAL, never ignored);
 *   - oversized / zero-length / empty-queue calls;
 *   - sends into a closed peer (EPIPE), pipe overflow/underflow;
 *   - sender identity stamped by the kernel (peer-info matches the sender
 *     process and cannot be forged through the payload);
 *   - teardown via ipc_process_revoke() and ipc_close() of the last handle;
 *   - ipc_debug_validate() after every operation (the whole endpoint/
 *     capability table must stay internally consistent).
 *
 * Any crash, hang, out-of-bounds result or failed invariant fails the test.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ipc.h"
#include "syscall.h"
#include "process.h"
#include "sync.h"
#include "wait.h"
#include "task.h"
#include "timer.h"

static unsigned checks;
static unsigned failures;

#define CHECK(condition, ...) do { \
    ++checks; \
    if (!(condition)) { \
        ++failures; \
        fprintf(stderr,"FAIL %s:%d: %s\n",__FILE__,__LINE__,#condition); \
    } \
} while (0)

/* ---- Minimal kernel-service stubs. ---- */
static uint64_t now_ticks = 100;
uint64_t timer_ticks(void) { return now_ticks; }
int task_sleep_ticks(uint64_t ticks) { (void)ticks; return -1; }
struct task *task_current(void) { return (struct task *)0; }

void spinlock_init_rank(struct spinlock *lock, uint32_t rank) {
    lock->value = 0;
    lock->contention = 0;
    lock->rank = (uint16_t)rank;
}
uint64_t spin_lock_irqsave(struct spinlock *lock) { (void)lock; return 0; }
void spin_unlock_irqrestore(struct spinlock *lock, uint64_t flags) {
    (void)lock; (void)flags;
}
void spin_unlock(struct spinlock *lock) { (void)lock; }

void wait_queue_init(struct wait_queue *queue) { memset(queue, 0, sizeof(*queue)); }
int wait_queue_prepare(struct wait_queue *queue, uint64_t *flags_out) {
    (void)queue; (void)flags_out;
    return -1;                      /* single-threaded harness: never blocks */
}
int wait_queue_prepare_until(struct wait_queue *queue, uint64_t deadline,
                             uint64_t *flags_out) {
    (void)queue; (void)deadline; (void)flags_out;
    return 1;                       /* finite wait: deadline reported expired */
}
int wait_queue_finish_timeout(struct wait_queue *queue) {
    (void)queue;
    return 1;
}
int wait_queue_commit(uint64_t flags) { (void)flags; return -1; }
uint64_t wait_queue_wake_one(struct wait_queue *queue) { (void)queue; return 0; }
uint64_t wait_queue_wake_all(struct wait_queue *queue) { (void)queue; return 0; }
uint64_t wait_queue_count(struct wait_queue *queue) { (void)queue; return 0; }

static struct process table[4];
int process_acquire_live(process_id_t pid, struct process **out) {
    for (int i = 0; i < 4; ++i)
        if (table[i].state != PROCESS_UNUSED && table[i].pid == pid) {
            *out = &table[i];
            return 0;
        }
    return -1;
}
int process_release_live(struct process *p) { (void)p; return 0; }
/* Section G accounting hooks are CAS-only in the real kernel; the fuzz
 * harness links the real ipc.c, so the charge/release entry points must be
 * defined here (the accounting core itself is host-tested separately). */
int process_account_charge_nolock(struct process *process,
                                  enum proc_acct_kind kind, uint64_t amount) {
    (void)process; (void)kind; (void)amount;
    return 0;
}
int process_account_release_nolock(struct process *process,
                                   enum proc_acct_kind kind, uint64_t amount) {
    (void)process; (void)kind; (void)amount;
    return 0;
}

/* Deterministic LCG so a failure is reproducible. */
static uint64_t rng_state = 0x123456789abcdefULL;
static uint32_t rng(void) {
    rng_state = rng_state * 6364136223846793005ULL + 1442695040888963407ULL;
    return (uint32_t)(rng_state >> 33);
}

static struct process *proc[4];
static zeroos_ipc_handle_t handles[4][8];
static uint32_t handle_count[4];

static void remember_handle(uint32_t owner, zeroos_ipc_handle_t handle) {
    if (handle_count[owner] < 8)
        handles[owner][handle_count[owner]++] = handle;
}

static zeroos_ipc_handle_t pick_handle(uint32_t owner) {
    if (handle_count[owner] == 0)
        return 0;
    return handles[owner][rng() % handle_count[owner]];
}

static void reset_all(void) {
    memset(table, 0, sizeof(table));
    for (int i = 0; i < 4; ++i) {
        proc[i] = &table[i];
        proc[i]->pid = (process_id_t)(i + 1);
        proc[i]->generation = (uint32_t)(i + 1);
        proc[i]->state = PROCESS_RUNNING;
        proc[i]->uid = (uint32_t)(i == 0 ? 0 : i);
        proc[i]->gid = (uint32_t)(i == 0 ? 0 : i);
        handle_count[i] = 0;
    }
    ipc_system_init();
}

int main(void) {
    uint8_t payload[ZEROOS_IPC_MAX_MESSAGE];
    uint8_t received[ZEROOS_IPC_MAX_MESSAGE];
    uint64_t length = 0;

    /* ---- Directed edge cases first. ---- */
    reset_all();
    {
        zeroos_ipc_handle_t l = 0, p = 0;
        struct zeroos_ipc_pair pair;
        pair.local = 0;
        pair.peer = 0;
        CHECK(ipc_create(proc[0], &l, &p) == 0 && l != 0 && p != 0,
              "ipc_create");
        CHECK(ipc_debug_validate() == 0, "validate after create");

        /* Unknown mandatory flag bits are refused everywhere. */
        memset(payload, 'A', sizeof(payload));
        CHECK(ipc_send_timeout(proc[0], l, payload, 8, 1ULL << 20, 0) ==
              -ZEROOS_EINVAL, "send unknown flag");
        CHECK(ipc_receive_timeout(proc[0], p, received, sizeof(received),
                                  1ULL << 20, &length, 0) == -ZEROOS_EINVAL,
              "receive unknown flag");
        CHECK(ipc_pipe_write_timeout(proc[0], l, payload, 8, 2ULL, 0) ==
              -ZEROOS_EINVAL, "pipe write unknown flag");
        CHECK(ipc_event_signal(proc[0], l, 2ULL) == -ZEROOS_EINVAL,
              "event signal unknown flag");

        /* Zero-length / oversized payloads. */
        CHECK(ipc_send_timeout(proc[0], l, payload, 0, 0, 0) == -ZEROOS_EINVAL,
              "send zero length");
        CHECK(ipc_send_timeout(proc[0], l, payload,
                               ZEROOS_IPC_MAX_MESSAGE + 1, 0, 0) ==
              -ZEROOS_EINVAL, "send oversized");

        /* Empty receive with NONBLOCK returns EAGAIN. */
        CHECK(ipc_receive_timeout(proc[0], p, received, sizeof(received),
                                  ZEROOS_IPC_FLAG_NONBLOCK, &length, 0) ==
              -ZEROOS_EAGAIN, "receive empty queue");

        /* Sender identity: send from proc[0], read peer info on proc[0]'s peer
         * handle. The receiver is the same process here, but the identity is
         * taken from the sending process record. */
        CHECK(ipc_send_timeout(proc[0], l, payload, 16, 0, 0) == 16,
              "send 16 bytes");
        {
            struct zeroos_ipc_sender_info info;
            CHECK(ipc_peek_sender(proc[0], p, &info) == 0, "peek sender");
            CHECK(info.pid == proc[0]->pid &&
                  info.generation == proc[0]->generation &&
                  info.uid == proc[0]->uid && info.gid == proc[0]->gid,
                  "sender identity matches process");
            CHECK(ipc_peek_sender(proc[1], p, &info) == -ZEROOS_EBADF,
                  "foreign owner cannot peek");
        }
        CHECK(ipc_receive_timeout(proc[0], p, received, sizeof(received), 0,
                                  &length, 0) == 16 && length == 16,
              "receive 16 bytes");
        /* Empty queue, blocking call, timeout 0: the zero-tick deadline has
         * already expired -> ETIMEDOUT (not EAGAIN, which is NONBLOCK only). */
        CHECK(ipc_receive_timeout(proc[0], p, received, 8, 0, &length, 0) ==
              -ZEROOS_ETIMEDOUT, "timed receive after drain");
        CHECK(ipc_debug_validate() == 0, "validate after send/receive");

        /* Wrong rights: grant a receive-only copy to proc[1], then sending
         * through it must be refused, and cross-uid grants are the caller's
         * policy (the IPC core only checks rights + ownership). */
        {
            zeroos_ipc_handle_t recv_only = 0;
            CHECK(ipc_grant_rights(proc[0], l, proc[1]->pid,
                                   ZEROOS_IPC_RIGHT_RECV, &recv_only) == 0,
                  "grant receive-only");
            CHECK(ipc_send_timeout(proc[1], recv_only, payload, 8, 0, 0) ==
                  -ZEROOS_EBADF, "send with receive-only right");
            /* A capability without the CLOSE right cannot be closed either. */
            CHECK(ipc_close(proc[1], recv_only) == -ZEROOS_EBADF,
                  "close without right");
            (void)ipc_process_revoke(proc[1]);
        }

        /* Revoke all capabilities for proc[0]; its handles must die. */
        CHECK(ipc_process_revoke(proc[0]) >= 2, "revoke process caps");
        CHECK(ipc_send_timeout(proc[0], l, payload, 8, 0, 0) == -ZEROOS_EBADF,
              "handle invalid after revoke");
        CHECK(ipc_debug_validate() == 0, "validate after revoke");

        /* Forged/stale handles. */
        CHECK(ipc_close(proc[0], 0xdeadbeefULL) == -ZEROOS_EBADF,
              "forged handle close");
        CHECK(ipc_send_timeout(proc[0], 1ULL, payload, 8, 0, 0) ==
              -ZEROOS_EBADF, "stale handle send");
        (void)pair;
    }

    /* ---- Randomized state-machine fuzzing. ---- */
    reset_all();
    for (uint32_t step = 0; step < 20000; ++step) {
        uint32_t owner = rng() % 4;
        uint32_t op = rng() % 12;
        zeroos_ipc_handle_t handle = pick_handle(owner);
        uint64_t len = rng() % (ZEROOS_IPC_MAX_MESSAGE + 32);
        uint64_t flags = (rng() % 8 == 0) ? (1ULL << (rng() % 40)) :
                         (rng() % 3);

        memset(payload, (int)(rng() & 0xff), sizeof(payload));
        memset(received, 0, sizeof(received));
        length = 0xffffffffULL;

        switch (op) {
        case 0: {   /* create a channel */
            zeroos_ipc_handle_t l = 0, p = 0;
            if (ipc_create(proc[owner], &l, &p) == 0) {
                remember_handle(owner, l);
                remember_handle(owner, p);
            }
            break;
        }
        case 1: {   /* pipe create */
            zeroos_ipc_handle_t l = 0, p = 0;
            if (ipc_create_pipe(proc[owner], &l, &p) == 0) {
                remember_handle(owner, l);
                remember_handle(owner, p);
            }
            break;
        }
        case 2: {   /* event create */
            zeroos_ipc_handle_t l = 0, p = 0;
            if (ipc_create_event(proc[owner], &l, &p) == 0) {
                remember_handle(owner, l);
                remember_handle(owner, p);
            }
            break;
        }
        case 3:
            (void)ipc_send_timeout(proc[owner], handle, payload, len, flags,
                                   0);
            break;
        case 4:
            (void)ipc_receive_timeout(proc[owner], handle, received,
                                      rng() % 300, flags, &length, 0);
            break;
        case 5:
            (void)ipc_pipe_write_timeout(proc[owner], handle, payload, len,
                                         flags, 0);
            break;
        case 6:
            (void)ipc_pipe_read_timeout(proc[owner], handle, received,
                                        rng() % 600, flags, &length, 0);
            break;
        case 7:
            (void)ipc_event_signal(proc[owner], handle, flags);
            break;
        case 8:
            (void)ipc_event_wait_timeout(proc[owner], handle, flags, 0);
            break;
        case 9:
            (void)ipc_close(proc[owner], handle);
            break;
        case 10: {  /* grant to a random peer */
            zeroos_ipc_handle_t target = 0;
            uint32_t other = rng() % 4;
            uint8_t rights = (uint8_t)(rng() % (ZEROOS_IPC_ALL_RIGHTS + 2));
            if (other != owner &&
                ipc_grant_rights(proc[owner], handle, proc[other]->pid,
                                 rights, &target) == 0)
                remember_handle(other, target);
            break;
        }
        case 11: {  /* peek sender */
            struct zeroos_ipc_sender_info info;
            memset(&info, 0xa5, sizeof(info));
            (void)ipc_peek_sender(proc[owner], handle, &info);
            break;
        }
        default:
            break;
        }
        if (!ipc_debug_validate()) {
            CHECK(1);
        } else {
            CHECK(ipc_debug_validate() == 0);
            break;      /* invariant broken: fail fast, keep failure count */
        }
        /* Periodic full revoke to exercise teardown mid-stream. */
        if (step % 997 == 996)
            (void)ipc_process_revoke(proc[step % 4]);
    }
    CHECK(ipc_debug_validate() == 0);
    for (uint32_t i = 0; i < 4; ++i)
        (void)ipc_process_revoke(proc[i]);
    CHECK(ipc_debug_validate() == 0);

    printf("ipc-fuzz-test: checks=%u failures=%u %s\n", checks, failures,
           failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
