#include "wait.h"
#include "task.h"

static void wait_queue_push_locked(struct wait_queue *queue, struct task *task) {
    task->wait_next=0;
    task->wait_queue=queue;

    if (queue->tail)
        queue->tail->wait_next=task;
    else
        queue->head=task;
    queue->tail=task;
}

static struct task *wait_queue_pop_locked(struct wait_queue *queue) {
    struct task *task=queue->head;
    if (!task) return 0;

    queue->head=task->wait_next;
    if (!queue->head) queue->tail=0;

    task->wait_next=0;
    /* task->wait_queue deliberately NOT cleared here (audit D-62): the
     * task-table checkpoint validates under task_lock alone, so clearing
     * the link under only queue->lock exposed a BLOCKED+ARMED+no-queue
     * window that faulted the timed-wait ownership invariant.
     * task_wake clears the link under task_lock together with the
     * disarm/RUNNABLE transition; wake_one/wake_all clear it for
     * deadline-stale entries. */
    return task;
}

void wait_queue_init(struct wait_queue *queue) {
    if (!queue) return;
    spinlock_init_rank(&queue->lock,LOCK_RANK_WAIT_QUEUE);
    queue->head=0;
    queue->tail=0;
}

static int wait_queue_prepare_common(struct wait_queue *queue,
                                     uint64_t deadline, int timed,
                                     uint64_t *flags_out) {
    struct task *task;
    uint64_t flags;
    int prepare_result;

    if (!queue || !flags_out)
        return -1;
    task=task_current();
    if (!task)
        return -1;

    flags=spin_lock_irqsave(&queue->lock);
    if (task->state!=TASK_RUNNING || task->wait_queue || task->sleep_armed ||
        task->wait_timeout_state!=TASK_WAIT_TIMEOUT_NONE) {
        spin_unlock_irqrestore(&queue->lock,flags);
        return -1;
    }
    if (timed)
        prepare_result=task_prepare_block_until(deadline);
    else
        prepare_result=task_prepare_block();
    if (prepare_result!=0) {
        spin_unlock_irqrestore(&queue->lock,flags);
        return prepare_result;
    }

    /* Leave interrupts disabled for the caller. This closes the lost-wakeup
     * window between publishing the waiter and releasing the condition lock. */
    wait_queue_push_locked(queue,task);
    spin_unlock(&queue->lock);
    *flags_out=flags;
    return 0;
}

int wait_queue_prepare(struct wait_queue *queue, uint64_t *flags_out) {
    return wait_queue_prepare_common(queue,0,0,flags_out);
}

int wait_queue_prepare_until(struct wait_queue *queue, uint64_t deadline,
                             uint64_t *flags_out) {
    return wait_queue_prepare_common(queue,deadline,1,flags_out);
}

static int wait_queue_remove_task_locked(struct wait_queue *queue,
                                         struct task *task) {
    struct task *previous=0;
    struct task **cursor=&queue->head;

    if (!task->wait_queue)
        return task->wait_next ? -1 : 0;
    if (task->wait_queue!=queue)
        return -1;
    while (*cursor && *cursor!=task) {
        previous=*cursor;
        cursor=&(*cursor)->wait_next;
    }
    if (!*cursor)
        return -1;
    *cursor=task->wait_next;
    if (queue->tail==task)
        queue->tail=previous;
    task->wait_next=0;
    task->wait_queue=0;
    return 1;
}

/* Remove `task` from the wait queue it is registered on. Called when a
 * blocking commit fails: the syscall then returns -EINTR, and the stale
 * registration must not survive into a retry (otherwise a later wake would
 * pop a task that is no longer blocked and lose the wakeup for a real
 * waiter). The task is restored to TASK_RUNNING so a retry starts clean. */
static void wait_queue_unlink_current(void) {
    struct task *task=task_current();
    struct wait_queue *queue;
    uint64_t flags;

    if (!task)
        return;
    queue=task->wait_queue;
    if (!queue)
        return;
    flags=spin_lock_irqsave(&queue->lock);
    (void)wait_queue_remove_task_locked(queue,task);
    spin_unlock_irqrestore(&queue->lock,flags);
}

int wait_queue_finish_timeout(struct wait_queue *queue) {
    struct task *task;
    uint64_t flags;
    int remove_result;
    int timeout_result;

    if (!queue)
        return -1;
    task=task_current();
    if (!task)
        return -1;
    flags=spin_lock_irqsave(&queue->lock);
    remove_result=wait_queue_remove_task_locked(queue,task);
    if (remove_result<0) {
        spin_unlock_irqrestore(&queue->lock,flags);
        return -1;
    }
    timeout_result=task_wait_timeout_finish();
    spin_unlock_irqrestore(&queue->lock,flags);
    return timeout_result;
}

int wait_queue_commit(uint64_t flags) {
    int rc=task_block_irqsave(flags);
    if (rc!=0) {
        wait_queue_unlink_current();
        /* A failed block left the task marked BLOCKED by
         * task_prepare_block(); normalise it to RUNNING under task_lock so
         * the retry begins from the same state a fresh syscall would. */
        task_unblock_prepared();
    }
    return rc;
}

int wait_queue_block(struct wait_queue *queue) {
    uint64_t flags;
    if (wait_queue_prepare(queue,&flags)!=0)
        return -1;
    return wait_queue_commit(flags);
}

uint64_t wait_queue_wake_one(struct wait_queue *queue) {
    struct task *task;
    uint64_t flags;
    uint64_t woke=0;

    if (!queue) return 0;

    flags=spin_lock_irqsave(&queue->lock);
    while ((task=wait_queue_pop_locked(queue))!=0) {
        /* A deadline may have made a timed waiter runnable just before it
         * reacquires this queue to unlink itself. Skip that stale entry so a
         * one-shot condition transition still wakes a live waiter behind it. */
        if (task_wake(task)==0) {
            woke=1;
            break;
        }
        /* Deadline-stale entry (already runnable): clear the deferred
         * link here (audit D-62). Both field values are
         * checkpoint-consistent for an expired, disarmed sleeper. */
        task->wait_queue=0;
    }
    spin_unlock_irqrestore(&queue->lock,flags);
    return woke;
}

uint64_t wait_queue_wake_all(struct wait_queue *queue) {
    uint64_t count=0;
    uint64_t flags;

    if (!queue) return 0;

    flags=spin_lock_irqsave(&queue->lock);
    while (queue->head) {
        struct task *task=wait_queue_pop_locked(queue);
        if (task && task_wake(task)==0)
            ++count;
        else if (task)
            task->wait_queue=0;   /* deadline-stale entry (audit D-62) */
    }
    spin_unlock_irqrestore(&queue->lock,flags);
    return count;
}

uint64_t wait_queue_count(struct wait_queue *queue) {
    uint64_t count=0;
    struct task *task;
    uint64_t flags;

    if (!queue) return 0;

    flags=spin_lock_irqsave(&queue->lock);
    for (task=queue->head;task;task=task->wait_next)
        ++count;
    spin_unlock_irqrestore(&queue->lock,flags);
    return count;
}
