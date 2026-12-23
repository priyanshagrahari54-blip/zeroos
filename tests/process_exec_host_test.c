/*
 * Host-side tests for the production process exec gate/commit helpers.
 * Kernel services are deterministic fakes; this does not emulate VMM or Ring-3.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "process.h"
#include "sync.h"
#include "thread.h"

#define OLD_PAGE_COUNT 3ULL
#define NEW_PAGE_COUNT 7ULL
#define EXPECTED_ENTRY 0x400100ULL
#define EXPECTED_STACK 0x8000ULL
#define OLD_ROOT_PHYS 0x100000ULL
#define NEW_ROOT_PHYS 0x200000ULL
#define OTHER_ROOT_COUNT 16U

static struct thread current_thread;
static uint64_t process_roots[OTHER_ROOT_COUNT];
static uint64_t next_root;
static uint64_t staging_root_storage;
static uint64_t untouched_root_storage;
static int shmem_result;
static int ipc_result;
static int thread_image_result;
static uint32_t shmem_calls;
static uint32_t ipc_calls;
static uint32_t thread_image_calls;
static char events[16];
static uint32_t event_count;

static void record_event(char event) {
    assert(event_count < sizeof(events));
    events[event_count++]=event;
}

static struct vmm_space make_staging_space(void) {
    struct vmm_space staging={0};
    staging.root=(uint64_t *)(uintptr_t)&staging_root_storage;
    staging.root_physical=NEW_ROOT_PHYS;
    staging.mapped_pages=NEW_PAGE_COUNT;
    staging.max_pages=ZEROOS_PROCESS_DEFAULT_MAX_ADDRESS_SPACE_PAGES;
    return staging;
}

static struct process *make_fixture(void) {
    process_id_t parent_pid=0;
    process_id_t process_pid=0;
    process_id_t child_pid=0;
    struct process *parent;
    struct process *process;
    struct process *child;

    memset(&current_thread,0,sizeof(current_thread));
    memset(process_roots,0,sizeof(process_roots));
    memset(&staging_root_storage,0,sizeof(staging_root_storage));
    memset(&untouched_root_storage,0,sizeof(untouched_root_storage));
    next_root=0;
    shmem_result=0;
    ipc_result=0;
    thread_image_result=0;
    shmem_calls=0;
    ipc_calls=0;
    thread_image_calls=0;
    memset(events,0,sizeof(events));
    event_count=0;

    assert(process_system_init()==0);
    assert(process_create(0,&parent_pid)==0);
    parent=process_lookup(parent_pid);
    assert(parent!=0);
    parent->uid=80;
    parent->gid=81;

    assert(process_create(parent,&process_pid)==0);
    process=process_lookup(process_pid);
    assert(process!=0 && process->parent==parent);
    process->uid=120;
    process->gid=121;

    assert(process_create(process,&child_pid)==0);
    child=process_lookup(child_pid);
    assert(child!=0 && child->parent==process);
    assert(process->first_child==child && process->child_count==1);

    process->resident_pages=OLD_PAGE_COUNT;
    process->address_space.mapped_pages=OLD_PAGE_COUNT;
    process->address_space.max_pages=
        ZEROOS_PROCESS_DEFAULT_MAX_ADDRESS_SPACE_PAGES;

    current_thread.tid=17;
    current_thread.generation=3;
    current_thread.state=THREAD_NEW;
    current_thread.process=process;
    current_thread.user_mode=1;
    current_thread.user_entry=0x400080ULL;
    current_thread.user_stack=0x7ff0ULL;
    current_thread.scheduler_task_id=9;

    assert(process_thread_reserve(process)==0);
    assert(process_thread_attach(process,&current_thread)==0);
    current_thread.state=THREAD_RUNNING;
    assert(process->state==PROCESS_RUNNING);
    assert(process->first_thread==&current_thread);
    return process;
}

static void test_commit_revokes_resources_and_preserves_process_identity(void) {
    struct process *process=make_fixture();
    struct process *parent=process->parent;
    struct process *child=process->first_child;
    process_id_t pid=process->pid;
    uint32_t uid=process->uid;
    uint32_t gid=process->gid;
    struct vmm_space old_space={0};
    struct vmm_space staging=make_staging_space();
    uint64_t *old_root=process->address_space.root;
    uint64_t old_root_physical=process->address_space.root_physical;

    assert(process_exec_begin(process,&current_thread)==0);
    assert(process->execing==1);
    assert(process_exec_commit(process,&staging,&old_space,&current_thread,
                               EXPECTED_ENTRY,EXPECTED_STACK)==0);
    assert(event_count==3);
    assert(events[0]=='S' && events[1]=='I' && events[2]=='T');
    assert(shmem_calls==1 && ipc_calls==1 && thread_image_calls==1);

    assert(old_space.root==old_root);
    assert(old_space.root_physical==old_root_physical);
    assert(old_space.mapped_pages==OLD_PAGE_COUNT);
    assert(process->address_space.root==
           (uint64_t *)(uintptr_t)&staging_root_storage);
    assert(process->address_space.root_physical==NEW_ROOT_PHYS);
    assert(process->address_space.mapped_pages==NEW_PAGE_COUNT);
    assert(process->resident_pages==NEW_PAGE_COUNT);
    assert(staging.root==0 && staging.root_physical==0 &&
           staging.mapped_pages==0 && staging.max_pages==0);
    assert(current_thread.user_entry==EXPECTED_ENTRY);
    assert(current_thread.user_stack==EXPECTED_STACK);

    assert(process->pid==pid && process->parent==parent);
    assert(process->first_child==child && process->child_count==1);
    assert(process->uid==uid && process->gid==gid);
    assert(process->first_thread==&current_thread);
    assert(process->thread_count==1 && process->live_thread_count==1);
    assert(process->execing==1);
    assert(process_exec_finish(process)==0);
    assert(process->execing==0);
}

static void test_shared_revoke_refusal_leaves_old_image_and_ipc_intact(void) {
    struct process *process=make_fixture();
    struct vmm_space old_space={0};
    struct vmm_space staging=make_staging_space();
    uint64_t *old_root=process->address_space.root;
    uint64_t old_root_physical=process->address_space.root_physical;
    uint64_t pid=process->pid;

    assert(process_exec_begin(process,&current_thread)==0);
    shmem_result=-1;
    assert(process_exec_commit(process,&staging,&old_space,&current_thread,
                               EXPECTED_ENTRY,EXPECTED_STACK)==-1);
    assert(event_count==1 && events[0]=='S');
    assert(shmem_calls==1 && ipc_calls==0 && thread_image_calls==0);
    assert(process->address_space.root==old_root);
    assert(process->address_space.root_physical==old_root_physical);
    assert(process->address_space.mapped_pages==OLD_PAGE_COUNT);
    assert(process->resident_pages==OLD_PAGE_COUNT);
    assert(process->pid==pid && process->execing==1);
    assert(current_thread.user_entry==0x400080ULL);
    assert(current_thread.user_stack==0x7ff0ULL);
    assert(staging.root==(uint64_t *)(uintptr_t)&staging_root_storage);
    assert(old_space.root==0);
    assert(process_exec_finish(process)==0);
    assert(process->execing==0);
}

static void test_preflight_and_admission_refusals_have_no_side_effects(void) {
    struct process *process=make_fixture();
    struct vmm_space old_space={0};
    struct vmm_space staging=make_staging_space();
    uint64_t *old_root=process->address_space.root;

    process->lifetime_refs=1;
    assert(process_exec_begin(process,&current_thread)==-1);
    assert(process->execing==0);
    process->lifetime_refs=0;

    assert(process_exec_begin(process,&current_thread)==0);
    staging.max_pages=0;
    assert(process_exec_commit(process,&staging,&old_space,&current_thread,
                               EXPECTED_ENTRY,EXPECTED_STACK)==-1);
    assert(event_count==0 && shmem_calls==0 && ipc_calls==0 &&
           thread_image_calls==0);
    assert(process->address_space.root==old_root);
    assert(process->resident_pages==OLD_PAGE_COUNT);
    assert(staging.root==(uint64_t *)(uintptr_t)&staging_root_storage);
    assert(process_exec_finish(process)==0);
    assert(process->execing==0);
}

int main(void) {
    test_commit_revokes_resources_and_preserves_process_identity();
    test_shared_revoke_refusal_leaves_old_image_and_ipc_intact();
    test_preflight_and_admission_refusals_have_no_side_effects();
    puts("process-exec-host-test: PASS (3 commit/gate, revocation, identity scenarios)");
    return 0;
}

/* Production-kernel dependencies replaced with small, deterministic fakes. */
void spinlock_init(struct spinlock *lock) {
    lock->value=0;
    lock->contention=0;
}

uint64_t spin_lock_irqsave(struct spinlock *lock) {
    assert(lock && lock->value==0);
    lock->value=1;
    return 0x5511ULL;
}

void spin_unlock_irqrestore(struct spinlock *lock, uint64_t flags) {
    assert(lock && flags==0x5511ULL && lock->value==1);
    lock->value=0;
}

void wait_queue_init(struct wait_queue *queue) {
    assert(queue!=0);
    spinlock_init(&queue->lock);
    queue->head=0;
    queue->tail=0;
}

int vmm_space_create(struct vmm_space *space) {
    assert(space!=0);
    assert(next_root<OTHER_ROOT_COUNT);
    memset(space,0,sizeof(*space));
    space->root=(uint64_t *)(uintptr_t)&process_roots[next_root];
    space->root_physical=OLD_ROOT_PHYS+next_root*VMM_PAGE_SIZE;
    space->mapped_pages=OLD_PAGE_COUNT;
    space->max_pages=ZEROOS_PROCESS_DEFAULT_MAX_ADDRESS_SPACE_PAGES;
    ++next_root;
    return 0;
}

uint64_t vmm_space_mapped_pages(const struct vmm_space *space) {
    return space ? space->mapped_pages : 0;
}

int vmm_space_is_user_range(const struct vmm_space *space,
                            uint64_t virtual_address, uint64_t length,
                            uint64_t write) {
    return space && space->root && virtual_address==EXPECTED_STACK-1ULL &&
           length==1 && write==1;
}

int vmm_space_is_executable(const struct vmm_space *space,
                            uint64_t virtual_address, uint64_t length) {
    return space && space->root && virtual_address==EXPECTED_ENTRY &&
           length==1;
}

struct thread *thread_current(void) {
    return &current_thread;
}

int thread_pointer_valid(const struct thread *thread) {
    return thread==&current_thread;
}

int thread_attachable_to_process(const struct thread *thread,
                                 const struct process *process) {
    return thread==&current_thread && thread->process==process &&
           thread->state==THREAD_NEW && thread->scheduler_task_id!=0;
}

int thread_exec_ready(const struct thread *thread,
                      const struct process *process) {
    return thread==&current_thread && thread->process==process &&
           thread->state==THREAD_RUNNING && thread->user_mode &&
           thread->scheduler_task_id!=0;
}

int thread_exec_set_image(struct thread *thread, const struct process *process,
                          uint64_t user_entry, uint64_t user_stack) {
    ++thread_image_calls;
    record_event('T');
    if (thread!=&current_thread || thread->process!=process ||
        thread_image_result)
        return -1;
    thread->user_entry=user_entry;
    thread->user_stack=user_stack;
    return 0;
}

int shmem_process_revoke(struct process *process) {
    assert(process!=0);
    ++shmem_calls;
    record_event('S');
    return shmem_result;
}

int ipc_process_revoke(struct process *process) {
    assert(process!=0);
    ++ipc_calls;
    record_event('I');
    return ipc_result;
}
