#include "ipc.h"
#include "process.h"
#include "syscall.h"
#include "sync.h"
#include "wait.h"
#include "task.h"
#include "timer.h"

#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#define HOST_CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr,"ipc-pipe-host-test:%d: %s\n",__LINE__,#condition); \
        return -1; \
    } \
} while (0)

static struct process owner_process;
static struct process target_process;
static struct process *known_processes[2];

static void host_spin_lock(struct spinlock *lock) {
    while (__atomic_exchange_n(&lock->value,1U,__ATOMIC_ACQUIRE)!=0)
        sched_yield();
}

void spinlock_init(struct spinlock *lock) {
    __atomic_store_n(&lock->value,0U,__ATOMIC_RELAXED);
    __atomic_store_n(&lock->contention,0ULL,__ATOMIC_RELAXED);
}

void spinlock_init_rank(struct spinlock *lock, uint32_t rank) {
    spinlock_init(lock);
    lock->rank=(uint16_t)rank;
}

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

void spin_lock(struct spinlock *lock) {
    host_spin_lock(lock);
}

uint64_t spin_lock_irqsave(struct spinlock *lock) {
    host_spin_lock(lock);
    return 0;
}

void spin_unlock(struct spinlock *lock) {
    __atomic_store_n(&lock->value,0U,__ATOMIC_RELEASE);
}

void spin_unlock_irqrestore(struct spinlock *lock, uint64_t flags) {
    (void)flags;
    spin_unlock(lock);
}

void wait_queue_init(struct wait_queue *queue) {
    spinlock_init(&queue->lock);
    queue->head=0;
    queue->tail=0;
}

int wait_queue_prepare(struct wait_queue *queue, uint64_t *flags_out) {
    (void)queue;
    (void)flags_out;
    return -1;
}

int wait_queue_prepare_until(struct wait_queue *queue, uint64_t deadline,
                             uint64_t *flags_out) {
    (void)queue;
    (void)deadline;
    (void)flags_out;
    /* This host test does not schedule kernel tasks. Model the finite-wait
     * deadline winner; nonblocking and ready pipe operations use production
     * ipc.c without entering this stub. */
    return 1;
}

int wait_queue_finish_timeout(struct wait_queue *queue) {
    (void)queue;
    return 1;
}

int wait_queue_commit(uint64_t flags) {
    (void)flags;
    return -1;
}

uint64_t wait_queue_wake_one(struct wait_queue *queue) {
    (void)queue;
    return 0;
}

uint64_t wait_queue_wake_all(struct wait_queue *queue) {
    (void)queue;
    return 0;
}

uint64_t wait_queue_count(struct wait_queue *queue) {
    (void)queue;
    return 0;
}

uint64_t timer_ticks(void) {
    return 100;
}

int process_acquire_live(process_id_t pid, struct process **process_out) {
    if (!process_out)
        return -1;
    for (uint32_t i=0; i<2; ++i) {
        if (known_processes[i] && known_processes[i]->pid==pid &&
            known_processes[i]->state==PROCESS_RUNNING) {
            *process_out=known_processes[i];
            return 0;
        }
    }
    *process_out=0;
    return -1;
}

int process_release_live(struct process *process) {
    return process==known_processes[0] || process==known_processes[1] ? 0 : -1;
}

static int test_ring_wrap_partial_peek_and_timeout(void) {
    zeroos_ipc_handle_t writer=0;
    zeroos_ipc_handle_t reader=0;
    uint8_t initial[ZEROOS_IPC_PIPE_CAPACITY];
    uint8_t suffix[ZEROOS_SYSCALL_MAX_TRANSFER];
    uint8_t peek_a[37];
    uint8_t peek_b[37];
    uint8_t read_buffer[ZEROOS_SYSCALL_MAX_TRANSFER];
    uint8_t expected[ZEROOS_IPC_PIPE_CAPACITY];
    uint64_t length=0;
    uint64_t offset=0;

    HOST_CHECK(ipc_system_init()==0);
    HOST_CHECK(ipc_create_pipe(&owner_process,&writer,&reader)==0);
    HOST_CHECK(writer!=0 && reader!=0 && writer!=reader);
    HOST_CHECK(ipc_pipe_write_timeout(&owner_process,writer,suffix,
                                      sizeof(suffix)+1ULL,
                                      ZEROOS_IPC_FLAG_NONBLOCK,0)==
               -ZEROOS_EOVERFLOW);
    HOST_CHECK(ipc_pipe_read_timeout(&owner_process,reader,read_buffer,
                                     sizeof(read_buffer)+1ULL,
                                     ZEROOS_IPC_FLAG_NONBLOCK,&length,0)==
               -ZEROOS_EOVERFLOW);
    for (uint64_t i=0; i<sizeof(initial); ++i)
        initial[i]=(uint8_t)(i*37ULL+11ULL);
    for (uint64_t i=0; i<sizeof(suffix); ++i)
        suffix[i]=(uint8_t)(0xe0U^(uint8_t)i);

    while (offset<sizeof(initial)) {
        uint64_t amount=sizeof(initial)-offset;
        if (amount>sizeof(read_buffer))
            amount=sizeof(read_buffer);
        int written=ipc_pipe_write_timeout(&owner_process,writer,
                                            initial+offset,amount,
                                            ZEROOS_IPC_FLAG_NONBLOCK,0);
        HOST_CHECK(written==(int)amount);
        offset+=(uint64_t)written;
    }
    HOST_CHECK(ipc_pipe_write_timeout(&owner_process,writer,suffix,1,
                                      ZEROOS_IPC_FLAG_NONBLOCK,0)==
               -ZEROOS_EAGAIN);

    length=~0ULL;
    HOST_CHECK(ipc_pipe_read_timeout(&owner_process,reader,peek_a,
                                     sizeof(peek_a),ZEROOS_IPC_FLAG_PEEK,
                                     &length,0)==(int)sizeof(peek_a));
    HOST_CHECK(length==sizeof(peek_a));
    length=~0ULL;
    HOST_CHECK(ipc_pipe_read_timeout(&owner_process,reader,peek_b,
                                     sizeof(peek_b),ZEROOS_IPC_FLAG_PEEK,
                                     &length,0)==(int)sizeof(peek_b));
    HOST_CHECK(length==sizeof(peek_b));
    HOST_CHECK(memcmp(peek_a,peek_b,sizeof(peek_a))==0);
    HOST_CHECK(memcmp(peek_a,initial,sizeof(peek_a))==0);

    length=0;
    HOST_CHECK(ipc_pipe_read_timeout(&owner_process,reader,read_buffer,100,0,
                                     &length,0)==100);
    HOST_CHECK(length==100 && memcmp(read_buffer,initial,100)==0);

    /* Only 100 bytes are free, so a 512-byte request must report the exact
     * short count while wrapping the producer index past the end of the ring. */
    HOST_CHECK(ipc_pipe_write_timeout(&owner_process,writer,suffix,
                                      sizeof(suffix),
                                      ZEROOS_IPC_FLAG_NONBLOCK,0)==100);
    memcpy(expected,initial+100,sizeof(initial)-100);
    memcpy(expected+sizeof(initial)-100,suffix,100);
    offset=0;
    while (offset<sizeof(expected)) {
        uint64_t amount=sizeof(expected)-offset;
        if (amount>sizeof(read_buffer))
            amount=sizeof(read_buffer);
        length=0;
        int got=ipc_pipe_read_timeout(&owner_process,reader,read_buffer,amount,
                                      ZEROOS_IPC_FLAG_NONBLOCK,&length,0);
        HOST_CHECK(got==(int)amount && length==amount);
        HOST_CHECK(memcmp(read_buffer,expected+offset,amount)==0);
        offset+=(uint64_t)got;
    }

    length=0x12345678ULL;
    HOST_CHECK(ipc_pipe_read_timeout(&owner_process,reader,read_buffer,
                                     sizeof(read_buffer),
                                     ZEROOS_IPC_FLAG_NONBLOCK,&length,0)==
               -ZEROOS_EAGAIN);
    HOST_CHECK(length==0x12345678ULL);
    HOST_CHECK(ipc_pipe_read_timeout(&owner_process,reader,read_buffer,
                                     sizeof(read_buffer),0,&length,2)==
               -ZEROOS_ETIMEDOUT);
    HOST_CHECK(ipc_debug_validate()==0);
    HOST_CHECK(ipc_close(&owner_process,writer)==0);
    HOST_CHECK(ipc_close(&owner_process,reader)==0);
    HOST_CHECK(ipc_debug_validate()==0);
    return 0;
}

static int test_peer_close_drains_buffer_then_reports_epipe(void) {
    zeroos_ipc_handle_t writer=0;
    zeroos_ipc_handle_t reader=0;
    const uint8_t payload[4]={'E','O','F','!'};
    uint8_t output[8]={0};
    uint64_t length=0;

    HOST_CHECK(ipc_system_init()==0);
    HOST_CHECK(ipc_create_pipe(&owner_process,&writer,&reader)==0);
    HOST_CHECK(ipc_pipe_write_timeout(&owner_process,writer,payload,
                                      sizeof(payload),
                                      ZEROOS_IPC_FLAG_NONBLOCK,0)==
               (int)sizeof(payload));
    HOST_CHECK(ipc_close(&owner_process,writer)==0);
    HOST_CHECK(ipc_pipe_read_timeout(&owner_process,reader,output,sizeof(output),
                                     ZEROOS_IPC_FLAG_NONBLOCK,&length,0)==
               (int)sizeof(payload));
    HOST_CHECK(length==sizeof(payload));
    HOST_CHECK(memcmp(output,payload,sizeof(payload))==0);
    HOST_CHECK(ipc_pipe_read_timeout(&owner_process,reader,output,sizeof(output),
                                     ZEROOS_IPC_FLAG_NONBLOCK,&length,0)==
               -ZEROOS_EPIPE);
    HOST_CHECK(ipc_pipe_write_timeout(&owner_process,writer,payload,1,
                                      ZEROOS_IPC_FLAG_NONBLOCK,0)==
               -ZEROOS_EBADF);
    HOST_CHECK(ipc_close(&owner_process,writer)==-ZEROOS_EBADF);
    HOST_CHECK(ipc_close(&owner_process,reader)==0);
    HOST_CHECK(ipc_debug_validate()==0);
    return 0;
}

static int test_cross_process_reduced_right_grant(void) {
    zeroos_ipc_handle_t writer=0;
    zeroos_ipc_handle_t reader=0;
    zeroos_ipc_handle_t target_reader=0;
    const uint8_t payload[5]={'g','r','a','n','t'};
    uint8_t output[8]={0};
    uint64_t length=0;

    HOST_CHECK(ipc_system_init()==0);
    HOST_CHECK(ipc_create_pipe(&owner_process,&writer,&reader)==0);
    HOST_CHECK(ipc_grant_rights(&owner_process,reader,target_process.pid,
                                ZEROOS_IPC_RIGHT_RECV|
                                ZEROOS_IPC_RIGHT_CLOSE,
                                &target_reader)==0);
    HOST_CHECK(target_reader!=0 && target_reader!=reader);
    HOST_CHECK(ipc_close(&owner_process,reader)==0);
    HOST_CHECK(ipc_pipe_write_timeout(&owner_process,writer,payload,
                                      sizeof(payload),
                                      ZEROOS_IPC_FLAG_NONBLOCK,0)==
               (int)sizeof(payload));
    HOST_CHECK(ipc_pipe_write_timeout(&target_process,target_reader,payload,1,
                                      ZEROOS_IPC_FLAG_NONBLOCK,0)==
               -ZEROOS_EBADF);
    HOST_CHECK(ipc_pipe_read_timeout(&target_process,target_reader,output,
                                     sizeof(output),ZEROOS_IPC_FLAG_NONBLOCK,
                                     &length,0)==(int)sizeof(payload));
    HOST_CHECK(length==sizeof(payload));
    HOST_CHECK(memcmp(output,payload,sizeof(payload))==0);
    HOST_CHECK(ipc_debug_validate()==0);
    HOST_CHECK(ipc_close(&owner_process,writer)==0);
    HOST_CHECK(ipc_pipe_read_timeout(&target_process,target_reader,output,
                                     sizeof(output),ZEROOS_IPC_FLAG_NONBLOCK,
                                     &length,0)==-ZEROOS_EPIPE);
    HOST_CHECK(ipc_close(&target_process,target_reader)==0);
    HOST_CHECK(ipc_debug_validate()==0);
    return 0;
}

static int test_capability_exhaustion_recovery(void) {
    zeroos_ipc_handle_t writer=0;
    zeroos_ipc_handle_t reader=0;
    zeroos_ipc_handle_t grants[ZEROOS_IPC_MAX_CAPABILITIES-2U];
    zeroos_ipc_handle_t extra=0;
    zeroos_ipc_handle_t failed_writer=0;
    zeroos_ipc_handle_t failed_reader=0;

    HOST_CHECK(ipc_system_init()==0);
    HOST_CHECK(ipc_create_pipe(&owner_process,&writer,&reader)==0);
    for (uint32_t i=0; i<ZEROOS_IPC_MAX_CAPABILITIES-2U; ++i) {
        grants[i]=0;
        HOST_CHECK(ipc_grant_rights(
                       &owner_process,writer,owner_process.pid,
                       ZEROOS_IPC_RIGHT_SEND|ZEROOS_IPC_RIGHT_GRANT|
                       ZEROOS_IPC_RIGHT_CLOSE,&grants[i])==0);
    }
    HOST_CHECK(ipc_debug_validate()==0);
    HOST_CHECK(ipc_grant_rights(
                   &owner_process,writer,owner_process.pid,
                   ZEROOS_IPC_RIGHT_SEND|ZEROOS_IPC_RIGHT_GRANT|
                   ZEROOS_IPC_RIGHT_CLOSE,&extra)==-ZEROOS_ENOMEM);

    /* A capability-table failure must roll back the just-reserved endpoints;
     * after revoking the grants, the same bounded tables must recover. */
    HOST_CHECK(ipc_create_pipe(&owner_process,&failed_writer,
                               &failed_reader)==-ZEROOS_ENOMEM);
    HOST_CHECK(ipc_debug_validate()==0);
    for (uint32_t i=0; i<ZEROOS_IPC_MAX_CAPABILITIES-2U; ++i)
        HOST_CHECK(ipc_close(&owner_process,grants[i])==0);
    HOST_CHECK(ipc_close(&owner_process,writer)==0);
    HOST_CHECK(ipc_close(&owner_process,reader)==0);
    HOST_CHECK(ipc_debug_validate()==0);
    HOST_CHECK(ipc_create_pipe(&owner_process,&writer,&reader)==0);
    HOST_CHECK(ipc_close(&owner_process,writer)==0);
    HOST_CHECK(ipc_close(&owner_process,reader)==0);
    HOST_CHECK(ipc_debug_validate()==0);
    return 0;
}

#define STRESS_BYTES_PER_WRITER 20000U
#define STRESS_CHUNK 31U
#define STRESS_READ_CHUNK 97U

struct stress_state {
    zeroos_ipc_handle_t writer;
    zeroos_ipc_handle_t reader;
    atomic_int failed;
    atomic_int producer_done[2];
    uint64_t consumed[2];
};

struct producer_args {
    struct stress_state *state;
    uint8_t id;
};

static void stress_fail(struct stress_state *state) {
    atomic_store_explicit(&state->failed,1,memory_order_release);
}

static void *stress_producer(void *argument) {
    struct producer_args *args=(struct producer_args *)argument;
    struct stress_state *state=args->state;
    uint64_t produced=0;

    while (produced<STRESS_BYTES_PER_WRITER &&
           !atomic_load_explicit(&state->failed,memory_order_acquire)) {
        uint8_t bytes[STRESS_CHUNK];
        uint64_t amount=STRESS_BYTES_PER_WRITER-produced;
        if (amount>sizeof(bytes))
            amount=sizeof(bytes);
        for (uint64_t i=0; i<amount; ++i)
            bytes[i]=(uint8_t)((args->id<<7)|((produced+i)&0x7fU));
        int result=ipc_pipe_write_timeout(&owner_process,state->writer,bytes,
                                          amount,
                                          ZEROOS_IPC_FLAG_NONBLOCK,0);
        if (result>0) {
            produced+=(uint64_t)result;
        } else if (result==-ZEROOS_EAGAIN) {
            sched_yield();
        } else {
            stress_fail(state);
            break;
        }
    }
    atomic_store_explicit(&state->producer_done[args->id],1,
                          memory_order_release);
    return 0;
}

static void *stress_consumer(void *argument) {
    struct stress_state *state=(struct stress_state *)argument;
    uint64_t total=0;
    const uint64_t total_expected=2ULL*STRESS_BYTES_PER_WRITER;

    while (total<total_expected &&
           !atomic_load_explicit(&state->failed,memory_order_acquire)) {
        uint8_t bytes[STRESS_READ_CHUNK];
        uint64_t length=0;
        int result=ipc_pipe_read_timeout(&owner_process,state->reader,bytes,
                                         sizeof(bytes),
                                         ZEROOS_IPC_FLAG_NONBLOCK,&length,0);
        if (result==-ZEROOS_EAGAIN) {
            sched_yield();
            continue;
        }
        if (result<=0 || length!=(uint64_t)result) {
            stress_fail(state);
            break;
        }
        for (int i=0; i<result; ++i) {
            uint8_t id=(uint8_t)(bytes[i]>>7);
            uint8_t sequence=(uint8_t)(bytes[i]&0x7fU);
            uint8_t expected=(uint8_t)(state->consumed[id]&0x7fU);
            if (sequence!=expected) {
                stress_fail(state);
                break;
            }
            ++state->consumed[id];
            ++total;
        }
    }
    if (total!=total_expected)
        stress_fail(state);
    return 0;
}

static int test_concurrent_producer_consumer_integrity(void) {
    struct stress_state state={0};
    struct producer_args args[2];
    pthread_t producers[2];
    pthread_t consumer;
    zeroos_ipc_handle_t writer=0;
    zeroos_ipc_handle_t reader=0;

    HOST_CHECK(ipc_system_init()==0);
    HOST_CHECK(ipc_create_pipe(&owner_process,&writer,&reader)==0);
    state.writer=writer;
    state.reader=reader;
    atomic_init(&state.failed,0);
    atomic_init(&state.producer_done[0],0);
    atomic_init(&state.producer_done[1],0);
    HOST_CHECK(pthread_create(&consumer,0,stress_consumer,&state)==0);
    for (uint8_t i=0; i<2; ++i) {
        args[i].state=&state;
        args[i].id=i;
        HOST_CHECK(pthread_create(&producers[i],0,stress_producer,&args[i])==0);
    }
    for (uint32_t i=0; i<2; ++i)
        HOST_CHECK(pthread_join(producers[i],0)==0);
    HOST_CHECK(pthread_join(consumer,0)==0);
    HOST_CHECK(atomic_load_explicit(&state.failed,memory_order_acquire)==0);
    HOST_CHECK(state.consumed[0]==STRESS_BYTES_PER_WRITER);
    HOST_CHECK(state.consumed[1]==STRESS_BYTES_PER_WRITER);
    HOST_CHECK(atomic_load_explicit(&state.producer_done[0],
                                    memory_order_acquire)==1);
    HOST_CHECK(atomic_load_explicit(&state.producer_done[1],
                                    memory_order_acquire)==1);
    HOST_CHECK(ipc_debug_validate()==0);
    HOST_CHECK(ipc_close(&owner_process,writer)==0);
    HOST_CHECK(ipc_close(&owner_process,reader)==0);
    HOST_CHECK(ipc_debug_validate()==0);
    return 0;
}

int main(void) {
    owner_process.pid=1;
    owner_process.generation=1;
    owner_process.state=PROCESS_RUNNING;
    target_process.pid=2;
    target_process.generation=1;
    target_process.state=PROCESS_RUNNING;
    known_processes[0]=&owner_process;
    known_processes[1]=&target_process;

    if (test_ring_wrap_partial_peek_and_timeout()!=0 ||
        test_peer_close_drains_buffer_then_reports_epipe()!=0 ||
        test_cross_process_reduced_right_grant()!=0 ||
        test_capability_exhaustion_recovery()!=0 ||
        test_concurrent_producer_consumer_integrity()!=0)
        return 1;
    puts("ipc-pipe-host-test: PASS (ring wrap, partial I/O, PEEK, timeout, "
         "peer close, reduced-rights grant, exhaustion/recovery, "
         "concurrent integrity)");
    return 0;
}
