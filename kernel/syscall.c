#include "syscall.h"
#include "abi_policy.h"
#include "kstring.h"
#include "interrupts.h"
#include "process.h"
#include "thread.h"
#include "task.h"
#include "timer.h"
#include "deadline.h"
#include "vmm.h"
#include "exec.h"
#include "cpu.h"
#include "ipc.h"
#include "shmem.h"
#include "storage/fsyscall.h"
#include "fb.h"
#include "display_core.h"
#include "input.h"
#include "pci.h"
#include "power.h"
#include "random.h"
#include "net_socket_bridge.h"
#include "access.h"

extern void serial_write_public(const char *text);

/*
 * Section F: layout contract for every structure that crosses the syscall
 * boundary. Sizes are fixed by docs/ZEROOS_MASTER/ABI.md; a change here is an
 * ABI break and must bump ZEROOS_SYSCALL_ABI_VERSION_MAJOR. Every structure
 * is naturally aligned with no implicit holes (the explicit `reserved` fields
 * in zeroos_input_event and zeroos_pci_device_info fill the only ones the
 * original layout had), and the x86-64 ABI is little-endian only.
 */
_Static_assert(sizeof(struct zeroos_display_info)==40U,"display_info size");
_Static_assert(sizeof(struct zeroos_stat)==72U,"stat size");
_Static_assert(sizeof(struct zeroos_statfs)==48U,"statfs size");
_Static_assert(sizeof(struct zeroos_dirent)==272U,"dirent size");
_Static_assert(sizeof(struct zeroos_input_event)==32U,"input_event size");
_Static_assert(sizeof(struct zeroos_clock_info)==24U,"clock_info size");
_Static_assert(sizeof(struct zeroos_socket_receive_info)==8U,"socket_receive_info size");
_Static_assert(sizeof(struct zeroos_pci_device_info)==112U,"pci_device_info size");
_Static_assert(sizeof(struct zeroos_syscall_abi_info)==24U,"abi_info size");
_Static_assert(sizeof(struct zeroos_session_info)==40U,"session_info size");
_Static_assert(sizeof(struct zeroos_ipc_sender_info)==32U,"ipc_sender_info size");
_Static_assert(sizeof(struct zeroos_proc_account)==64U,"proc_account size");
_Static_assert(__builtin_offsetof(struct zeroos_input_event,reserved)==28U,
               "input_event reserved offset");
_Static_assert(__builtin_offsetof(struct zeroos_pci_device_info,reserved)==12U,
               "pci_device_info reserved offset");
#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__)
_Static_assert(__BYTE_ORDER__!=__ORDER_BIG_ENDIAN__,"syscall ABI is little-endian only");
#endif

static uint64_t syscall_error(uint64_t error) {
    return 0ULL-error;
}

static uint64_t syscall_result(int result) {
    return result<0 ? syscall_error((uint64_t)(-result)) : (uint64_t)result;
}

static struct process *current_process(void) {
    struct thread *thread=thread_current();
    return thread ? thread->process : (struct process *)0;
}

/*
 * User pointers are validated against the owning process before any byte is
 * touched. The physical allocator currently exposes the managed low-memory
 * window through the kernel's identity mapping, so the copy loop translates
 * every page rather than treating a user virtual address as a kernel pointer.
 */
static int copy_from_user(void *destination, uint64_t source, uint64_t length) {
    struct process *process=current_process();
    if (!destination || !process)
        return -1;
    return process_address_space_copy_from(process,source,destination,length);
}

static int copy_to_user(uint64_t destination, const void *source,
                        uint64_t length) {
    struct process *process=current_process();
    if (!source || !process)
        return -1;
    return process_address_space_copy_to(process,destination,source,length);
}

static void syscall_write(struct interrupt_frame *frame) {
    uint64_t fd=frame->rdi;
    uint64_t user_buffer=frame->rsi;
    uint64_t length=frame->rdx;
    char buffer[ZEROOS_SYSCALL_MAX_TRANSFER+1U];

    if (fd!=1 && fd!=2) {
        frame->rax=syscall_error(ZEROOS_EBADF);
        return;
    }
    if (length>ZEROOS_SYSCALL_MAX_TRANSFER) {
        frame->rax=syscall_error(ZEROOS_EOVERFLOW);
        return;
    }
    if (length==0) {
        frame->rax=0;
        return;
    }
    if (copy_from_user(buffer,user_buffer,length)!=0) {
        frame->rax=syscall_error(ZEROOS_EFAULT);
        return;
    }
    buffer[length]='\0';
    serial_write_public(buffer);
    frame->rax=length;
}

static int syscall_child_final_thread_transition_pending(
    const struct process *child) {
    const struct thread *thread;
    uint64_t visited=0;

    if (!child || child->live_thread_count || child->creating_threads ||
        child->first_child || !child->first_thread)
        return 0;
    thread=child->first_thread;
    while (thread && visited<ZEROOS_PROCESS_DEFAULT_MAX_THREADS) {
        if (!thread_pointer_valid(thread))
            return 0;
        if (thread->state!=THREAD_ZOMBIE)
            return 1;
        thread=thread->next_in_process;
        ++visited;
    }
    /* A cycle, invalid tail, or accounting mismatch is corruption, not a
     * reason to sleep forever waiting for a thread transition. */
    return 0;
}

static int syscall_reap_claimed_child(struct process *parent,
                                       struct process *child,
                                       uint64_t *status_out) {
    uint64_t status=0;

    /* process_child_reap_claim() owns the child until process_reap() resets
     * its slot or the caller explicitly cancels the claim. No second waiter
     * may walk or detach this child's thread list concurrently. */
    if (!parent || !child || !child->reap_claimed ||
        child->state!=PROCESS_ZOMBIE)
        return -ZEROOS_EBUSY;
    if (child->first_child || child->creating_threads ||
        child->live_thread_count!=0)
        return -ZEROOS_EBUSY;
    {
        uint64_t visited=0;
        while (child->first_thread &&
               visited<ZEROOS_PROCESS_DEFAULT_MAX_THREADS) {
            struct thread *thread=child->first_thread;
            if (!thread_pointer_valid(thread) ||
                thread->state!=THREAD_ZOMBIE ||
                thread_reap(thread,&status)!=0)
                return -ZEROOS_EBUSY;
            ++visited;
        }
        if (child->first_thread)
            return -ZEROOS_EBUSY;
    }
    if (vmm_activate_kernel()!=0)
        return -ZEROOS_EBUSY;
    if (process_reap(child,&status)!=0) {
        (void)vmm_space_activate(&parent->address_space);
        return -ZEROOS_EBUSY;
    }
    if (vmm_space_activate(&parent->address_space)!=0)
        return -ZEROOS_EBUSY;
    if (status_out)
        *status_out=status;
    return 0;
}


static void syscall_create_channel(struct interrupt_frame *frame,
                                   struct process *process,
                                   uint8_t kind) {
    struct zeroos_ipc_pair pair={0};
    int result;

    if (access_session_cap(process,ZEROOS_SESSION_CAP_IPC)!=0) {
        frame->rax=syscall_error(ZEROOS_EPERM);
        return;
    }
    if (frame->rdi==0 || frame->rsi<sizeof(pair) ||
        !process_address_space_is_user_range(process,frame->rdi,
                                             sizeof(pair),1)) {
        frame->rax=syscall_error(ZEROOS_EFAULT);
        return;
    }
    if (kind==ZEROOS_IPC_KIND_EVENT)
        result=ipc_create_event(process,&pair.local,&pair.peer);
    else if (kind==ZEROOS_IPC_KIND_PIPE)
        result=ipc_create_pipe(process,&pair.local,&pair.peer);
    else
        result=ipc_create(process,&pair.local,&pair.peer);
    if (result!=0) {
        frame->rax=syscall_result(result);
        return;
    }
    if (copy_to_user(frame->rdi,&pair,sizeof(pair))!=0) {
        (void)ipc_close(process,pair.local);
        (void)ipc_close(process,pair.peer);
        frame->rax=syscall_error(ZEROOS_EFAULT);
        return;
    }
    frame->rax=0;
}


static uint32_t syscall_socket_owner(const struct process *process) {
    /* Socket handles are bound to the owning process id. The low 32 bits
     * carry the slot+1 and low generation bits, which are unique among live
     * processes and never zero. */
    return (uint32_t)(process->pid & 0xffffffffULL);
}

static uint64_t syscall_random(struct interrupt_frame *frame,
                               struct process *process) {
    uint8_t buffer[ZEROOS_SYSCALL_MAX_TRANSFER];
    uint64_t length=frame->rsi;

    if (!random_ready())
        return syscall_error(ZEROOS_EAGAIN);
    if (length==0)
        return 0;
    if (length>ZEROOS_SYSCALL_MAX_TRANSFER)
        return syscall_error(ZEROOS_EOVERFLOW);
    if (frame->rdi==0 ||
        !process_address_space_is_user_range(process,frame->rdi,length,1))
        return syscall_error(ZEROOS_EFAULT);
    if (random_fill(buffer,length)!=0)
        return syscall_error(ZEROOS_ENODEV);
    if (copy_to_user(frame->rdi,buffer,length)!=0) {
        for (uint64_t i=0; i<length; ++i)
            buffer[i]=0;
        return syscall_error(ZEROOS_EFAULT);
    }
    for (uint64_t i=0; i<length; ++i)
        buffer[i]=0;
    return length;
}

static uint64_t syscall_clock(struct interrupt_frame *frame,
                              struct process *process) {
    /* Scalar form: rdi==0 and rsi==0, selected by r10 (0 monotonic_ns,
     * 1 wallclock_seconds). Structure form: rdi = destination,
     * rsi = sizeof(struct zeroos_clock_info). rdi==0 with a non-zero rsi is
     * a faulted destination, not a scalar request. */
    if (frame->rdi==0 && frame->rsi==0) {
        if (frame->r10==0)
            return timer_monotonic_ns();
        if (frame->r10==1)
            return timer_wallclock_unix_seconds();
        return syscall_error(ZEROOS_EINVAL);
    }
    {
        struct zeroos_clock_info info;
        if (frame->rdi==0)
            return syscall_error(ZEROOS_EFAULT);
        memset(&info,0,sizeof(info));
        info.monotonic_ns=timer_monotonic_ns();
        info.wallclock_seconds=timer_wallclock_unix_seconds();
        info.tick_hz=timer_frequency_hz();
        if (frame->rsi<sizeof(info) ||
            !process_address_space_is_user_range(process,frame->rdi,
                                                 sizeof(info),1))
            return syscall_error(ZEROOS_EFAULT);
        if (copy_to_user(frame->rdi,&info,sizeof(info))!=0)
            return syscall_error(ZEROOS_EFAULT);
    }
    return 0;
}

static uint64_t syscall_socket(struct interrupt_frame *frame,
                               struct process *process) {
    uint32_t owner=syscall_socket_owner(process);

    switch (frame->rax) {
    case ZEROOS_SYS_SOCKET_BIND: {
        uint64_t handle=0;
        int result;
        if (access_session_cap(process,ZEROOS_SESSION_CAP_NET)!=0)
            return syscall_error(ZEROOS_EPERM);
        if (frame->rdi>0xffffU)
            return syscall_error(ZEROOS_EINVAL);
        result=net_socket_bridge_bind(owner,(uint16_t)frame->rdi,&handle);
        if (result!=0)
            return syscall_error((uint64_t)(-result));
        return handle;
    }
    case ZEROOS_SYS_SOCKET_SEND: {
        uint8_t payload[NET_UDP_SOCKET_PAYLOAD_MAX];
        uint16_t length=(uint16_t)frame->r8;
        int result;
        if (access_session_cap(process,ZEROOS_SESSION_CAP_NET)!=0)
            return syscall_error(ZEROOS_EPERM);
        if (frame->rsi==0 || frame->rsi==0xffffffffU ||
            frame->rdx==0 || frame->rdx>0xffffU || frame->r8>0xffffU)
            return syscall_error(ZEROOS_EINVAL);
        if (length>NET_UDP_SOCKET_PAYLOAD_MAX)
            return syscall_error(ZEROOS_EMSGSIZE);
        if (length!=0 &&
            !process_address_space_is_user_range(process,frame->r10,length,0))
            return syscall_error(ZEROOS_EFAULT);
        if (length!=0 && copy_from_user(payload,frame->r10,length)!=0)
            return syscall_error(ZEROOS_EFAULT);
        result=net_socket_bridge_send(owner,frame->rdi,
                                      (uint32_t)frame->rsi,
                                      (uint16_t)frame->rdx,payload,length);
        if (result<0)
            return syscall_error((uint64_t)(-result));
        return (uint64_t)result;
    }
    case ZEROOS_SYS_SOCKET_RECEIVE: {
        uint8_t buffer_cap[NET_UDP_SOCKET_PAYLOAD_MAX];
        struct net_udp_receive_info info;
        struct zeroos_socket_receive_info user_info;
        uint16_t capacity=(uint16_t)frame->rdx;
        int result;
        if (access_session_cap(process,ZEROOS_SESSION_CAP_NET)!=0)
            return syscall_error(ZEROOS_EPERM);
        if (frame->rsi==0 || frame->r10==0 || capacity==0)
            return syscall_error(ZEROOS_EINVAL);
        if (capacity>NET_UDP_SOCKET_PAYLOAD_MAX)
            capacity=NET_UDP_SOCKET_PAYLOAD_MAX;
        if (!process_address_space_is_user_range(process,frame->rsi,
                                                 capacity,1) ||
            !process_address_space_is_user_range(process,frame->r10,
                                                 sizeof(user_info),1))
            return syscall_error(ZEROOS_EFAULT);
        memset(&info,0,sizeof(info));
        result=net_socket_bridge_receive(owner,frame->rdi,buffer_cap,
                                         capacity,&info);
        if (result<0)
            return syscall_error((uint64_t)(-result));
        user_info.source_address=info.source_address;
        user_info.source_port=info.source_port;
        user_info.length=info.length;
        if (copy_to_user(frame->rsi,buffer_cap,(uint64_t)result)!=0 ||
            copy_to_user(frame->r10,&user_info,sizeof(user_info))!=0)
            return syscall_error(ZEROOS_EFAULT);
        return (uint64_t)result;
    }
    case ZEROOS_SYS_SOCKET_CLOSE: {
        int result=net_socket_bridge_close(owner,frame->rdi);
        if (result!=0)
            return syscall_error((uint64_t)(-result));
        return 0;
    }
    default:
        return syscall_error(ZEROOS_ENOSYS);
    }
}

void syscall_dispatch(struct interrupt_frame *frame) {
    struct thread *thread;
    struct process *process;

    if (!frame || (frame->cs & 3ULL)!=3ULL) {
        if (frame)
            frame->rax=syscall_error(ZEROOS_EPERM);
        return;
    }

    thread=thread_current();
    process=current_process();
    if (!thread || !process) {
        frame->rax=syscall_error(ZEROOS_EPERM);
        return;
    }

    switch (frame->rax) {
    case ZEROOS_SYS_ABI_INFO: {
        struct zeroos_syscall_abi_info info={
            .version=ZEROOS_SYSCALL_ABI_VERSION,
            .size=(uint32_t)sizeof(info),
            .features=ZEROOS_ABI_FEATURE_PROCESS |
                      ZEROOS_ABI_FEATURE_MEMORY |
                      ZEROOS_ABI_FEATURE_IPC |
                      ZEROOS_ABI_FEATURE_INIT |
                      ZEROOS_ABI_FEATURE_PIPE |
                      ZEROOS_ABI_FEATURE_EVENT |
                      ZEROOS_ABI_FEATURE_SHMEM |
                      ZEROOS_ABI_FEATURE_FILES |
                      ZEROOS_ABI_FEATURE_DISPLAY |
                      ZEROOS_ABI_FEATURE_PRESENT |
                      ZEROOS_ABI_FEATURE_INPUT |
                      ZEROOS_ABI_FEATURE_PCI |
                      ZEROOS_ABI_FEATURE_POWER |
                      ZEROOS_ABI_FEATURE_RANDOM |
                      ZEROOS_ABI_FEATURE_TIME |
                      ZEROOS_ABI_FEATURE_NET |
                      ZEROOS_ABI_FEATURE_SESSION |
                      ZEROOS_ABI_FEATURE_IPC_PEER |
                      ZEROOS_ABI_FEATURE_SESSION_SWITCH |
                      ZEROOS_ABI_FEATURE_PROC_ACCOUNT,
            .max_transfer=ZEROOS_SYSCALL_MAX_TRANSFER
        };
        /* Versioned handshake: the caller passes its buffer capacity in rsi.
         * A short buffer or an unmapped destination is EFAULT; a larger
         * buffer is accepted and only sizeof(info) bytes are written (the
         * trailing space stays the caller's to own - forward compatible). */
        if (frame->rdi==0 ||
            abi_copy_size((uint32_t)(frame->rsi>0xffffffffULL ?
                                     0xffffffffULL : frame->rsi),
                          (uint32_t)sizeof(info))==0U ||
            copy_to_user(frame->rdi,&info,(uint64_t)abi_copy_size(
                (uint32_t)(frame->rsi>0xffffffffULL ? 0xffffffffULL :
                           frame->rsi),(uint32_t)sizeof(info)))!=0)
            frame->rax=syscall_error(ZEROOS_EFAULT);
        else
            frame->rax=0;
        break;
    }
    case ZEROOS_SYS_EXIT:
        /* The terminating thread will not return through this ISR. Retire
         * the per-CPU interrupt nesting before handing its task to the
         * scheduler, matching the user-exception containment path. */
        cpu_irq_exit();
        if (thread_exit(frame->rdi)!=0) {
            frame->rax=syscall_error(ZEROOS_EBUSY);
            break;
        }
        /* task_exit() has handed off the CPU. There is no safe return frame
         * for this thread, so remain unreachable if a broken scheduler ever
         * returns here. */
        for (;;) __asm__ volatile ("cli; hlt");
    case ZEROOS_SYS_WRITE:
        syscall_write(frame);
        break;
    case ZEROOS_SYS_GETPID:
        frame->rax=process->pid;
        break;
    case ZEROOS_SYS_GETTID:
        frame->rax=thread->tid;
        break;
    case ZEROOS_SYS_YIELD:
        /* The syscall is already on the interrupt frame. Publish a normal
         * timer-style reschedule request; never perform a cooperative switch
         * while the ISR stack owns the live user frame. */
        if (task_current())
            task_current()->need_resched=1;
        frame->rax=0;
        break;
    case ZEROOS_SYS_IPC_CREATE:
        syscall_create_channel(frame,process,ZEROOS_IPC_KIND_MESSAGE);
        break;
    case ZEROOS_SYS_PIPE_CREATE:
        syscall_create_channel(frame,process,ZEROOS_IPC_KIND_PIPE);
        break;
    case ZEROOS_SYS_EVENT_CREATE:
        syscall_create_channel(frame,process,ZEROOS_IPC_KIND_EVENT);
        break;
    case ZEROOS_SYS_IPC_GRANT: {
        zeroos_ipc_handle_t target_handle=0;
        struct process *target=0;
        uint8_t rights;
        int result;
        if (frame->rdx==0 ||
            !process_address_space_is_user_range(process,frame->rdx,
                                                 sizeof(target_handle),1)) {
            frame->rax=syscall_error(ZEROOS_EFAULT);
            break;
        }
        if (frame->r10>ZEROOS_IPC_ALL_RIGHTS) {
            frame->rax=syscall_error(ZEROOS_EINVAL);
            break;
        }
        rights=frame->r10 ? (uint8_t)frame->r10 : ZEROOS_IPC_ALL_RIGHTS;
        if (access_session_cap(process,ZEROOS_SESSION_CAP_IPC)!=0)
            result=-ZEROOS_EPERM;
        else if (process_acquire_live(frame->rsi,&target)!=0)
            result=-ZEROOS_ENOENT;
        else {
            /* A handle cannot be handed into a different user's process. */
            result=access_check_ipc_grant(process,target);
            if (result==0)
                result=ipc_grant_rights(process,frame->rdi,frame->rsi,
                                        rights,&target_handle);
            if (result==0 && copy_to_user(frame->rdx,&target_handle,
                                          sizeof(target_handle))!=0) {
                /* The target owns the newly created capability. Roll it back
                 * before returning EFAULT so a faulting output pointer cannot
                 * consume a capability-table slot or extend endpoint
                 * lifetime. The outer process pin keeps close/reuse stable. */
                (void)ipc_close(target,target_handle);
                result=-ZEROOS_EFAULT;
            }
            (void)process_release_live(target);
        }
        frame->rax=syscall_result(result);
        break;
    }
    case ZEROOS_SYS_IPC_CLOSE:
        frame->rax=syscall_result(ipc_close(process,frame->rdi));
        break;
    case ZEROOS_SYS_IPC_SEND: {
        uint64_t length=frame->rdx;
        uint8_t message[ZEROOS_IPC_MAX_MESSAGE];
        if (length==0) {
            frame->rax=syscall_error(ZEROOS_EINVAL);
            break;
        }
        if (length>sizeof(message)) {
            frame->rax=syscall_error(ZEROOS_EOVERFLOW);
            break;
        }
        if (copy_from_user(message,frame->rsi,length)!=0) {
            frame->rax=syscall_error(ZEROOS_EFAULT);
            break;
        }
        frame->rax=syscall_result(ipc_send_timeout(
            process,frame->rdi,message,length,frame->r10,
            frame->r9 ? frame->r9 : ZEROOS_IPC_TIMEOUT_FOREVER));
        break;
    }
    case ZEROOS_SYS_PIPE_WRITE: {
        uint64_t length=frame->rdx;
        uint8_t bytes[ZEROOS_SYSCALL_MAX_TRANSFER];
        if (length==0) {
            frame->rax=syscall_error(ZEROOS_EINVAL);
            break;
        }
        if (length>sizeof(bytes)) {
            frame->rax=syscall_error(ZEROOS_EOVERFLOW);
            break;
        }
        if (copy_from_user(bytes,frame->rsi,length)!=0) {
            frame->rax=syscall_error(ZEROOS_EFAULT);
            break;
        }
        frame->rax=syscall_result(ipc_pipe_write_timeout(
            process,frame->rdi,bytes,length,frame->r10,
            frame->r9 ? frame->r9 : ZEROOS_IPC_TIMEOUT_FOREVER));
        break;
    }
    case ZEROOS_SYS_IPC_RECEIVE: {
        uint8_t message[ZEROOS_IPC_MAX_MESSAGE];
        uint64_t length=0;
        int result;
        if (frame->rsi==0 || frame->r8==0) {
            frame->rax=syscall_error(ZEROOS_EFAULT);
            break;
        }
        if (frame->rdx==0) {
            frame->rax=syscall_error(ZEROOS_EINVAL);
            break;
        }
        if (frame->rdx>sizeof(message)) {
            frame->rax=syscall_error(ZEROOS_EOVERFLOW);
            break;
        }
        if (!process_address_space_is_user_range(process,frame->rsi,
                                                 frame->rdx,1) ||
            !process_address_space_is_user_range(process,frame->r8,
                                                 sizeof(length),1)) {
            frame->rax=syscall_error(ZEROOS_EFAULT);
            break;
        }
        result=ipc_receive_timeout(
            process,frame->rdi,message,frame->rdx,frame->r10,&length,
            frame->r9 ? frame->r9 : ZEROOS_IPC_TIMEOUT_FOREVER);
        if (result>=0) {
            if (copy_to_user(frame->rsi,message,length)!=0 ||
                copy_to_user(frame->r8,&length,sizeof(length))!=0)
                result=-ZEROOS_EFAULT;
        }
        frame->rax=syscall_result(result);
        break;
    }
    case ZEROOS_SYS_PIPE_READ: {
        uint8_t bytes[ZEROOS_SYSCALL_MAX_TRANSFER];
        uint64_t length=0;
        int result;
        if (frame->rsi==0 || frame->r8==0) {
            frame->rax=syscall_error(ZEROOS_EFAULT);
            break;
        }
        if (frame->rdx==0) {
            frame->rax=syscall_error(ZEROOS_EINVAL);
            break;
        }
        if (frame->rdx>sizeof(bytes)) {
            frame->rax=syscall_error(ZEROOS_EOVERFLOW);
            break;
        }
        if (!process_address_space_is_user_range(process,frame->rsi,
                                                 frame->rdx,1) ||
            !process_address_space_is_user_range(process,frame->r8,
                                                 sizeof(length),1)) {
            frame->rax=syscall_error(ZEROOS_EFAULT);
            break;
        }
        result=ipc_pipe_read_timeout(
            process,frame->rdi,bytes,frame->rdx,frame->r10,&length,
            frame->r9 ? frame->r9 : ZEROOS_IPC_TIMEOUT_FOREVER);
        if (result>=0) {
            if (copy_to_user(frame->rsi,bytes,length)!=0 ||
                copy_to_user(frame->r8,&length,sizeof(length))!=0)
                result=-ZEROOS_EFAULT;
        }
        frame->rax=syscall_result(result);
        break;
    }
    case ZEROOS_SYS_EVENT_SIGNAL:
        frame->rax=syscall_result(ipc_event_signal(
            process,frame->rdi,frame->r10));
        break;
    case ZEROOS_SYS_EVENT_WAIT:
        frame->rax=syscall_result(ipc_event_wait_timeout(
            process,frame->rdi,frame->r10,
            frame->r9 ? frame->r9 : ZEROOS_IPC_TIMEOUT_FOREVER));
        break;
    case ZEROOS_SYS_EVENT_CLOSE:
        frame->rax=syscall_result(ipc_close(process,frame->rdi));
        break;
    case ZEROOS_SYS_SHM_CREATE: {
        zeroos_shmem_handle_t handle=0;
        int result;
        if (access_session_cap(process,ZEROOS_SESSION_CAP_IPC)!=0) {
            frame->rax=syscall_error(ZEROOS_EPERM);
            break;
        }
        if (frame->rdx==0 ||
            !process_address_space_is_user_range(process,frame->rdx,
                                                 sizeof(handle),1)) {
            frame->rax=syscall_error(ZEROOS_EFAULT);
            break;
        }
        result=shmem_create(process,frame->rdi,frame->rsi,&handle);
        if (result==0 && copy_to_user(frame->rdx,&handle,sizeof(handle))!=0) {
            (void)shmem_close(process,handle);
            result=-ZEROOS_EFAULT;
        }
        frame->rax=syscall_result(result);
        break;
    }
    case ZEROOS_SYS_SHM_GRANT: {
        zeroos_shmem_handle_t target_handle=0;
        struct process *target=0;
        int result;
        if (access_session_cap(process,ZEROOS_SESSION_CAP_IPC)!=0) {
            frame->rax=syscall_error(ZEROOS_EPERM);
            break;
        }
        if (frame->rdx==0 ||
            !process_address_space_is_user_range(process,frame->rdx,
                                                 sizeof(target_handle),1)) {
            frame->rax=syscall_error(ZEROOS_EFAULT);
            break;
        }
        if (frame->r10==0 || frame->r10>ZEROOS_SHMEM_ALL_RIGHTS) {
            frame->rax=syscall_error(ZEROOS_EINVAL);
            break;
        }
        if (process_acquire_live(frame->rsi,&target)!=0)
            result=-ZEROOS_ENOENT;
        else {
            result=access_check_ipc_grant(process,target);
            if (result==0)
                result=shmem_grant(process,frame->rdi,frame->rsi,
                                   (uint8_t)frame->r10,&target_handle);
            if (result==0 && copy_to_user(frame->rdx,&target_handle,
                                          sizeof(target_handle))!=0) {
                (void)shmem_close(target,target_handle);
                result=-ZEROOS_EFAULT;
            }
            (void)process_release_live(target);
        }
        frame->rax=syscall_result(result);
        break;
    }
    case ZEROOS_SYS_SHM_MAP: {
        uint64_t mapped=0;
        int result;
        if (access_session_cap(process,ZEROOS_SESSION_CAP_IPC)!=0) {
            frame->rax=syscall_error(ZEROOS_EPERM);
            break;
        }
        result=shmem_map(process,frame->rdi,frame->rsi,frame->rdx,
                         &mapped);
        frame->rax=result==0 ? mapped : syscall_result(result);
        break;
    }
    case ZEROOS_SYS_SHM_UNMAP:
        frame->rax=syscall_result(shmem_unmap(process,frame->rdi,frame->rsi));
        break;
    case ZEROOS_SYS_SHM_CLOSE:
        frame->rax=syscall_result(shmem_close(process,frame->rdi));
        break;
    case ZEROOS_SYS_SPAWN: {
        struct zeroos_exec_spawn_result spawn={0};
        int result=exec_spawn(process,frame->rdi,frame->rsi,frame->rdx,
                              frame->r10,frame->r8,frame->r9,&spawn);
        frame->rax=result==0 ? spawn.pid : syscall_result(result);
        break;
    }
    case ZEROOS_SYS_WAIT: {
        uint64_t status_address=frame->rsi;
        uint64_t timeout=frame->r10;
        uint64_t start_tick=0;
        int result=-ZEROOS_EINTR;

        if ((frame->rdx&~ZEROOS_WAIT_VALID_FLAGS)!=0) {
            /* Unknown mandatory flag bits are refused, never ignored. */
            frame->rax=syscall_error(ZEROOS_EINVAL);
            break;
        }
        if (status_address &&
            !process_address_space_is_user_range(process,status_address,
                                                 sizeof(uint64_t),1)) {
            frame->rax=syscall_error(ZEROOS_EFAULT);
            break;
        }
        if (timeout>0x7fffffffffffffffULL) {
            frame->rax=syscall_error(ZEROOS_EINVAL);
            break;
        }
        if (timeout)
            start_tick=timer_ticks();
        for (;;) {
            struct process *child=0;
            int claim_result=process_child_reap_claim(process,frame->rdi,
                                                       &child);
            if (claim_result<0) {
                result=claim_result;
                break;
            }
            if (claim_result>0) {
                process_id_t child_pid=child->pid;
                uint64_t status=0;
                result=syscall_reap_claimed_child(process,child,&status);
                if (result==-ZEROOS_EBUSY &&
                    !(frame->rdx&ZEROOS_WAIT_FLAG_NONBLOCK) &&
                    syscall_child_final_thread_transition_pending(child)) {
                    /* The final thread publishes process exit before its
                     * thread object reaches the reapable state. Release the
                     * exclusive claim before the wait; cancellation wakes
                     * any sibling waiter that was waiting behind this reaper. */
                    if (process_reap_cancel(child)!=0) {
                        result=-ZEROOS_EBUSY;
                        break;
                    }
                    if (timeout && (timer_ticks()-start_tick)>=timeout) {
                        result=-ZEROOS_ETIMEDOUT;
                        break;
                    }
                    uint64_t transition_flags=0;
                    uint64_t transition_until=start_tick+timeout;
                    int transition_result;
                    if (timeout)
                        transition_result=process_child_wait_prepare_until(
                            process,frame->rdi,transition_until,
                            &transition_flags);
                    else
                        transition_result=process_child_wait_prepare(
                            process,frame->rdi,&transition_flags);
                    if (transition_result<0) {
                        result=transition_result;
                        break;
                    }
                    if (transition_result>0) {
                        result=timeout ? -ZEROOS_ETIMEDOUT : -ZEROOS_EAGAIN;
                        break;
                    }
                    int transition_commit=wait_queue_commit(transition_flags);
                    if (timeout) {
                        int transition_finish=wait_queue_finish_timeout(
                            &process->child_waiters);
                        if (transition_commit!=0 || transition_finish<0) {
                            result=-ZEROOS_EINTR;
                            break;
                        }
                        if (transition_finish>0) {
                            result=-ZEROOS_ETIMEDOUT;
                            break;
                        }
                    } else if (transition_commit!=0) {
                        result=-ZEROOS_EINTR;
                        break;
                    }
                    continue;
                }
                if (result!=0) {
                    (void)process_reap_cancel(child);
                    if (result==-ZEROOS_EBUSY &&
                        (frame->rdx&ZEROOS_WAIT_FLAG_NONBLOCK))
                        frame->rax=syscall_error(ZEROOS_EAGAIN);
                    else
                        frame->rax=syscall_result(result);
                    break;
                }
                if (status_address &&
                    copy_to_user(status_address,&status,sizeof(status))!=0)
                    result=-ZEROOS_EFAULT;
                if (result==0)
                    frame->rax=child_pid;
                else
                    frame->rax=syscall_result(result);
                break;
            }
            if (frame->rdx&ZEROOS_WAIT_FLAG_NONBLOCK) {
                result=-ZEROOS_EAGAIN;
                break;
            }
            {
                uint64_t wait_flags=0;
                int wait_result;
                if (timeout && (timer_ticks()-start_tick)>=timeout) {
                    result=-ZEROOS_ETIMEDOUT;
                    break;
                }
                uint64_t wait_until=start_tick+timeout;
                if (timeout)
                    wait_result=process_child_wait_prepare_until(
                        process,frame->rdi,wait_until,&wait_flags);
                else
                    wait_result=process_child_wait_prepare(
                        process,frame->rdi,&wait_flags);
                if (wait_result<0) {
                    result=wait_result;
                    break;
                }
                if (wait_result>0)
                    continue;
                int commit_result=wait_queue_commit(wait_flags);
                if (timeout) {
                    int finish_result=wait_queue_finish_timeout(
                        &process->child_waiters);
                    if (finish_result<0 || commit_result!=0) {
                        result=-ZEROOS_EINTR;
                        break;
                    }
                    if (finish_result>0) {
                        result=-ZEROOS_ETIMEDOUT;
                        break;
                    }
                } else if (commit_result!=0) {
                    result=-ZEROOS_EINTR;
                    break;
                }
                continue;
            }
        }
        if (result!=0)
            frame->rax=syscall_result(result);
        break;
    }
    case ZEROOS_SYS_DISPLAY_INFO: {
        /* Geometry only: the kernel never hands scanout pixels to
         * userspace through this path. flags bit0 distinguishes a live
         * linear framebuffer from a degraded serial-only boot so the
         * display service can show its offline/error state. */
        const struct zeroos_display_info *info=fb_display_info();
        if (access_session_cap(process,ZEROOS_SESSION_CAP_DISPLAY)!=0) {
            frame->rax=syscall_error(ZEROOS_EPERM);
            break;
        }
        if (frame->rdi==0 || frame->rsi<sizeof(*info) ||
            copy_to_user(frame->rdi,info,sizeof(*info))!=0)
            frame->rax=syscall_error(ZEROOS_EFAULT);
        else
            frame->rax=0;
        break;
    }
    case ZEROOS_SYS_DISPLAY_PRESENT: {
        if (access_session_cap(process,ZEROOS_SESSION_CAP_DISPLAY)!=0) {
            frame->rax=syscall_error(ZEROOS_EPERM);
            break;
        }
        /* Pixel-mapping contract (Stage 5A, audit D-65): the display
         * service submits damage rectangles as XRGB8888 words at every
         * scanout depth; the kernel converts each pixel to the native
         * layout (tag channel positions) while streaming row chunks
         * through the bounds-checked fb primitive. The kernel validates
         * device presence, geometry, and the complete source range before
         * any byte is copied. Bounds/format rules live in display_core so
         * host tests exercise the exact arithmetic. */
        const struct zeroos_display_info *info=fb_display_info();
        uint32_t x=(uint32_t)frame->rdi;
        uint32_t y=(uint32_t)frame->rsi;
        uint32_t width=(uint32_t)frame->rdx;
        uint32_t height=(uint32_t)frame->r10;
        uint32_t stride=(uint32_t)frame->r8;
        uint64_t pixels=frame->r9;
        uint32_t bytes_pp;
        uint64_t total;
        uint8_t chunk[256];
        uint8_t native[256];
        uint32_t chunk_pixels;
        int failed=0;

        if (!fb_present_active()) {
            /* A degraded serial-only boot has no geometry to validate
             * against; every present fails ENOENT by contract. */
            frame->rax=syscall_error(ZEROOS_ENOENT);
            break;
        }
        if (!display_present_request_valid(info->width,info->height,
                                           info->bpp,info->format,
                                           x,y,width,height,stride)) {
            frame->rax=syscall_error(ZEROOS_EINVAL);
            break;
        }
        bytes_pp=(info->bpp+7U)/8U;
        /* Source contract (audit D-65): always XRGB8888 words (4 bytes per
         * pixel); converted to native per pixel below. */
        total=(uint64_t)(height-1U)*stride+(uint64_t)width*4U;
        if (pixels==0 ||
            !process_address_space_is_user_range(process,pixels,total,0)) {
            frame->rax=syscall_error(ZEROOS_EFAULT);
            break;
        }
        chunk_pixels=(uint32_t)sizeof(chunk)/4U;
        if (chunk_pixels==0) {
            frame->rax=syscall_error(ZEROOS_EINVAL);
            break;
        }
        /* Section P: the present is a GPU command. The core bounds it to one
         * command in flight (-EBUSY for a concurrent present) and fails
         * closed (-EIO) while a previous command is hung; the display
         * service recovers by re-attaching after a kernel-authorised reset. */
        {
            int command_result=fb_present_command_begin();
            if (command_result!=0) {
                frame->rax=syscall_result(command_result);
                break;
            }
        }
        /* Section AF: bracket the scanout copy so the shutdown STOP_DISPLAY
         * phase can report presents a power transition interrupted. */
        fb_present_enter();
        for (uint32_t row=0; row<height && !failed; ++row) {
            uint32_t done=0;
            while (done<width) {
                uint32_t count=width-done<chunk_pixels ?
                               width-done : chunk_pixels;
                uint64_t source=pixels+(uint64_t)row*stride+
                                (uint64_t)done*4U;
                if (copy_from_user(chunk,source,(uint64_t)count*4U)!=0) {
                    frame->rax=syscall_error(ZEROOS_EFAULT);
                    failed=1;
                    break;
                }
                for (uint32_t px=0; px<count; ++px) {
                    uint32_t xrgb=(uint32_t)chunk[px*4U] |
                        ((uint32_t)chunk[px*4U+1U]<<8) |
                        ((uint32_t)chunk[px*4U+2U]<<16) |
                        ((uint32_t)chunk[px*4U+3U]<<24);
                    fb_convert_xrgb_to_native(xrgb,native+px*bytes_pp);
                }
                if (fb_write_pixels(x+done,y+row,count,native)!=0) {
                    frame->rax=syscall_error(ZEROOS_EINVAL);
                    failed=1;
                    break;
                }
                done+=count;
            }
        }
        fb_present_leave();
        fb_present_command_end(!failed);
        if (!failed) {
            frame->rax=0;
            /* First full-width band at the top row: userspace owns the
             * panel now, so the serial console mirror must stop drawing
             * boot text over the desktop (audit D-66). */
            if (x==0 && y==0 && width==info->width)
                fb_mark_desktop_owned();
        }
        break;
    }
    case ZEROOS_SYS_INPUT_POLL: {
        struct zeroos_input_event event;
        int result;
        if (access_session_cap(process,ZEROOS_SESSION_CAP_DISPLAY)!=0) {
            frame->rax=syscall_error(ZEROOS_EPERM);
            break;
        }
        if (frame->rdi==0 ||
            !process_address_space_is_user_range(process,frame->rdi,
                                                 sizeof(event),1)) {
            frame->rax=syscall_error(ZEROOS_EFAULT);
            break;
        }
        result=input_poll(&event);
        if (result==0 && copy_to_user(frame->rdi,&event,sizeof(event))!=0)
            frame->rax=syscall_error(ZEROOS_EFAULT);
        else
            frame->rax=syscall_result(result);
        break;
    }
    case ZEROOS_SYS_INPUT_WAIT: {
        struct zeroos_input_event event;
        int result;
        if (access_session_cap(process,ZEROOS_SESSION_CAP_DISPLAY)!=0) {
            frame->rax=syscall_error(ZEROOS_EPERM);
            break;
        }
        if (frame->rdi==0 ||
            !process_address_space_is_user_range(process,frame->rdi,
                                                 sizeof(event),1)) {
            frame->rax=syscall_error(ZEROOS_EFAULT);
            break;
        }
        result=input_wait(&event,frame->rsi,frame->rdx);
        if (result==0 && copy_to_user(frame->rdi,&event,sizeof(event))!=0)
            frame->rax=syscall_error(ZEROOS_EFAULT);
        else
            frame->rax=syscall_result(result);
        break;
    }
    case ZEROOS_SYS_PCI_LIST: {
        /* Read-only snapshot of the devices pci_init() enumerated at boot.
         * The destination range is validated once up front, then every entry
         * is copied individually through the bounds-checked primitive. */
        struct zeroos_pci_device_info info;
        uint32_t total=pci_device_count();
        uint64_t count=frame->rsi<total?frame->rsi:total;
        uint64_t i=0;
        int fault=0;

        if (count!=0 &&
            !process_address_space_is_user_range(process,frame->rdi,
                                                 count*sizeof(info),1)) {
            frame->rax=syscall_error(ZEROOS_EFAULT);
            break;
        }
        for (i=0;i<count;++i) {
            const struct pci_device *device=pci_device_at((uint32_t)i);
            uint32_t bar;

            if (device==0) {
                fault=1;
                break;
            }
            info=(struct zeroos_pci_device_info){0};
            info.bus=device->bus;
            info.slot=device->slot;
            info.function=device->function;
            info.revision=device->revision;
            info.vendor=device->vendor;
            info.device=device->device;
            info.class_code=device->class_code;
            info.subclass=device->subclass;
            info.prog_if=device->prog_if;
            info.header_type=device->header_type;
            for (bar=0;bar<6;++bar) {
                info.bar_base[bar]=device->bars[bar].present?
                                   device->bars[bar].base:0U;
                info.bar_size[bar]=device->bars[bar].present?
                                   device->bars[bar].size:0U;
            }
            if (copy_to_user(frame->rdi+i*sizeof(info),&info,sizeof(info))!=0) {
                fault=1;
                break;
            }
        }
        frame->rax=fault?syscall_error(ZEROOS_EFAULT):syscall_result((int)i);
        break;
    }
    case ZEROOS_SYS_POWER: {
        /* action: 0 = power off (ACPI S5), 1 = reboot, 2 = capability query.
         * A transition quiesces storage and halts; it returns only when the
         * request was refused. Only uid 0 may request a transition; the
         * capability query is unprivileged. */
        int result;
        if (frame->rdi==ZEROOS_POWER_ACTION_STATUS) {
            frame->rax=syscall_result(power_shutdown(ZEROOS_POWER_ACTION_STATUS));
            break;
        }
        /* Privileged-service exposure (Section K): a machine power transition
         * is a privileged operation. It requires root AND, for a process bound
         * to a login session, the POWER capability; an unbound kernel/boot
         * process keeps its historical access. */
        if (process->uid!=0 ||
            access_session_cap(process,ZEROOS_SESSION_CAP_POWER)!=0) {
            frame->rax=syscall_error(ZEROOS_EPERM);
            break;
        }
        if (frame->rdi!=ZEROOS_POWER_ACTION_POWEROFF &&
            frame->rdi!=ZEROOS_POWER_ACTION_REBOOT) {
            frame->rax=syscall_error(ZEROOS_EINVAL);
            break;
        }
        result=power_shutdown((uint32_t)frame->rdi);
        frame->rax=syscall_result(result);
        break;
    }
    case ZEROOS_SYS_RANDOM:
        frame->rax=syscall_random(frame,process);
        break;
    case ZEROOS_SYS_CLOCK:
        frame->rax=syscall_clock(frame,process);
        break;
    case ZEROOS_SYS_SOCKET_BIND:
    case ZEROOS_SYS_SOCKET_SEND:
    case ZEROOS_SYS_SOCKET_RECEIVE:
    case ZEROOS_SYS_SOCKET_CLOSE:
        frame->rax=syscall_socket(frame,process);
        break;
    case ZEROOS_SYS_SESSION_OPEN: {
        char name[ZEROOS_ACCESS_SESSION_NAME_MAX];
        uint64_t handle=0;
        int result;
        if (frame->rdi==0 || frame->rsi==0 ||
            frame->rsi>ZEROOS_ACCESS_SESSION_NAME_MAX) {
            frame->rax=syscall_error(ZEROOS_EINVAL);
            break;
        }
        if (!process_address_space_is_user_range(process,frame->rdi,
                                                 frame->rsi,0)) {
            frame->rax=syscall_error(ZEROOS_EFAULT);
            break;
        }
        if (copy_from_user(name,frame->rdi,frame->rsi)!=0) {
            frame->rax=syscall_error(ZEROOS_EFAULT);
            break;
        }
        if (frame->r9==0 ||
            !process_address_space_is_user_range(process,frame->r9,
                                                 sizeof(handle),1)) {
            frame->rax=syscall_error(ZEROOS_EFAULT);
            break;
        }
        if (frame->rdx>0xffffffffULL || frame->r10>0xffffffffULL) {
            frame->rax=syscall_error(ZEROOS_EINVAL);
            break;
        }
        /* rdi=name, rsi=name_len, rdx=uid, r10=gid, r8=capabilities,
         * r9=handle_out. */
        result=access_session_open(process,name,(uint32_t)frame->rsi,
                                   (uint32_t)frame->rdx,(uint32_t)frame->r10,
                                   frame->r8,&handle);
        if (result==0 && copy_to_user(frame->r9,&handle,sizeof(handle))!=0)
            result=-ZEROOS_EFAULT;
        frame->rax=syscall_result(result);
        break;
    }
    case ZEROOS_SYS_SESSION_CTL:
        frame->rax=syscall_result(access_session_ctl(process,frame->rdi,
                                                     (uint32_t)frame->rsi));
        break;
    case ZEROOS_SYS_IPC_PEER_INFO: {
        /* Authenticated sender identity of the next queued message (Section K):
         * the kernel stamped it at send time, so a receiver can tell who a
         * message really came from rather than trusting its payload. */
        struct zeroos_ipc_sender_info info;
        int result;
        if (access_session_cap(process,ZEROOS_SESSION_CAP_IPC)!=0) {
            frame->rax=syscall_error(ZEROOS_EPERM);
            break;
        }
        if (frame->rdi==0 || frame->rsi<sizeof(info) ||
            !process_address_space_is_user_range(process,frame->rdi,
                                                 sizeof(info),1)) {
            frame->rax=syscall_error(ZEROOS_EFAULT);
            break;
        }
        result=ipc_peek_sender(process,frame->rdx,&info);
        if (result<0)
            frame->rax=syscall_result(result);
        else if (copy_to_user(frame->rdi,&info,sizeof(info))!=0)
            frame->rax=syscall_error(ZEROOS_EFAULT);
        else
            frame->rax=0;
        break;
    }
    case ZEROOS_SYS_SESSION_INFO: {
        struct zeroos_session_info info;
        if (frame->rdi==0 || frame->rsi<sizeof(info) ||
            !process_address_space_is_user_range(process,frame->rdi,
                                                 sizeof(info),1)) {
            frame->rax=syscall_error(ZEROOS_EFAULT);
            break;
        }
        if (access_session_info(process,&info)!=0) {
            frame->rax=syscall_error(ZEROOS_EBADF);
            break;
        }
        frame->rax=copy_to_user(frame->rdi,&info,sizeof(info))!=0 ?
                   syscall_error(ZEROOS_EFAULT) : 0;
        break;
    }
    case ZEROOS_SYS_PROC_ACCOUNT: {
        /* Section G: snapshot the caller's (or a same-uid target's) resource
         * accounting. Never exposes another user's usage; pid 0 is self. */
        struct zeroos_proc_account info;
        struct process *target=process;
        if (frame->rdi!=0) {
            if (process->uid!=0) {
                frame->rax=syscall_error(ZEROOS_EPERM);
                break;
            }
            struct process *found=process_lookup(frame->rdi);
            if (!found) {
                frame->rax=syscall_error(ZEROOS_ENOENT);
                break;
            }
            target=found;
        }
        if (frame->rsi==0 || frame->rdx<sizeof(info) ||
            !process_address_space_is_user_range(process,frame->rsi,
                                                 sizeof(info),1) ||
            !process_address_space_is_user_range(process,frame->rsi,
                                                 sizeof(info),0)) {
            frame->rax=syscall_error(ZEROOS_EFAULT);
            break;
        }
        memset(&info,0,sizeof(info));
        info.pid=target->pid;
        info.cpu_ticks=process_account_get(target,PROC_ACCT_CPU_TICKS);
        info.resident_pages=process_account_get(target,
                                                PROC_ACCT_RESIDENT_PAGES);
        info.open_fds=process_account_get(target,PROC_ACCT_OPEN_FDS);
        info.ipc_handles=process_account_get(target,PROC_ACCT_IPC_HANDLES);
        info.shm_handles=process_account_get(target,PROC_ACCT_SHM_HANDLES);
        info.children=process_account_get(target,PROC_ACCT_CHILDREN);
        info.cpu_tick_limit=process_account_limit(target,
                                                  PROC_ACCT_CPU_TICKS);
        if (info.cpu_tick_limit==ZEROOS_ACCT_LIMIT_UNLIMITED)
            info.cpu_tick_limit=0;
        if (copy_to_user(frame->rsi,&info,sizeof(info))!=0)
            frame->rax=syscall_error(ZEROOS_EFAULT);
        else
            frame->rax=0;
        break;
    }
    default:
        if (frame->rax>=ZEROOS_SYS_OPEN && frame->rax<=ZEROOS_SYS_CHOWN) {
            fsyscall_dispatch(frame,process);
            break;
        }
        frame->rax=syscall_error(ZEROOS_ENOSYS);
        break;
    }
}

int syscall_copy_from_user(void *destination, uint64_t source, uint64_t length) {
    return copy_from_user(destination,source,length);
}

int syscall_copy_to_user(uint64_t destination, const void *source, uint64_t length) {
    return copy_to_user(destination,source,length);
}

int syscall_debug_validate(void) {
    struct zeroos_syscall_abi_info info={0};
    if (ZEROOS_SYSCALL_VECTOR<32 || ZEROOS_SYSCALL_VECTOR>=256 ||
        ZEROOS_SYSCALL_ABI_VERSION_MAJOR==0 ||
        ZEROOS_SYSCALL_ABI_VERSION_MINOR==0 ||
        ZEROOS_SYSCALL_ABI_MAJOR(ZEROOS_SYSCALL_ABI_VERSION)!=
            ZEROOS_SYSCALL_ABI_VERSION_MAJOR ||
        sizeof(info)!=24U || abi_policy_self_test()!=0 ||
        ZEROOS_SYSCALL_MAX_TRANSFER==0 ||
        ZEROOS_SYS_SHM_CLOSE+1U!=ZEROOS_SYS_OPEN ||
        ZEROOS_SYS_CHOWN+1U!=ZEROOS_SYS_DISPLAY_INFO ||
        ZEROOS_SYS_DISPLAY_INFO+1U!=ZEROOS_SYS_DISPLAY_PRESENT ||
        ZEROOS_SYS_DISPLAY_PRESENT+1U!=ZEROOS_SYS_INPUT_POLL ||
        ZEROOS_SYS_INPUT_POLL+1U!=ZEROOS_SYS_INPUT_WAIT ||
        ZEROOS_SYS_INPUT_WAIT+1U!=ZEROOS_SYS_PCI_LIST ||
        ZEROOS_SYS_PCI_LIST+1U!=ZEROOS_SYS_POWER ||
        ZEROOS_SYS_POWER+1U!=ZEROOS_SYS_RANDOM ||
        ZEROOS_SYS_RANDOM+1U!=ZEROOS_SYS_CLOCK ||
        ZEROOS_SYS_CLOCK+1U!=ZEROOS_SYS_SOCKET_BIND ||
        ZEROOS_SYS_SOCKET_BIND+1U!=ZEROOS_SYS_SOCKET_SEND ||
        ZEROOS_SYS_SOCKET_SEND+1U!=ZEROOS_SYS_SOCKET_RECEIVE ||
        ZEROOS_SYS_SOCKET_RECEIVE+1U!=ZEROOS_SYS_SOCKET_CLOSE ||
        ZEROOS_SYS_SOCKET_CLOSE+1U!=ZEROOS_SYS_SESSION_OPEN ||
        ZEROOS_SYS_SESSION_OPEN+1U!=ZEROOS_SYS_SESSION_CTL ||
        ZEROOS_SYS_SESSION_CTL+1U!=ZEROOS_SYS_SESSION_INFO ||
        ZEROOS_SYS_SESSION_INFO+1U!=ZEROOS_SYS_IPC_PEER_INFO ||
        ZEROOS_SYS_IPC_PEER_INFO+1U!=ZEROOS_SYS_PROC_ACCOUNT ||
        ZEROOS_SYS_PROC_ACCOUNT+1U!=ZEROOS_SYS_MAX)
        return -1;
    return 0;
}
