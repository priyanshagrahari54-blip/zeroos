#include "user.h"
#include "elf.h"
#include "exec.h"
#include "memory.h"
#include "process.h"
#include "thread.h"
#include "task.h"
#include "timer.h"
#include "scheduler.h"
#include "sync.h"
#include "vmm.h"
#include "syscall.h"
#include "ipc.h"
#include "shmem.h"
#include "fb.h"
#include "kstring.h"

extern void serial_write_public(const char *text);
extern void zeroos_user_enter(uint64_t entry, uint64_t stack);

static struct process *init_process;
static struct thread *init_thread;
static struct process *service_process;
static struct thread *service_thread;
static struct process *service_controller;
static zeroos_ipc_handle_t service_controller_handle;
static struct process *manager_process;
static struct thread *manager_thread;
static struct process *manager_controller;
static zeroos_ipc_handle_t manager_shutdown_signal;
static zeroos_ipc_handle_t manager_shutdown_wait;
static uint8_t manager_started;
static uint8_t manager_shutdown_sent;
static uint8_t manager_reaped;
static zeroos_ipc_handle_t service_controller_peer;
static uint64_t service_attempt;
static uint64_t service_expected_length;
static uint64_t service_request_length;
static uint8_t service_request_sent;
static uint8_t service_started;
static uint8_t service_recovered;
static uint8_t userspace_initialized;
static uint8_t init_started;
static uint8_t init_reaped;
static struct atomic_u64 event_probe_state;
static struct process *event_probe_process;
static zeroos_ipc_handle_t event_probe_signal;
static zeroos_ipc_handle_t event_probe_wait;
static struct atomic_u64 ipc_close_probe_state;
static struct process *ipc_close_probe_process;
static zeroos_ipc_handle_t ipc_close_probe_signal;
static zeroos_ipc_handle_t ipc_close_probe_wait;
static struct atomic_u64 ipc_send_probe_state;
static struct process *ipc_send_probe_process;
static zeroos_ipc_handle_t ipc_send_probe_signal;
static zeroos_ipc_handle_t ipc_send_probe_wait;
static struct atomic_u64 ipc_pipe_probe_state;
static struct atomic_u64 ipc_pipe_probe_release;
static struct process *ipc_pipe_probe_process;
static zeroos_ipc_handle_t ipc_pipe_probe_writer;
static zeroos_ipc_handle_t ipc_pipe_probe_reader;
/* Stage 2 FR-USP-11: concurrent producer/consumer integrity stress. */
#define ZEROOS_STAGE2_MPROC_BYTES 1024ULL
static struct process *ipc_mproc_process;
static zeroos_ipc_handle_t ipc_mproc_writer;
static zeroos_ipc_handle_t ipc_mproc_reader;
static struct atomic_u64 ipc_mproc_state[2];
static struct atomic_u64 ipc_mproc_release;
/* Stage 2 FR-USP-11: close-during-blocked and timeout-vs-wake races. */
static struct process *ipc_race_process;
static zeroos_ipc_handle_t ipc_race_local;
static zeroos_ipc_handle_t ipc_race_peer;
static struct atomic_u64 ipc_race_state;
static uint64_t ipc_race_sleep_ticks;
static struct atomic_u64 ipc_race_release;
/* Stage 2 FR-USP-15: event signal/wait exact accounting + wake/timeout race. */
static struct process *ipc_evacc_process;
static zeroos_ipc_handle_t ipc_evacc_signal;
static zeroos_ipc_handle_t ipc_evacc_wait;
static struct atomic_u64 ipc_evacc_count;
static struct atomic_u64 ipc_evacc_state;
static struct process *ipc_evtmr_process;
static zeroos_ipc_handle_t ipc_evtmr_signal;
static zeroos_ipc_handle_t ipc_evtmr_wait;
static struct atomic_u64 ipc_evtmr_state;
static void userspace_write_decimal(uint64_t value);

static const char init_message[]=
    "ZEROOS: userspace init syscall path passed.\n";

#define INIT_ELF_DATA_OFFSET 0x1000ULL
#define INIT_ELF_ENTRY_OFFSET 0x100ULL
#define INIT_ELF_CHILD_FILE_OFFSET 0x2000ULL
#define INIT_ELF_STATUS_OFFSET 0x4000ULL
#define INIT_ELF_EVENT_OFFSET 0x3000ULL
#define INIT_ELF_PIPE_BUFFER_OFFSET 0x3200ULL
#define INIT_ELF_PIPE_LENGTH_OFFSET 0x3300ULL
#define INIT_ELF_ABI_OFFSET 0x3400ULL
#define INIT_ELF_ARGV_OFFSET 0x3600ULL
#define INIT_ELF_ENVP_OFFSET 0x3620ULL
#define INIT_ELF_ARG0_OFFSET 0x3640ULL
#define INIT_ELF_ARG1_OFFSET 0x3660ULL
#define INIT_ELF_ENV0_OFFSET 0x3680ULL
/* Stage 5A present-probe payload: native-format 4x4 pattern plus the
 * DISPLAY_INFO record the probe reads back; both live in the init data
 * segment below the status word. */
#define INIT_ELF_PRESENT_OFFSET 0x3800ULL
#define INIT_ELF_DISPLAY_INFO_OFFSET 0x3840ULL
/* Input probe event record (struct zeroos_input_event) lands after the
 * display-info record in the same data page. */
#define INIT_ELF_INPUT_EVENT_OFFSET 0x3870ULL
#define INIT_ELF_DATA_FILE_END (INIT_ELF_STATUS_OFFSET+sizeof(uint64_t))
#define INIT_ELF_DATA_MEMORY_SIZE ((INIT_ELF_DATA_FILE_END-INIT_ELF_DATA_OFFSET+\
                                    VMM_PAGE_SIZE-1ULL)&~(VMM_PAGE_SIZE-1ULL))
#define INIT_ELF_IMAGE_SIZE INIT_ELF_DATA_FILE_END
static uint8_t init_elf_image[INIT_ELF_IMAGE_SIZE];

static const char init_child_message[]=
    "ZEROOS: spawned child argv/envp runtime path passed.\n";
static const char init_child_argument_zero[]="zeroos-child";
static const char init_child_argument_one[]="hello";
static const char init_child_environment_zero[]="ZEROOS_MODE=production";

#define INIT_CHILD_ELF_DATA_OFFSET 0x1000ULL
#define INIT_CHILD_ELF_ENTRY_OFFSET 0x100ULL
#define INIT_CHILD_ELF_IMAGE_SIZE \
    (INIT_CHILD_ELF_DATA_OFFSET+sizeof(init_child_message)-1U)
static uint8_t init_child_elf_image[INIT_CHILD_ELF_IMAGE_SIZE];

#define SERVICE_ELF_DATA_OFFSET 0x1000ULL
#define SERVICE_ELF_ENTRY_OFFSET 0x100ULL
#define SERVICE_ELF_IMAGE_SIZE (SERVICE_ELF_DATA_OFFSET+256U)
static uint8_t service_elf_image[SERVICE_ELF_IMAGE_SIZE];

static const char service_message_one[]=
    "ZEROOS: isolated service IPC attempt one.\n";
static const char service_message_two[]=
    "ZEROOS: isolated service IPC attempt two.\n";
static const char service_request_one[]=
    "ZEROOS: service manager request one.\n";
static const char service_request_two[]=
    "ZEROOS: service manager request two.\n";

#define SERVICE_ACK_OFFSET 0x80ULL
#define SERVICE_RECEIVE_LENGTH_OFFSET 0x100ULL

#define MANAGER_ELF_DATA_OFFSET 0x1000ULL
#define MANAGER_ELF_ENTRY_OFFSET 0x100ULL
#define MANAGER_WORKER_FILE_OFFSET 0x2000ULL
#define MANAGER_WORKER_DATA_OFFSET 0x1000ULL
#define MANAGER_WORKER_STATUS_OFFSET 0x80ULL
#define MANAGER_STATUS_OFFSET 0x180ULL
#define MANAGER_SUCCESS_OFFSET 0x200ULL
#define MANAGER_SHUTDOWN_HANDLE_OFFSET 0x300ULL
#define MANAGER_DATA_FILE_END 0x4000ULL
#define MANAGER_ELF_DATA_MEMORY_SIZE \
    ((MANAGER_DATA_FILE_END-MANAGER_ELF_DATA_OFFSET+VMM_PAGE_SIZE-1ULL)&~(VMM_PAGE_SIZE-1ULL))
#define MANAGER_ELF_IMAGE_SIZE MANAGER_DATA_FILE_END
#define MANAGER_WORKER_ELF_IMAGE_SIZE (MANAGER_WORKER_DATA_OFFSET+0x81ULL)
static uint8_t manager_elf_image[MANAGER_ELF_IMAGE_SIZE];
static uint8_t manager_worker_elf_image[MANAGER_WORKER_ELF_IMAGE_SIZE];

static const char manager_message[]=
    "ZEROOS: userspace service manager entered Ring 3.\n";
static const char manager_success_message[]=
    "ZEROOS: userspace service manager dependency/restart lifecycle passed.\n";
static const char manager_worker_message[]=
    "ZEROOS: isolated manager worker executed.\n";

static void put_u32(uint8_t *buffer, uint32_t value) {
    buffer[0]=(uint8_t)value;
    buffer[1]=(uint8_t)(value>>8);
    buffer[2]=(uint8_t)(value>>16);
    buffer[3]=(uint8_t)(value>>24);
}

static void put_u64(uint8_t *buffer, uint64_t value) {
    for (uint32_t i=0; i<8; ++i)
        buffer[i]=(uint8_t)(value>>(i*8U));
}

static uint64_t build_child_code(uint8_t *code) {
    uint64_t offset=0;
    uint64_t failure_jumps[8];
    uint32_t failure_jump_count=0;
    uint64_t failure_label;

    /* Validate the initial process stack before producing the success marker.
     * This turns argv/envp construction into an executing contract rather than
     * merely a loader-side memory-layout claim. */
    code[offset++]=0x48; code[offset++]=0x83; code[offset++]=0x3c;
    code[offset++]=0x24; code[offset++]=2;
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x75; code[offset++]=0;
    code[offset++]=0x48; code[offset++]=0x83; code[offset++]=0x7c;
    code[offset++]=0x24; code[offset++]=0x18; code[offset++]=0;
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x75; code[offset++]=0;
    code[offset++]=0x48; code[offset++]=0x83; code[offset++]=0x7c;
    code[offset++]=0x24; code[offset++]=0x28; code[offset++]=0;
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x75; code[offset++]=0;

    code[offset++]=0x48; code[offset++]=0x8b; code[offset++]=0x5c;
    code[offset++]=0x24; code[offset++]=8;
    code[offset++]=0x80; code[offset++]=0x3b; code[offset++]=(uint8_t)'z';
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x75; code[offset++]=0;
    code[offset++]=0x48; code[offset++]=0x8b; code[offset++]=0x5c;
    code[offset++]=0x24; code[offset++]=16;
    code[offset++]=0x80; code[offset++]=0x3b; code[offset++]=(uint8_t)'h';
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x75; code[offset++]=0;
    code[offset++]=0x48; code[offset++]=0x8b; code[offset++]=0x5c;
    code[offset++]=0x24; code[offset++]=32;
    code[offset++]=0x80; code[offset++]=0x3b; code[offset++]=(uint8_t)'Z';
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x75; code[offset++]=0;

    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_WRITE); offset+=4;
    code[offset++]=0xbf; put_u32(&code[offset],1); offset+=4;
    code[offset++]=0x48; code[offset++]=0xbe;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE); offset+=8;
    code[offset++]=0xba;
    put_u32(&code[offset],(uint32_t)(sizeof(init_child_message)-1U)); offset+=4;
    code[offset++]=0xcd; code[offset++]=0x80;
    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_EXIT); offset+=4;
    code[offset++]=0xbf; put_u32(&code[offset],0); offset+=4;
    code[offset++]=0xcd; code[offset++]=0x80;
    code[offset++]=0xf4;

    failure_label=offset;
    for (uint32_t i=0; i<failure_jump_count; ++i)
        code[failure_jumps[i]+1]=(uint8_t)(failure_label-(failure_jumps[i]+2ULL));
    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_EXIT); offset+=4;
    code[offset++]=0xbf; put_u32(&code[offset],10); offset+=4;
    code[offset++]=0xcd; code[offset++]=0x80;
    code[offset++]=0xf4;
    return offset;
}

static uint64_t build_child_elf(void) {
    struct zeroos_elf64_ehdr *header=
        (struct zeroos_elf64_ehdr *)(uint64_t)init_child_elf_image;
    struct zeroos_elf64_phdr *code_segment=
        (struct zeroos_elf64_phdr *)(uint64_t)(init_child_elf_image+sizeof(*header));
    struct zeroos_elf64_phdr *data_segment=code_segment+1;
    for (uint64_t i=0; i<sizeof(init_child_elf_image); ++i)
        init_child_elf_image[i]=0;

    header->ident[0]=0x7f;
    header->ident[1]='E';
    header->ident[2]='L';
    header->ident[3]='F';
    header->ident[4]=2;
    header->ident[5]=1;
    header->ident[6]=1;
    header->type=ZEROOS_ELF_ET_EXEC;
    header->machine=ZEROOS_ELF_EM_X86_64;
    header->version=1;
    header->entry=ZEROOS_USER_CODE_BASE+INIT_CHILD_ELF_ENTRY_OFFSET;
    header->phoff=sizeof(*header);
    header->ehsize=sizeof(*header);
    header->phentsize=sizeof(*code_segment);
    header->phnum=2;

    code_segment->type=ZEROOS_ELF_PT_LOAD;
    code_segment->flags=ZEROOS_ELF_PF_R|ZEROOS_ELF_PF_X;
    code_segment->offset=0;
    code_segment->virtual_address=ZEROOS_USER_CODE_BASE;
    code_segment->file_size=VMM_PAGE_SIZE;
    code_segment->memory_size=VMM_PAGE_SIZE;
    code_segment->alignment=VMM_PAGE_SIZE;

    data_segment->type=ZEROOS_ELF_PT_LOAD;
    data_segment->flags=ZEROOS_ELF_PF_R|ZEROOS_ELF_PF_W;
    data_segment->offset=INIT_CHILD_ELF_DATA_OFFSET;
    data_segment->virtual_address=ZEROOS_USER_DATA_BASE;
    data_segment->file_size=sizeof(init_child_message)-1U;
    data_segment->memory_size=VMM_PAGE_SIZE;
    data_segment->alignment=VMM_PAGE_SIZE;

    (void)build_child_code(init_child_elf_image+INIT_CHILD_ELF_ENTRY_OFFSET);
    for (uint64_t i=0; i<sizeof(init_child_message)-1U; ++i)
        init_child_elf_image[INIT_CHILD_ELF_DATA_OFFSET+i]=
            (uint8_t)init_child_message[i];
    return INIT_CHILD_ELF_IMAGE_SIZE;
}

/* A deliberately tiny statically linked init image. It is represented as a
 * real ET_EXEC ELF object so every boot exercises the same loader checks that
 * later service binaries will use. */
#define INIT_FAILURE_STATUS_BASE 16U

static uint64_t build_init_code(uint8_t *code) {
    uint64_t offset=0;
    uint64_t failure_jumps[32];
    uint32_t failure_jump_count=0;

    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_WRITE); offset+=4;
    code[offset++]=0xbf; put_u32(&code[offset],1); offset+=4;
    code[offset++]=0x48; code[offset++]=0xbe;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE); offset+=8;
    code[offset++]=0xba;
    put_u32(&code[offset],(uint32_t)(sizeof(init_message)-1U)); offset+=4;
    code[offset++]=0xcd; code[offset++]=0x80;

    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_ABI_INFO); offset+=4;
    code[offset++]=0x48; code[offset++]=0xbf;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE+
            (INIT_ELF_ABI_OFFSET-INIT_ELF_DATA_OFFSET)); offset+=8;
    code[offset++]=0xbe; put_u32(&code[offset],24); offset+=4;
    code[offset++]=0xcd; code[offset++]=0x80;
    code[offset++]=0x48; code[offset++]=0x85; code[offset++]=0xc0;
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x0f; code[offset++]=0x88;
    put_u32(&code[offset],0); offset+=4;

    /*
     * Stage 5A pixel-mapping probes. The live/degraded branch is decided
     * when the image is built: on a live scanout the positive present must
     * return 0 and the negative probes must fail with their exact errors
     * (EINVAL for out-of-bounds/undersized-stride, EFAULT for unmapped or
     * null pixel pointers); on a degraded serial-only boot every present
     * must fail ENOENT. DISPLAY_INFO itself always succeeds.
     */
    {
        const struct zeroos_display_info *display=fb_display_info();
        int display_live=(display->flags & ZEROOS_DISPLAY_FLAG_PRESENT) &&
                         display->width>=FB_PRESENT_PROBE_W &&
                         display->height>=FB_PRESENT_PROBE_H;
        uint32_t bytes_pp=display_live ? (display->bpp+7U)/8U : 4U;
        uint32_t present_stride=FB_PRESENT_PROBE_W*bytes_pp;
        uint64_t present_pixels=ZEROOS_USER_DATA_BASE+
            (INIT_ELF_PRESENT_OFFSET-INIT_ELF_DATA_OFFSET);
        uint64_t display_info_ptr=ZEROOS_USER_DATA_BASE+
            (INIT_ELF_DISPLAY_INFO_OFFSET-INIT_ELF_DATA_OFFSET);

        code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_DISPLAY_INFO); offset+=4;
        code[offset++]=0x48; code[offset++]=0xbf;
        put_u64(&code[offset],display_info_ptr); offset+=8;
        code[offset++]=0xbe;
        put_u32(&code[offset],(uint32_t)sizeof(*display)); offset+=4;
        code[offset++]=0xcd; code[offset++]=0x80;
        code[offset++]=0x48; code[offset++]=0x85; code[offset++]=0xc0;
        failure_jumps[failure_jump_count++]=offset;
        code[offset++]=0x0f; code[offset++]=0x85;
        put_u32(&code[offset],0); offset+=4;

        /* DISPLAY_PRESENT (0,0,4,4,stride,pixels): 0 when live, -ENOENT
         * when degraded. */
        code[offset++]=0xb8;
        put_u32(&code[offset],ZEROOS_SYS_DISPLAY_PRESENT); offset+=4;
        code[offset++]=0x31; code[offset++]=0xff;
        code[offset++]=0x31; code[offset++]=0xf6;
        code[offset++]=0xba;
        put_u32(&code[offset],FB_PRESENT_PROBE_W); offset+=4;
        code[offset++]=0x41; code[offset++]=0xba;
        put_u32(&code[offset],FB_PRESENT_PROBE_H); offset+=4;
        code[offset++]=0x41; code[offset++]=0xb8;
        put_u32(&code[offset],present_stride); offset+=4;
        code[offset++]=0x49; code[offset++]=0xb9;
        put_u64(&code[offset],present_pixels); offset+=8;
        code[offset++]=0xcd; code[offset++]=0x80;
        if (display_live) {
            code[offset++]=0x48; code[offset++]=0x85; code[offset++]=0xc0;
        } else {
            /* cmp rax,-2 : degraded boots must fail ENOENT exactly. */
            code[offset++]=0x48; code[offset++]=0x83;
            code[offset++]=0xf8; code[offset++]=0xfe;
        }
        failure_jumps[failure_jump_count++]=offset;
        code[offset++]=0x0f; code[offset++]=0x85;
        put_u32(&code[offset],0); offset+=4;

        if (display_live) {
            /* Out-of-bounds origin: x+width exceeds the scanout. */
            code[offset++]=0xb8;
            put_u32(&code[offset],ZEROOS_SYS_DISPLAY_PRESENT); offset+=4;
            code[offset++]=0xbf;
            put_u32(&code[offset],display->width+64U); offset+=4;
            code[offset++]=0x31; code[offset++]=0xf6;
            code[offset++]=0xba;
            put_u32(&code[offset],FB_PRESENT_PROBE_W); offset+=4;
            code[offset++]=0x41; code[offset++]=0xba;
            put_u32(&code[offset],FB_PRESENT_PROBE_H); offset+=4;
            code[offset++]=0x41; code[offset++]=0xb8;
            put_u32(&code[offset],present_stride); offset+=4;
            code[offset++]=0x49; code[offset++]=0xb9;
            put_u64(&code[offset],present_pixels); offset+=8;
            code[offset++]=0xcd; code[offset++]=0x80;
            /* cmp rax,-22 (EINVAL); jne fail. */
            code[offset++]=0x48; code[offset++]=0x83;
            code[offset++]=0xf8; code[offset++]=0xea;
            failure_jumps[failure_jump_count++]=offset;
            code[offset++]=0x0f; code[offset++]=0x85;
            put_u32(&code[offset],0); offset+=4;

            /* Undersized source stride. */
            code[offset++]=0xb8;
            put_u32(&code[offset],ZEROOS_SYS_DISPLAY_PRESENT); offset+=4;
            code[offset++]=0x31; code[offset++]=0xff;
            code[offset++]=0x31; code[offset++]=0xf6;
            code[offset++]=0xba;
            put_u32(&code[offset],FB_PRESENT_PROBE_W); offset+=4;
            code[offset++]=0x41; code[offset++]=0xba;
            put_u32(&code[offset],FB_PRESENT_PROBE_H); offset+=4;
            code[offset++]=0x41; code[offset++]=0xb8;
            put_u32(&code[offset],present_stride-bytes_pp); offset+=4;
            code[offset++]=0x49; code[offset++]=0xb9;
            put_u64(&code[offset],present_pixels); offset+=8;
            code[offset++]=0xcd; code[offset++]=0x80;
            code[offset++]=0x48; code[offset++]=0x83;
            code[offset++]=0xf8; code[offset++]=0xea;
            failure_jumps[failure_jump_count++]=offset;
            code[offset++]=0x0f; code[offset++]=0x85;
            put_u32(&code[offset],0); offset+=4;

            /* Unmapped then null pixel pointer: both EFAULT (-14). */
            code[offset++]=0xb8;
            put_u32(&code[offset],ZEROOS_SYS_DISPLAY_PRESENT); offset+=4;
            code[offset++]=0x31; code[offset++]=0xff;
            code[offset++]=0x31; code[offset++]=0xf6;
            code[offset++]=0xba;
            put_u32(&code[offset],FB_PRESENT_PROBE_W); offset+=4;
            code[offset++]=0x41; code[offset++]=0xba;
            put_u32(&code[offset],FB_PRESENT_PROBE_H); offset+=4;
            code[offset++]=0x41; code[offset++]=0xb8;
            put_u32(&code[offset],present_stride); offset+=4;
            code[offset++]=0x49; code[offset++]=0xb9;
            put_u64(&code[offset],1); offset+=8;
            code[offset++]=0xcd; code[offset++]=0x80;
            code[offset++]=0x48; code[offset++]=0x83;
            code[offset++]=0xf8; code[offset++]=0xf2;
            failure_jumps[failure_jump_count++]=offset;
            code[offset++]=0x0f; code[offset++]=0x85;
            put_u32(&code[offset],0); offset+=4;

            code[offset++]=0xb8;
            put_u32(&code[offset],ZEROOS_SYS_DISPLAY_PRESENT); offset+=4;
            code[offset++]=0x31; code[offset++]=0xff;
            code[offset++]=0x31; code[offset++]=0xf6;
            code[offset++]=0xba;
            put_u32(&code[offset],FB_PRESENT_PROBE_W); offset+=4;
            code[offset++]=0x41; code[offset++]=0xba;
            put_u32(&code[offset],FB_PRESENT_PROBE_H); offset+=4;
            code[offset++]=0x41; code[offset++]=0xb8;
            put_u32(&code[offset],present_stride); offset+=4;
            code[offset++]=0x4d; code[offset++]=0x31; code[offset++]=0xc9;
            code[offset++]=0xcd; code[offset++]=0x80;
            code[offset++]=0x48; code[offset++]=0x83;
            code[offset++]=0xf8; code[offset++]=0xf2;
            failure_jumps[failure_jump_count++]=offset;
            code[offset++]=0x0f; code[offset++]=0x85;
            put_u32(&code[offset],0); offset+=4;
        }
    }

    /*
     * Stage 5A input probes. The queue is certified empty before Ring-3
     * starts (kernel probe consumed, one-shot drain), so POLL and the
     * nonblocking wait must observe -EAGAIN; the timed wait must observe
     * -ETIMEDOUT. All three also accept 0-with-event so a keystroke on
     * real hardware during boot never fails certification — both outcomes
     * are valid contract results. Argument faults must be exact.
     */
    {
        uint64_t input_event_ptr=ZEROOS_USER_DATA_BASE+
            (INIT_ELF_INPUT_EVENT_OFFSET-INIT_ELF_DATA_OFFSET);

        /* INPUT_POLL: expect -EAGAIN (-11) or 0. */
        code[offset++]=0xb8;
        put_u32(&code[offset],ZEROOS_SYS_INPUT_POLL); offset+=4;
        code[offset++]=0x48; code[offset++]=0xbf;
        put_u64(&code[offset],input_event_ptr); offset+=8;
        code[offset++]=0xcd; code[offset++]=0x80;
        /* cmp rax,-11; je accept; test rax,rax; jnz fail. */
        code[offset++]=0x48; code[offset++]=0x83;
        code[offset++]=0xf8; code[offset++]=0xf5;
        code[offset++]=0x74; code[offset++]=0x09;
        code[offset++]=0x48; code[offset++]=0x85;
        code[offset++]=0xc0;
        failure_jumps[failure_jump_count++]=offset;
        code[offset++]=0x0f; code[offset++]=0x85;
        put_u32(&code[offset],0); offset+=4;

        /* INPUT_POLL with an unmapped pointer: exact -EFAULT (-14). */
        code[offset++]=0xb8;
        put_u32(&code[offset],ZEROOS_SYS_INPUT_POLL); offset+=4;
        code[offset++]=0xbf; put_u32(&code[offset],1); offset+=4;
        code[offset++]=0xcd; code[offset++]=0x80;
        code[offset++]=0x48; code[offset++]=0x83;
        code[offset++]=0xf8; code[offset++]=0xf2;
        failure_jumps[failure_jump_count++]=offset;
        code[offset++]=0x0f; code[offset++]=0x85;
        put_u32(&code[offset],0); offset+=4;

        /* INPUT_WAIT nonblocking, empty: -EAGAIN or 0. */
        code[offset++]=0xb8;
        put_u32(&code[offset],ZEROOS_SYS_INPUT_WAIT); offset+=4;
        code[offset++]=0x48; code[offset++]=0xbf;
        put_u64(&code[offset],input_event_ptr); offset+=8;
        code[offset++]=0xbe;
        put_u32(&code[offset],ZEROOS_WAIT_FLAG_NONBLOCK); offset+=4;
        code[offset++]=0x31; code[offset++]=0xd2;
        code[offset++]=0xcd; code[offset++]=0x80;
        code[offset++]=0x48; code[offset++]=0x83;
        code[offset++]=0xf8; code[offset++]=0xf5;
        code[offset++]=0x74; code[offset++]=0x09;
        code[offset++]=0x48; code[offset++]=0x85;
        code[offset++]=0xc0;
        failure_jumps[failure_jump_count++]=offset;
        code[offset++]=0x0f; code[offset++]=0x85;
        put_u32(&code[offset],0); offset+=4;

        /* INPUT_WAIT timed (5 ticks): -ETIMEDOUT (-110) or 0. */
        code[offset++]=0xb8;
        put_u32(&code[offset],ZEROOS_SYS_INPUT_WAIT); offset+=4;
        code[offset++]=0x48; code[offset++]=0xbf;
        put_u64(&code[offset],input_event_ptr); offset+=8;
        code[offset++]=0x31; code[offset++]=0xf6;
        code[offset++]=0xba; put_u32(&code[offset],5); offset+=4;
        code[offset++]=0xcd; code[offset++]=0x80;
        code[offset++]=0x48; code[offset++]=0x83;
        code[offset++]=0xf8; code[offset++]=0x92;
        code[offset++]=0x74; code[offset++]=0x09;
        code[offset++]=0x48; code[offset++]=0x85;
        code[offset++]=0xc0;
        failure_jumps[failure_jump_count++]=offset;
        code[offset++]=0x0f; code[offset++]=0x85;
        put_u32(&code[offset],0); offset+=4;
    }

    /* Negative ABI probes run from Ring 3 and must fail closed without
     * creating a capability, child, or address-space side effect. */
    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_IPC_CREATE); offset+=4;
    code[offset++]=0x48; code[offset++]=0x31; code[offset++]=0xff;
    code[offset++]=0xbe; put_u32(&code[offset],16); offset+=4;
    code[offset++]=0xcd; code[offset++]=0x80;
    code[offset++]=0x48; code[offset++]=0x85; code[offset++]=0xc0;
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x0f; code[offset++]=0x89;
    put_u32(&code[offset],0); offset+=4;

    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_WAIT); offset+=4;
    code[offset++]=0x48; code[offset++]=0x31; code[offset++]=0xff;
    code[offset++]=0x48; code[offset++]=0xbe;
    put_u64(&code[offset],0x100ULL); offset+=8;
    code[offset++]=0x48; code[offset++]=0x31; code[offset++]=0xd2;
    code[offset++]=0x4d; code[offset++]=0x31; code[offset++]=0xd2;
    code[offset++]=0xcd; code[offset++]=0x80;
    code[offset++]=0x48; code[offset++]=0x85; code[offset++]=0xc0;
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x0f; code[offset++]=0x89;
    put_u32(&code[offset],0); offset+=4;

    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_SPAWN); offset+=4;
    code[offset++]=0x48; code[offset++]=0xbf;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE); offset+=8;
    code[offset++]=0xbe;
    put_u32(&code[offset],(uint32_t)(sizeof(init_message)-1U)); offset+=4;
    code[offset++]=0x48; code[offset++]=0x31; code[offset++]=0xd2;
    code[offset++]=0x41; code[offset++]=0xba; put_u32(&code[offset],0); offset+=4;
    code[offset++]=0x4d; code[offset++]=0x31; code[offset++]=0xc0;
    code[offset++]=0x4d; code[offset++]=0x31; code[offset++]=0xc9;
    code[offset++]=0xcd; code[offset++]=0x80;
    code[offset++]=0x48; code[offset++]=0x85; code[offset++]=0xc0;
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x0f; code[offset++]=0x89;
    put_u32(&code[offset],0); offset+=4;

    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_SPAWN); offset+=4;
    code[offset++]=0x48; code[offset++]=0xbf;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE+0x8000ULL); offset+=8;
    code[offset++]=0xbe; put_u32(&code[offset],0x100); offset+=4;
    code[offset++]=0x48; code[offset++]=0x31; code[offset++]=0xd2;
    code[offset++]=0x41; code[offset++]=0xba; put_u32(&code[offset],0); offset+=4;
    code[offset++]=0x4d; code[offset++]=0x31; code[offset++]=0xc0;
    code[offset++]=0x4d; code[offset++]=0x31; code[offset++]=0xc9;
    code[offset++]=0xcd; code[offset++]=0x80;
    code[offset++]=0x48; code[offset++]=0x85; code[offset++]=0xc0;
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x0f; code[offset++]=0x89;
    put_u32(&code[offset],0); offset+=4;

    /* Exercise the dedicated event and bounded record-pipe syscall names
     * before the child-spawn path. Both are built on the same capability and
     * wait/wakeup invariants, but their ABI contracts are independently gated. */
    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_EVENT_CREATE); offset+=4;
    code[offset++]=0x48; code[offset++]=0xbf;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE+
            (INIT_ELF_EVENT_OFFSET-INIT_ELF_DATA_OFFSET)); offset+=8;
    code[offset++]=0xbe; put_u32(&code[offset],16); offset+=4;
    code[offset++]=0xcd; code[offset++]=0x80;
    code[offset++]=0x48; code[offset++]=0x85; code[offset++]=0xc0;
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x0f; code[offset++]=0x88;
    put_u32(&code[offset],0); offset+=4;

    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_EVENT_SIGNAL); offset+=4;
    code[offset++]=0x48; code[offset++]=0xbf;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE+
            (INIT_ELF_EVENT_OFFSET-INIT_ELF_DATA_OFFSET)); offset+=8;
    code[offset++]=0x48; code[offset++]=0x8b; code[offset++]=0x3f;
    code[offset++]=0x4d; code[offset++]=0x31; code[offset++]=0xd2;
    code[offset++]=0xcd; code[offset++]=0x80;
    code[offset++]=0x48; code[offset++]=0x83; code[offset++]=0xf8; code[offset++]=1;
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x0f; code[offset++]=0x85;
    put_u32(&code[offset],0); offset+=4;

    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_EVENT_WAIT); offset+=4;
    code[offset++]=0x48; code[offset++]=0xbf;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE+
            (INIT_ELF_EVENT_OFFSET-INIT_ELF_DATA_OFFSET+8ULL)); offset+=8;
    code[offset++]=0x48; code[offset++]=0x8b; code[offset++]=0x3f;
    code[offset++]=0x41; code[offset++]=0xba;
    put_u32(&code[offset],ZEROOS_IPC_FLAG_NONBLOCK); offset+=4;
    code[offset++]=0xcd; code[offset++]=0x80;
    code[offset++]=0x48; code[offset++]=0x83; code[offset++]=0xf8; code[offset++]=1;
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x0f; code[offset++]=0x85;
    put_u32(&code[offset],0); offset+=4;

    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_EVENT_CLOSE); offset+=4;
    code[offset++]=0x48; code[offset++]=0xbf;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE+
            (INIT_ELF_EVENT_OFFSET-INIT_ELF_DATA_OFFSET)); offset+=8;
    code[offset++]=0x48; code[offset++]=0x8b; code[offset++]=0x3f;
    code[offset++]=0xcd; code[offset++]=0x80;
    code[offset++]=0x48; code[offset++]=0x85; code[offset++]=0xc0;
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x0f; code[offset++]=0x88;
    put_u32(&code[offset],0); offset+=4;

    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_EVENT_CLOSE); offset+=4;
    code[offset++]=0x48; code[offset++]=0xbf;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE+
            (INIT_ELF_EVENT_OFFSET-INIT_ELF_DATA_OFFSET+8ULL)); offset+=8;
    code[offset++]=0x48; code[offset++]=0x8b; code[offset++]=0x3f;
    code[offset++]=0xcd; code[offset++]=0x80;
    code[offset++]=0x48; code[offset++]=0x85; code[offset++]=0xc0;
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x0f; code[offset++]=0x88;
    put_u32(&code[offset],0); offset+=4;

    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_PIPE_CREATE); offset+=4;
    code[offset++]=0x48; code[offset++]=0xbf;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE+
            (INIT_ELF_EVENT_OFFSET-INIT_ELF_DATA_OFFSET+16ULL)); offset+=8;
    code[offset++]=0xbe; put_u32(&code[offset],16); offset+=4;
    code[offset++]=0xcd; code[offset++]=0x80;
    code[offset++]=0x48; code[offset++]=0x85; code[offset++]=0xc0;
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x0f; code[offset++]=0x88;
    put_u32(&code[offset],0); offset+=4;

    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_PIPE_WRITE); offset+=4;
    code[offset++]=0x48; code[offset++]=0xbf;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE+
            (INIT_ELF_EVENT_OFFSET-INIT_ELF_DATA_OFFSET+16ULL)); offset+=8;
    code[offset++]=0x48; code[offset++]=0x8b; code[offset++]=0x3f;
    code[offset++]=0x48; code[offset++]=0xbe;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE); offset+=8;
    code[offset++]=0xba;
    put_u32(&code[offset],(uint32_t)(sizeof(init_message)-1U)); offset+=4;
    code[offset++]=0x41; code[offset++]=0xba;
    put_u32(&code[offset],ZEROOS_IPC_FLAG_NONBLOCK); offset+=4;
    code[offset++]=0x4d; code[offset++]=0x31; code[offset++]=0xc9;
    code[offset++]=0xcd; code[offset++]=0x80;
    code[offset++]=0x48; code[offset++]=0x3d;
    put_u32(&code[offset],(uint32_t)(sizeof(init_message)-1U)); offset+=4;
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x0f; code[offset++]=0x85;
    put_u32(&code[offset],0); offset+=4;

    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_PIPE_READ); offset+=4;
    code[offset++]=0x48; code[offset++]=0xbf;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE+
            (INIT_ELF_EVENT_OFFSET-INIT_ELF_DATA_OFFSET+24ULL)); offset+=8;
    code[offset++]=0x48; code[offset++]=0x8b; code[offset++]=0x3f;
    code[offset++]=0x48; code[offset++]=0xbe;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE+
            (INIT_ELF_PIPE_BUFFER_OFFSET-INIT_ELF_DATA_OFFSET)); offset+=8;
    code[offset++]=0xba; put_u32(&code[offset],ZEROOS_IPC_MAX_MESSAGE); offset+=4;
    code[offset++]=0x41; code[offset++]=0xba;
    put_u32(&code[offset],ZEROOS_IPC_FLAG_NONBLOCK); offset+=4;
    code[offset++]=0x49; code[offset++]=0xb8;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE+
            (INIT_ELF_PIPE_LENGTH_OFFSET-INIT_ELF_DATA_OFFSET)); offset+=8;
    code[offset++]=0x4d; code[offset++]=0x31; code[offset++]=0xc9;
    code[offset++]=0xcd; code[offset++]=0x80;
    code[offset++]=0x48; code[offset++]=0x3d;
    put_u32(&code[offset],(uint32_t)(sizeof(init_message)-1U)); offset+=4;
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x0f; code[offset++]=0x85;
    put_u32(&code[offset],0); offset+=4;

    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_IPC_CLOSE); offset+=4;
    code[offset++]=0x48; code[offset++]=0xbf;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE+
            (INIT_ELF_EVENT_OFFSET-INIT_ELF_DATA_OFFSET+16ULL)); offset+=8;
    code[offset++]=0x48; code[offset++]=0x8b; code[offset++]=0x3f;
    code[offset++]=0xcd; code[offset++]=0x80;
    code[offset++]=0x48; code[offset++]=0x85; code[offset++]=0xc0;
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x0f; code[offset++]=0x88;
    put_u32(&code[offset],0); offset+=4;

    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_IPC_CLOSE); offset+=4;
    code[offset++]=0x48; code[offset++]=0xbf;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE+
            (INIT_ELF_EVENT_OFFSET-INIT_ELF_DATA_OFFSET+24ULL)); offset+=8;
    code[offset++]=0x48; code[offset++]=0x8b; code[offset++]=0x3f;
    code[offset++]=0xcd; code[offset++]=0x80;
    code[offset++]=0x48; code[offset++]=0x85; code[offset++]=0xc0;
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x0f; code[offset++]=0x88;
    put_u32(&code[offset],0); offset+=4;

    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_SHM_CREATE); offset+=4;
    code[offset++]=0xbf; put_u32(&code[offset],VMM_PAGE_SIZE); offset+=4;
    code[offset++]=0x48; code[offset++]=0x31; code[offset++]=0xf6;
    code[offset++]=0x48; code[offset++]=0xba;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE+
            (INIT_ELF_EVENT_OFFSET-INIT_ELF_DATA_OFFSET+32ULL)); offset+=8;
    code[offset++]=0xcd; code[offset++]=0x80;
    code[offset++]=0x48; code[offset++]=0x85; code[offset++]=0xc0;
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x0f; code[offset++]=0x88;
    put_u32(&code[offset],0); offset+=4;

    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_SHM_MAP); offset+=4;
    code[offset++]=0x48; code[offset++]=0xbf;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE+
            (INIT_ELF_EVENT_OFFSET-INIT_ELF_DATA_OFFSET+32ULL)); offset+=8;
    code[offset++]=0x48; code[offset++]=0x8b; code[offset++]=0x3f;
    code[offset++]=0x48; code[offset++]=0xbe;
    put_u64(&code[offset],ZEROOS_USER_BASE+0x10000ULL); offset+=8;
    code[offset++]=0xba; put_u32(&code[offset],ZEROOS_SHMEM_MAP_WRITE); offset+=4;
    code[offset++]=0xcd; code[offset++]=0x80;
    code[offset++]=0x48; code[offset++]=0x85; code[offset++]=0xc0;
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x0f; code[offset++]=0x88;
    put_u32(&code[offset],0); offset+=4;
    code[offset++]=0x49; code[offset++]=0x89; code[offset++]=0xc4;

    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_SHM_UNMAP); offset+=4;
    code[offset++]=0x48; code[offset++]=0xbf;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE+
            (INIT_ELF_EVENT_OFFSET-INIT_ELF_DATA_OFFSET+32ULL)); offset+=8;
    code[offset++]=0x48; code[offset++]=0x8b; code[offset++]=0x3f;
    code[offset++]=0x4c; code[offset++]=0x89; code[offset++]=0xe6;
    code[offset++]=0xcd; code[offset++]=0x80;
    code[offset++]=0x48; code[offset++]=0x85; code[offset++]=0xc0;
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x0f; code[offset++]=0x88;
    put_u32(&code[offset],0); offset+=4;

    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_SHM_CLOSE); offset+=4;
    code[offset++]=0x48; code[offset++]=0xbf;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE+
            (INIT_ELF_EVENT_OFFSET-INIT_ELF_DATA_OFFSET+32ULL)); offset+=8;
    code[offset++]=0x48; code[offset++]=0x8b; code[offset++]=0x3f;
    code[offset++]=0xcd; code[offset++]=0x80;
    code[offset++]=0x48; code[offset++]=0x85; code[offset++]=0xc0;
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x0f; code[offset++]=0x88;
    put_u32(&code[offset],0); offset+=4;

    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_SPAWN); offset+=4;
    code[offset++]=0x48; code[offset++]=0xbf;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE+
            (INIT_ELF_CHILD_FILE_OFFSET-INIT_ELF_DATA_OFFSET)); offset+=8;
    code[offset++]=0x48; code[offset++]=0xbe;
    put_u64(&code[offset],INIT_CHILD_ELF_IMAGE_SIZE); offset+=8;
    code[offset++]=0x48; code[offset++]=0xba;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE+
            (INIT_ELF_ARGV_OFFSET-INIT_ELF_DATA_OFFSET)); offset+=8;
    code[offset++]=0x41; code[offset++]=0xba; put_u32(&code[offset],2); offset+=4;
    code[offset++]=0x49; code[offset++]=0xb8;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE+
            (INIT_ELF_ENVP_OFFSET-INIT_ELF_DATA_OFFSET)); offset+=8;
    code[offset++]=0x49; code[offset++]=0xc7; code[offset++]=0xc1; put_u32(&code[offset],1); offset+=4;
    code[offset++]=0xcd; code[offset++]=0x80;
    code[offset++]=0x49; code[offset++]=0x89; code[offset++]=0xc4;

    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_WAIT); offset+=4;
    code[offset++]=0x4c; code[offset++]=0x89; code[offset++]=0xe7;
    code[offset++]=0x48; code[offset++]=0xbe;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE+
            (INIT_ELF_STATUS_OFFSET-INIT_ELF_DATA_OFFSET)); offset+=8;
    code[offset++]=0x48; code[offset++]=0x31; code[offset++]=0xd2;
    code[offset++]=0x4d; code[offset++]=0x31; code[offset++]=0xd2;
    code[offset++]=0xcd; code[offset++]=0x80;
    code[offset++]=0x48; code[offset++]=0x85; code[offset++]=0xc0;
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x0f; code[offset++]=0x88;
    put_u32(&code[offset],0); offset+=4;

    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_EXIT); offset+=4;
    code[offset++]=0xbf; put_u32(&code[offset],0); offset+=4;
    code[offset++]=0xcd; code[offset++]=0x80;
    code[offset++]=0xf4;

    /* Each failed check jumps to its own stub so the exit status identifies
     * both the check and the kernel's answer:
     *   status = ((-rax) & 0xffffff) << 8 | (INIT_FAILURE_STATUS_BASE + i)
     * where i is the check index in emission order and -rax is the errno
     * returned by the failing syscall. Any nonzero status fails the init lifecycle gate.
     * userspace_report_reap_failure() prints it for CI triage. */
    {
        uint64_t stubs[32];
        uint64_t common_exit;
        for (uint32_t i=0; i<failure_jump_count; ++i) {
            stubs[i]=offset;
            code[offset++]=0x89; code[offset++]=0xc7;             /* mov edi,eax */
            code[offset++]=0xf7; code[offset++]=0xdf;             /* neg edi */
            code[offset++]=0xc1; code[offset++]=0xe7; code[offset++]=0x08; /* shl edi,8 */
            code[offset++]=0x81; code[offset++]=0xcf;             /* or edi,imm32 */
            put_u32(&code[offset],INIT_FAILURE_STATUS_BASE+i); offset+=4;
            code[offset++]=0xe9; put_u32(&code[offset],0); offset+=4; /* jmp exit */
        }
        common_exit=offset;
        for (uint32_t i=0; i<failure_jump_count; ++i) {
            put_u32(&code[failure_jumps[i]+2],
                    (uint32_t)(stubs[i]-(failure_jumps[i]+6ULL)));
            put_u32(&code[stubs[i]+14],
                    (uint32_t)(common_exit-(stubs[i]+18ULL)));
        }
        code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_EXIT); offset+=4;
        code[offset++]=0xcd; code[offset++]=0x80;
        code[offset++]=0xf4;
    }
    return offset;
}

static uint64_t build_init_elf(void) {
    struct zeroos_elf64_ehdr *header=
        (struct zeroos_elf64_ehdr *)(uint64_t)init_elf_image;
    struct zeroos_elf64_phdr *code_segment=
        (struct zeroos_elf64_phdr *)(uint64_t)(init_elf_image+sizeof(*header));
    struct zeroos_elf64_phdr *data_segment=code_segment+1;
    uint64_t child_image_size=build_child_elf();
    for (uint64_t i=0; i<sizeof(init_elf_image); ++i)
        init_elf_image[i]=0;

    header->ident[0]=0x7f;
    header->ident[1]='E';
    header->ident[2]='L';
    header->ident[3]='F';
    header->ident[4]=2;
    header->ident[5]=1;
    header->ident[6]=1;
    header->type=ZEROOS_ELF_ET_EXEC;
    header->machine=ZEROOS_ELF_EM_X86_64;
    header->version=1;
    header->entry=ZEROOS_USER_CODE_BASE+INIT_ELF_ENTRY_OFFSET;
    header->phoff=sizeof(*header);
    header->ehsize=sizeof(*header);
    header->phentsize=sizeof(*code_segment);
    header->phnum=2;

    code_segment->type=ZEROOS_ELF_PT_LOAD;
    code_segment->flags=ZEROOS_ELF_PF_R|ZEROOS_ELF_PF_X;
    code_segment->offset=0;
    code_segment->virtual_address=ZEROOS_USER_CODE_BASE;
    code_segment->file_size=VMM_PAGE_SIZE;
    code_segment->memory_size=VMM_PAGE_SIZE;
    code_segment->alignment=VMM_PAGE_SIZE;

    data_segment->type=ZEROOS_ELF_PT_LOAD;
    data_segment->flags=ZEROOS_ELF_PF_R|ZEROOS_ELF_PF_W;
    data_segment->offset=INIT_ELF_DATA_OFFSET;
    data_segment->virtual_address=ZEROOS_USER_DATA_BASE;
    data_segment->file_size=INIT_ELF_IMAGE_SIZE-INIT_ELF_DATA_OFFSET;
    data_segment->memory_size=INIT_ELF_DATA_MEMORY_SIZE;
    data_segment->alignment=VMM_PAGE_SIZE;

    /* The code segment maps VMM_PAGE_SIZE bytes from image offset 0, and
     * the entry point starts at INIT_ELF_ENTRY_OFFSET, so the emitted code
     * must fit in the remainder of that page — not merely "one page". */
    if (build_init_code(init_elf_image+INIT_ELF_ENTRY_OFFSET)>
        VMM_PAGE_SIZE-INIT_ELF_ENTRY_OFFSET) {
        serial_write_public("ZEROOS PANIC: init syscall probe image exceeds one code page.\n");
        return 0;
    }
    for (uint64_t i=0; i<sizeof(init_message)-1U; ++i)
        init_elf_image[INIT_ELF_DATA_OFFSET+i]=(uint8_t)init_message[i];
    /* Preload the present-probe payload in the scanout's native format so
     * the Ring-3 positive probe pushes real bytes through the syscall. */
    if (fb_present_active())
        (void)fb_fill_probe_native(
            &init_elf_image[INIT_ELF_PRESENT_OFFSET],
            INIT_ELF_DISPLAY_INFO_OFFSET-INIT_ELF_PRESENT_OFFSET);
    for (uint64_t i=0; i<child_image_size; ++i)
        init_elf_image[INIT_ELF_CHILD_FILE_OFFSET+i]=init_child_elf_image[i];
    put_u64(&init_elf_image[INIT_ELF_ARGV_OFFSET],
            ZEROOS_USER_DATA_BASE+
            (INIT_ELF_ARG0_OFFSET-INIT_ELF_DATA_OFFSET));
    put_u64(&init_elf_image[INIT_ELF_ARGV_OFFSET+8ULL],
            ZEROOS_USER_DATA_BASE+
            (INIT_ELF_ARG1_OFFSET-INIT_ELF_DATA_OFFSET));
    put_u64(&init_elf_image[INIT_ELF_ARGV_OFFSET+16ULL],0);
    put_u64(&init_elf_image[INIT_ELF_ENVP_OFFSET],
            ZEROOS_USER_DATA_BASE+
            (INIT_ELF_ENV0_OFFSET-INIT_ELF_DATA_OFFSET));
    put_u64(&init_elf_image[INIT_ELF_ENVP_OFFSET+8ULL],0);
    for (uint64_t i=0; i<sizeof(init_child_argument_zero); ++i)
        init_elf_image[INIT_ELF_ARG0_OFFSET+i]=init_child_argument_zero[i];
    for (uint64_t i=0; i<sizeof(init_child_argument_one); ++i)
        init_elf_image[INIT_ELF_ARG1_OFFSET+i]=init_child_argument_one[i];
    for (uint64_t i=0; i<sizeof(init_child_environment_zero); ++i)
        init_elf_image[INIT_ELF_ENV0_OFFSET+i]=init_child_environment_zero[i];
    return INIT_ELF_IMAGE_SIZE;
}

static uint64_t build_manager_worker_code(uint8_t *code) {
    uint64_t offset=0;

    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_WRITE); offset+=4;
    code[offset++]=0xbf; put_u32(&code[offset],1); offset+=4;
    code[offset++]=0x48; code[offset++]=0xbe;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE); offset+=8;
    code[offset++]=0xba;
    put_u32(&code[offset],(uint32_t)(sizeof(manager_worker_message)-1U)); offset+=4;
    code[offset++]=0xcd; code[offset++]=0x80;
    /* Give the manager a scheduling window to enter WAIT while this worker
     * is still live; the parent wake path is therefore exercised as a real
     * block/wake, not only as an already-zombie poll. */
    for (uint32_t i=0; i<3; ++i) {
        code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_YIELD); offset+=4;
        code[offset++]=0xcd; code[offset++]=0x80;
    }
    code[offset++]=0x48; code[offset++]=0xa1;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE+
            MANAGER_WORKER_STATUS_OFFSET); offset+=8;
    code[offset++]=0x48; code[offset++]=0x89; code[offset++]=0xc7;
    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_EXIT); offset+=4;
    code[offset++]=0xcd; code[offset++]=0x80;
    code[offset++]=0xf4;
    return offset;
}

static uint64_t build_manager_worker_elf(void) {
    struct zeroos_elf64_ehdr *header=
        (struct zeroos_elf64_ehdr *)(uint64_t)manager_worker_elf_image;
    struct zeroos_elf64_phdr *code_segment=
        (struct zeroos_elf64_phdr *)(uint64_t)(manager_worker_elf_image+
                                               sizeof(*header));
    struct zeroos_elf64_phdr *data_segment=code_segment+1;
    for (uint64_t i=0; i<sizeof(manager_worker_elf_image); ++i)
        manager_worker_elf_image[i]=0;
    header->ident[0]=0x7f;
    header->ident[1]='E';
    header->ident[2]='L';
    header->ident[3]='F';
    header->ident[4]=2;
    header->ident[5]=1;
    header->ident[6]=1;
    header->type=ZEROOS_ELF_ET_EXEC;
    header->machine=ZEROOS_ELF_EM_X86_64;
    header->version=1;
    header->entry=ZEROOS_USER_CODE_BASE+MANAGER_ELF_ENTRY_OFFSET;
    header->phoff=sizeof(*header);
    header->ehsize=sizeof(*header);
    header->phentsize=sizeof(*code_segment);
    header->phnum=2;
    code_segment->type=ZEROOS_ELF_PT_LOAD;
    code_segment->flags=ZEROOS_ELF_PF_R|ZEROOS_ELF_PF_X;
    code_segment->offset=0;
    code_segment->virtual_address=ZEROOS_USER_CODE_BASE;
    code_segment->file_size=VMM_PAGE_SIZE;
    code_segment->memory_size=VMM_PAGE_SIZE;
    code_segment->alignment=VMM_PAGE_SIZE;
    data_segment->type=ZEROOS_ELF_PT_LOAD;
    data_segment->flags=ZEROOS_ELF_PF_R|ZEROOS_ELF_PF_W;
    data_segment->offset=MANAGER_WORKER_DATA_OFFSET;
    data_segment->virtual_address=ZEROOS_USER_DATA_BASE;
    data_segment->file_size=MANAGER_WORKER_STATUS_OFFSET+1ULL;
    data_segment->memory_size=VMM_PAGE_SIZE;
    data_segment->alignment=VMM_PAGE_SIZE;
    (void)build_manager_worker_code(manager_worker_elf_image+
                                    MANAGER_ELF_ENTRY_OFFSET);
    for (uint64_t i=0; i<sizeof(manager_worker_message)-1U; ++i)
        manager_worker_elf_image[MANAGER_WORKER_DATA_OFFSET+i]=
            (uint8_t)manager_worker_message[i];
    manager_worker_elf_image[MANAGER_WORKER_DATA_OFFSET+
                              MANAGER_WORKER_STATUS_OFFSET]=7;
    return sizeof(manager_worker_elf_image);
}

static void manager_emit_spawn(uint8_t *code, uint64_t *offset,
                               uint64_t child_size) {
    uint64_t cursor=*offset;
    code[cursor++]=0xb8; put_u32(&code[cursor],ZEROOS_SYS_SPAWN); cursor+=4;
    code[cursor++]=0x48; code[cursor++]=0xbf;
    put_u64(&code[cursor],ZEROOS_USER_DATA_BASE+
            (MANAGER_WORKER_FILE_OFFSET-MANAGER_ELF_DATA_OFFSET)); cursor+=8;
    code[cursor++]=0x48; code[cursor++]=0xbe;
    put_u64(&code[cursor],child_size); cursor+=8;
    code[cursor++]=0x48; code[cursor++]=0x31; code[cursor++]=0xd2;
    code[cursor++]=0x45; code[cursor++]=0x31; code[cursor++]=0xd2;
    code[cursor++]=0x45; code[cursor++]=0x31; code[cursor++]=0xc0;
    code[cursor++]=0x45; code[cursor++]=0x31; code[cursor++]=0xc9;
    code[cursor++]=0xcd; code[cursor++]=0x80;
    *offset=cursor;
}

static void manager_emit_wait(uint8_t *code, uint64_t *offset) {
    uint64_t cursor=*offset;
    code[cursor++]=0x48; code[cursor++]=0x89; code[cursor++]=0xc7;
    code[cursor++]=0xb8; put_u32(&code[cursor],ZEROOS_SYS_WAIT); cursor+=4;
    code[cursor++]=0x48; code[cursor++]=0xbb;
    put_u64(&code[cursor],ZEROOS_USER_DATA_BASE+MANAGER_STATUS_OFFSET); cursor+=8;
    code[cursor++]=0x48; code[cursor++]=0x89; code[cursor++]=0xde;
    code[cursor++]=0x48; code[cursor++]=0x31; code[cursor++]=0xd2;
    code[cursor++]=0x45; code[cursor++]=0x31; code[cursor++]=0xd2;
    code[cursor++]=0xcd; code[cursor++]=0x80;
    *offset=cursor;
}

static uint64_t build_manager_code(uint8_t *code, uint64_t child_size) {
    uint64_t offset=0;
    uint64_t failure_jumps[8];
    uint32_t failure_jump_count=0;

    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_WRITE); offset+=4;
    code[offset++]=0xbf; put_u32(&code[offset],1); offset+=4;
    code[offset++]=0x48; code[offset++]=0xbe;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE); offset+=8;
    code[offset++]=0xba;
    put_u32(&code[offset],(uint32_t)(sizeof(manager_message)-1U)); offset+=4;
    code[offset++]=0xcd; code[offset++]=0x80;

    manager_emit_spawn(code,&offset,child_size);
    code[offset++]=0x48; code[offset++]=0x85; code[offset++]=0xc0;
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x0f; code[offset++]=0x88; put_u32(&code[offset],0); offset+=4;
    manager_emit_wait(code,&offset);
    code[offset++]=0x48; code[offset++]=0x85; code[offset++]=0xc0;
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x0f; code[offset++]=0x88; put_u32(&code[offset],0); offset+=4;
    code[offset++]=0x48; code[offset++]=0xbb;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE+MANAGER_STATUS_OFFSET); offset+=8;
    code[offset++]=0x48; code[offset++]=0x83; code[offset++]=0x3b; code[offset++]=7;
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x0f; code[offset++]=0x85; put_u32(&code[offset],0); offset+=4;

    /* The first worker is intentionally unhealthy. Restarting it uses the
     * same image and changes only its declared exit status in manager-owned
     * data, proving that failure recovery does not reuse a stale child PID or
     * address space. */
    code[offset++]=0x48; code[offset++]=0xb8;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE+
            (MANAGER_WORKER_FILE_OFFSET-MANAGER_ELF_DATA_OFFSET+
             MANAGER_WORKER_DATA_OFFSET+MANAGER_WORKER_STATUS_OFFSET)); offset+=8;
    code[offset++]=0xc6; code[offset++]=0x00; code[offset++]=0;

    manager_emit_spawn(code,&offset,child_size);
    code[offset++]=0x48; code[offset++]=0x85; code[offset++]=0xc0;
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x0f; code[offset++]=0x88; put_u32(&code[offset],0); offset+=4;
    manager_emit_wait(code,&offset);
    code[offset++]=0x48; code[offset++]=0x85; code[offset++]=0xc0;
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x0f; code[offset++]=0x88; put_u32(&code[offset],0); offset+=4;
    code[offset++]=0x48; code[offset++]=0xbb;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE+MANAGER_STATUS_OFFSET); offset+=8;
    code[offset++]=0x48; code[offset++]=0x83; code[offset++]=0x3b; code[offset++]=0;
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x0f; code[offset++]=0x85; put_u32(&code[offset],0); offset+=4;

    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_WRITE); offset+=4;
    code[offset++]=0xbf; put_u32(&code[offset],1); offset+=4;
    code[offset++]=0x48; code[offset++]=0xbe;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE+MANAGER_SUCCESS_OFFSET); offset+=8;
    code[offset++]=0xba;
    put_u32(&code[offset],(uint32_t)(sizeof(manager_success_message)-1U)); offset+=4;
    code[offset++]=0xcd; code[offset++]=0x80;

    /* A successful dependency/restart certificate does not terminate the
     * manager. It becomes a persistent daemon and waits on a supervisor-owned
     * shutdown event; the supervisor decides when the service graph may be
     * torn down. */
    code[offset++]=0x48; code[offset++]=0xa1;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE+
            (MANAGER_SHUTDOWN_HANDLE_OFFSET-MANAGER_ELF_DATA_OFFSET)); offset+=8;
    code[offset++]=0x48; code[offset++]=0x89; code[offset++]=0xc7;
    code[offset++]=0x45; code[offset++]=0x31; code[offset++]=0xd2;
    code[offset++]=0x49; code[offset++]=0xb9;
    put_u64(&code[offset],ZEROOS_IPC_TIMEOUT_FOREVER); offset+=8;
    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_EVENT_WAIT); offset+=4;
    code[offset++]=0xcd; code[offset++]=0x80;
    code[offset++]=0x48; code[offset++]=0x83; code[offset++]=0xf8; code[offset++]=1;
    failure_jumps[failure_jump_count++]=offset;
    code[offset++]=0x0f; code[offset++]=0x85; put_u32(&code[offset],0); offset+=4;

    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_EXIT); offset+=4;
    code[offset++]=0xbf; put_u32(&code[offset],0); offset+=4;
    code[offset++]=0xcd; code[offset++]=0x80;
    code[offset++]=0xf4;

    /* Each failed check jumps to its own stub so the exit status identifies
     * both the check and the kernel's answer:
     *   status = ((-rax) & 0xffffff) << 8 | (INIT_FAILURE_STATUS_BASE + i)
     * where i is the check index in emission order and -rax is the errno
     * returned by the failing syscall. The service manager must exit 0; any nonzero status fails its
     * lifecycle gate.
     * userspace_report_reap_failure() prints it for CI triage. */
    {
        uint64_t stubs[32];
        uint64_t common_exit;
        for (uint32_t i=0; i<failure_jump_count; ++i) {
            stubs[i]=offset;
            code[offset++]=0x89; code[offset++]=0xc7;             /* mov edi,eax */
            code[offset++]=0xf7; code[offset++]=0xdf;             /* neg edi */
            code[offset++]=0xc1; code[offset++]=0xe7; code[offset++]=0x08; /* shl edi,8 */
            code[offset++]=0x81; code[offset++]=0xcf;             /* or edi,imm32 */
            put_u32(&code[offset],INIT_FAILURE_STATUS_BASE+i); offset+=4;
            code[offset++]=0xe9; put_u32(&code[offset],0); offset+=4; /* jmp exit */
        }
        common_exit=offset;
        for (uint32_t i=0; i<failure_jump_count; ++i) {
            put_u32(&code[failure_jumps[i]+2],
                    (uint32_t)(stubs[i]-(failure_jumps[i]+6ULL)));
            put_u32(&code[stubs[i]+14],
                    (uint32_t)(common_exit-(stubs[i]+18ULL)));
        }
        code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_EXIT); offset+=4;
        code[offset++]=0xcd; code[offset++]=0x80;
        code[offset++]=0xf4;
    }
    return offset;
}

static uint64_t build_manager_elf(zeroos_ipc_handle_t shutdown_wait) {
    struct zeroos_elf64_ehdr *header=
        (struct zeroos_elf64_ehdr *)(uint64_t)manager_elf_image;
    struct zeroos_elf64_phdr *code_segment=
        (struct zeroos_elf64_phdr *)(uint64_t)(manager_elf_image+
                                               sizeof(*header));
    struct zeroos_elf64_phdr *data_segment=code_segment+1;
    uint64_t child_size=build_manager_worker_elf();
    for (uint64_t i=0; i<sizeof(manager_elf_image); ++i)
        manager_elf_image[i]=0;
    header->ident[0]=0x7f;
    header->ident[1]='E';
    header->ident[2]='L';
    header->ident[3]='F';
    header->ident[4]=2;
    header->ident[5]=1;
    header->ident[6]=1;
    header->type=ZEROOS_ELF_ET_EXEC;
    header->machine=ZEROOS_ELF_EM_X86_64;
    header->version=1;
    header->entry=ZEROOS_USER_CODE_BASE+MANAGER_ELF_ENTRY_OFFSET;
    header->phoff=sizeof(*header);
    header->ehsize=sizeof(*header);
    header->phentsize=sizeof(*code_segment);
    header->phnum=2;
    code_segment->type=ZEROOS_ELF_PT_LOAD;
    code_segment->flags=ZEROOS_ELF_PF_R|ZEROOS_ELF_PF_X;
    code_segment->offset=0;
    code_segment->virtual_address=ZEROOS_USER_CODE_BASE;
    code_segment->file_size=VMM_PAGE_SIZE;
    code_segment->memory_size=VMM_PAGE_SIZE;
    code_segment->alignment=VMM_PAGE_SIZE;
    data_segment->type=ZEROOS_ELF_PT_LOAD;
    data_segment->flags=ZEROOS_ELF_PF_R|ZEROOS_ELF_PF_W;
    data_segment->offset=MANAGER_ELF_DATA_OFFSET;
    data_segment->virtual_address=ZEROOS_USER_DATA_BASE;
    data_segment->file_size=MANAGER_DATA_FILE_END-MANAGER_ELF_DATA_OFFSET;
    data_segment->memory_size=MANAGER_ELF_DATA_MEMORY_SIZE;
    data_segment->alignment=VMM_PAGE_SIZE;
    if (build_manager_code(manager_elf_image+MANAGER_ELF_ENTRY_OFFSET,
                           child_size)>VMM_PAGE_SIZE)
        return 0;
    for (uint64_t i=0; i<sizeof(manager_message)-1U; ++i)
        manager_elf_image[MANAGER_ELF_DATA_OFFSET+i]=(uint8_t)manager_message[i];
    for (uint64_t i=0; i<sizeof(manager_success_message)-1U; ++i)
        manager_elf_image[MANAGER_ELF_DATA_OFFSET+MANAGER_SUCCESS_OFFSET+i]=
            (uint8_t)manager_success_message[i];
    put_u64(&manager_elf_image[MANAGER_ELF_DATA_OFFSET+
                               MANAGER_SHUTDOWN_HANDLE_OFFSET-
                               MANAGER_ELF_DATA_OFFSET],shutdown_wait);
    for (uint64_t i=0; i<child_size; ++i)
        manager_elf_image[MANAGER_WORKER_FILE_OFFSET+i]=
            manager_worker_elf_image[i];
    return MANAGER_ELF_IMAGE_SIZE;
}

static uint64_t build_service_code(uint8_t *code,
                                   zeroos_ipc_handle_t handle,
                                   uint64_t target_pid,
                                   uint64_t message_length,
                                   uint64_t exit_status) {
    uint64_t offset=0;
    uint64_t permission_failure_jump;

    /* A transferred worker capability deliberately lacks GRANT. Attempting
     * to delegate it must fail before the service enters its blocking receive. */
    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_IPC_GRANT); offset+=4;
    code[offset++]=0x48; code[offset++]=0xbf;
    put_u64(&code[offset],handle); offset+=8;
    code[offset++]=0x48; code[offset++]=0xbe;
    put_u64(&code[offset],target_pid); offset+=8;
    code[offset++]=0x48; code[offset++]=0xba;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE+
            SERVICE_RECEIVE_LENGTH_OFFSET); offset+=8;
    code[offset++]=0x41; code[offset++]=0xba;
    put_u32(&code[offset],ZEROOS_IPC_RIGHT_SEND); offset+=4;
    code[offset++]=0xcd; code[offset++]=0x80;
    code[offset++]=0x48; code[offset++]=0x83; code[offset++]=0xf8;
    code[offset++]=(uint8_t)(0U-ZEROOS_EBADF);
    permission_failure_jump=offset;
    code[offset++]=0x0f; code[offset++]=0x85;
    put_u32(&code[offset],0); offset+=4;

    /* Block until the supervisor has observed this task in the scheduler's
     * wait state. The reply remains in a separate data-page slot because the
     * receive copy is allowed to overwrite the request buffer. */
    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_IPC_RECEIVE); offset+=4;
    code[offset++]=0x48; code[offset++]=0xbf;
    put_u64(&code[offset],handle); offset+=8;
    code[offset++]=0x48; code[offset++]=0xbe;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE); offset+=8;
    code[offset++]=0xba;
    put_u32(&code[offset],ZEROOS_IPC_MAX_MESSAGE); offset+=4;
    code[offset++]=0x41; code[offset++]=0xba;
    put_u32(&code[offset],0); offset+=4;
    code[offset++]=0x49; code[offset++]=0xb8;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE+
            SERVICE_RECEIVE_LENGTH_OFFSET); offset+=8;
    code[offset++]=0x49; code[offset++]=0xb9;
    put_u64(&code[offset],ZEROOS_IPC_TIMEOUT_FOREVER); offset+=8;
    code[offset++]=0xcd; code[offset++]=0x80;

    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_IPC_SEND); offset+=4;
    code[offset++]=0x48; code[offset++]=0xbf;
    put_u64(&code[offset],handle); offset+=8;
    code[offset++]=0x48; code[offset++]=0xbe;
    put_u64(&code[offset],ZEROOS_USER_DATA_BASE+SERVICE_ACK_OFFSET); offset+=8;
    code[offset++]=0xba;
    put_u32(&code[offset],(uint32_t)message_length); offset+=4;
    code[offset++]=0x41; code[offset++]=0xba;
    put_u32(&code[offset],ZEROOS_IPC_FLAG_NONBLOCK); offset+=4;
    code[offset++]=0x49; code[offset++]=0xb9;
    put_u64(&code[offset],ZEROOS_IPC_TIMEOUT_FOREVER); offset+=8;
    code[offset++]=0xcd; code[offset++]=0x80;

    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_EXIT); offset+=4;
    code[offset++]=0xbf; put_u32(&code[offset],(uint32_t)exit_status); offset+=4;
    code[offset++]=0xcd; code[offset++]=0x80;
    code[offset++]=0xf4;

    uint64_t permission_failure_label=offset;
    put_u32(&code[permission_failure_jump+2],
            (uint32_t)(permission_failure_label-(permission_failure_jump+6ULL)));
    code[offset++]=0xb8; put_u32(&code[offset],ZEROOS_SYS_EXIT); offset+=4;
    code[offset++]=0xbf; put_u32(&code[offset],9); offset+=4;
    code[offset++]=0xcd; code[offset++]=0x80;
    code[offset++]=0xf4;
    return offset;
}

static uint64_t build_service_elf(zeroos_ipc_handle_t handle,
                                  uint64_t target_pid,
                                  const char *message,
                                  uint64_t message_length,
                                  uint64_t exit_status) {
    struct zeroos_elf64_ehdr *header=
        (struct zeroos_elf64_ehdr *)(uint64_t)service_elf_image;
    struct zeroos_elf64_phdr *code_segment=
        (struct zeroos_elf64_phdr *)(uint64_t)(service_elf_image+sizeof(*header));
    struct zeroos_elf64_phdr *data_segment=code_segment+1;

    for (uint64_t i=0; i<sizeof(service_elf_image); ++i)
        service_elf_image[i]=0;
    if (message_length>sizeof(service_elf_image)-SERVICE_ELF_DATA_OFFSET-
                         SERVICE_ACK_OFFSET)
        return 0;

    header->ident[0]=0x7f;
    header->ident[1]='E';
    header->ident[2]='L';
    header->ident[3]='F';
    header->ident[4]=2;
    header->ident[5]=1;
    header->ident[6]=1;
    header->type=ZEROOS_ELF_ET_EXEC;
    header->machine=ZEROOS_ELF_EM_X86_64;
    header->version=1;
    header->entry=ZEROOS_USER_CODE_BASE+SERVICE_ELF_ENTRY_OFFSET;
    header->phoff=sizeof(*header);
    header->ehsize=sizeof(*header);
    header->phentsize=sizeof(*code_segment);
    header->phnum=2;

    code_segment->type=ZEROOS_ELF_PT_LOAD;
    code_segment->flags=ZEROOS_ELF_PF_R|ZEROOS_ELF_PF_X;
    code_segment->offset=0;
    code_segment->virtual_address=ZEROOS_USER_CODE_BASE;
    code_segment->file_size=VMM_PAGE_SIZE;
    code_segment->memory_size=VMM_PAGE_SIZE;
    code_segment->alignment=VMM_PAGE_SIZE;

    data_segment->type=ZEROOS_ELF_PT_LOAD;
    data_segment->flags=ZEROOS_ELF_PF_R|ZEROOS_ELF_PF_W;
    data_segment->offset=SERVICE_ELF_DATA_OFFSET;
    data_segment->virtual_address=ZEROOS_USER_DATA_BASE;
    data_segment->file_size=SERVICE_ACK_OFFSET+message_length;
    data_segment->memory_size=VMM_PAGE_SIZE;
    data_segment->alignment=VMM_PAGE_SIZE;

    (void)build_service_code(service_elf_image+SERVICE_ELF_ENTRY_OFFSET,
                             handle,target_pid,message_length,exit_status);
    for (uint64_t i=0; i<message_length; ++i)
        service_elf_image[SERVICE_ELF_DATA_OFFSET+SERVICE_ACK_OFFSET+i]=
            (uint8_t)message[i];
    return SERVICE_ELF_DATA_OFFSET+SERVICE_ACK_OFFSET+message_length;
}

static int userspace_ipc_self_test(struct process *process) {
    zeroos_ipc_handle_t local=0;
    zeroos_ipc_handle_t peer=0;
    uint8_t send_buffer[ZEROOS_IPC_MAX_MESSAGE];
    uint8_t receive_buffer[ZEROOS_IPC_MAX_MESSAGE];
    uint64_t length=0;

    for (uint32_t i=0; i<sizeof(send_buffer); ++i)
        send_buffer[i]=(uint8_t)('A'+(i%26U));
    if (ipc_create(process,&local,&peer)!=0)
        return -1;
    for (uint32_t i=0; i<ZEROOS_IPC_QUEUE_DEPTH; ++i)
        if (ipc_send(process,local,send_buffer,16,
                     ZEROOS_IPC_FLAG_NONBLOCK)!=16)
            goto fail;
    if (ipc_send(process,local,send_buffer,16,
                 ZEROOS_IPC_FLAG_NONBLOCK)!=-ZEROOS_EAGAIN ||
        ipc_send_timeout(process,local,send_buffer,16,0,0)!=-ZEROOS_ETIMEDOUT ||
        ipc_send_timeout(process,local,send_buffer,16,0,2)!=-ZEROOS_ETIMEDOUT ||
        ipc_send(process,local,send_buffer,1ULL<<9,0)!=-ZEROOS_EINVAL ||
        ipc_send(process,local,send_buffer,16,1ULL<<7)!=-ZEROOS_EINVAL ||
        ipc_send(process,local,send_buffer,0,0)!=-ZEROOS_EINVAL ||
        ipc_grant_rights(process,local,process->pid,0,0)!=-ZEROOS_EINVAL ||
        ipc_grant_rights(process,local,process->pid,1U<<4,0)!=-ZEROOS_EINVAL ||
        ipc_send(process,local+0x100ULL,send_buffer,16,
                 ZEROOS_IPC_FLAG_NONBLOCK)!=-ZEROOS_EBADF ||
        ipc_receive(process,peer,receive_buffer,1,
                    ZEROOS_IPC_FLAG_NONBLOCK,&length)!=-ZEROOS_EOVERFLOW ||
        ipc_receive(process,peer,receive_buffer,sizeof(receive_buffer),
                    ZEROOS_IPC_FLAG_PEEK,&length)!=16 || length!=16 ||
        ipc_receive(process,peer,receive_buffer,sizeof(receive_buffer),
                    ZEROOS_IPC_FLAG_NONBLOCK,&length)!=16 || length!=16)
        goto fail;
    while (ipc_receive(process,peer,receive_buffer,sizeof(receive_buffer),
                       ZEROOS_IPC_FLAG_NONBLOCK,&length)==16) {}
    if (ipc_receive_timeout(process,peer,receive_buffer,sizeof(receive_buffer),
                            0,&length,0)!=-ZEROOS_ETIMEDOUT ||
        ipc_receive_timeout(process,peer,receive_buffer,sizeof(receive_buffer),
                            0,&length,2)!=-ZEROOS_ETIMEDOUT ||
        ipc_close(process,local)!=0 ||
        ipc_receive(process,peer,receive_buffer,sizeof(receive_buffer),
                    ZEROOS_IPC_FLAG_NONBLOCK,&length)!=-ZEROOS_EPIPE ||
        ipc_close(process,peer)!=0 || ipc_debug_validate()!=0)
        return -1;
    {
        zeroos_ipc_handle_t pipe_local=0;
        zeroos_ipc_handle_t pipe_peer=0;
        uint8_t pipe_data[ZEROOS_SYSCALL_MAX_TRANSFER];
        uint8_t pipe_read[ZEROOS_SYSCALL_MAX_TRANSFER];
        uint64_t pipe_length=0;
        int pipe_result;

        for (uint32_t i=0; i<sizeof(pipe_data); ++i)
            pipe_data[i]=(uint8_t)('a'+(i%26U));
        if (ipc_create_pipe(process,&pipe_local,&pipe_peer)!=0)
            return -1;
        if (ipc_pipe_write_timeout(process,pipe_local,pipe_data,3,
                                   ZEROOS_IPC_FLAG_NONBLOCK,0)!=3 ||
            ipc_pipe_read_timeout(process,pipe_peer,pipe_read,2,
                                  ZEROOS_IPC_FLAG_PEEK,&pipe_length,0)!=2 ||
            pipe_length!=2 || pipe_read[0]!='a' || pipe_read[1]!='b' ||
            ipc_pipe_read_timeout(process,pipe_peer,pipe_read,2,
                                  ZEROOS_IPC_FLAG_NONBLOCK,&pipe_length,0)!=2 ||
            pipe_length!=2 ||
            ipc_pipe_read_timeout(process,pipe_peer,pipe_read,2,
                                  ZEROOS_IPC_FLAG_NONBLOCK,&pipe_length,0)!=1 ||
            pipe_length!=1 || pipe_read[0]!='c' ||
            ipc_pipe_read_timeout(process,pipe_peer,pipe_read,2,0,
                                  &pipe_length,0)!=-ZEROOS_ETIMEDOUT ||
            ipc_pipe_write_timeout(process,pipe_local,pipe_data,1,
                                   ZEROOS_IPC_FLAG_PEEK,0)!=-ZEROOS_EINVAL ||
            ipc_pipe_read_timeout(process,pipe_peer,pipe_read,
                                  ZEROOS_SYSCALL_MAX_TRANSFER+1ULL,0,
                                  &pipe_length,0)!=-ZEROOS_EOVERFLOW) {
            (void)ipc_close(process,pipe_local);
            (void)ipc_close(process,pipe_peer);
            return -1;
        }
        for (uint32_t i=0; i<4; ++i) {
            if (ipc_pipe_write_timeout(process,pipe_local,pipe_data,
                                       ZEROOS_IPC_PIPE_CAPACITY/4U,
                                       ZEROOS_IPC_FLAG_NONBLOCK,0)!=
                                       (int)(ZEROOS_IPC_PIPE_CAPACITY/4U)) {
                (void)ipc_close(process,pipe_local);
                (void)ipc_close(process,pipe_peer);
                return -1;
            }
        }
        if (ipc_pipe_write_timeout(process,pipe_local,pipe_data,1,
                                   ZEROOS_IPC_FLAG_NONBLOCK,0)!=-ZEROOS_EAGAIN ||
            ipc_pipe_write_timeout(process,pipe_local,pipe_data,1,0,0)!=
                -ZEROOS_ETIMEDOUT ||
            ipc_pipe_read_timeout(process,pipe_peer,pipe_read,1,
                                  ZEROOS_IPC_FLAG_NONBLOCK,&pipe_length,0)!=1 ||
            pipe_length!=1 ||
            ipc_pipe_write_timeout(process,pipe_local,pipe_data,
                                   ZEROOS_SYSCALL_MAX_TRANSFER+1ULL,0,0)!=
                                   -ZEROOS_EOVERFLOW ||
            ipc_pipe_read_timeout(process,pipe_peer,pipe_read,1,1ULL<<2,
                                  &pipe_length,0)!=-ZEROOS_EINVAL) {
            (void)ipc_close(process,pipe_local);
            (void)ipc_close(process,pipe_peer);
            return -1;
        }
        for (uint32_t i=0; i<sizeof(pipe_data); ++i)
            pipe_data[i]=(uint8_t)('a'+(i%26U));
        if (ipc_pipe_write_timeout(process,pipe_local,pipe_data,
                                   sizeof(pipe_data),
                                   ZEROOS_IPC_FLAG_NONBLOCK,0)!=1 ||
            ipc_pipe_read_timeout(process,pipe_peer,pipe_read,
                                  sizeof(pipe_read),
                                  ZEROOS_IPC_FLAG_NONBLOCK,&pipe_length,0)!=
                                  (int)sizeof(pipe_read) ||
            pipe_length!=sizeof(pipe_read)) {
            (void)ipc_close(process,pipe_local);
            (void)ipc_close(process,pipe_peer);
            return -1;
        }
        for (uint32_t i=0; i<sizeof(pipe_read); ++i)
            if (pipe_read[i]!=pipe_data[(i+1U)%sizeof(pipe_data)]) {
                (void)ipc_close(process,pipe_local);
                (void)ipc_close(process,pipe_peer);
                return -1;
            }
        if (ipc_close(process,pipe_local)!=0) {
            (void)ipc_close(process,pipe_peer);
            return -1;
        }
        do {
            pipe_result=ipc_pipe_read_timeout(process,pipe_peer,pipe_read,
                                              sizeof(pipe_read),
                                              ZEROOS_IPC_FLAG_NONBLOCK,
                                              &pipe_length,0);
        } while (pipe_result>0);
        if (pipe_result!=-ZEROOS_EPIPE || ipc_close(process,pipe_peer)!=0 ||
            ipc_debug_validate()!=0)
            return -1;
        serial_write_public("ZEROOS: IPC pipe partial-write byte ordering passed.\n");
    }
    {
        zeroos_ipc_handle_t signal_handle=0;
        zeroos_ipc_handle_t wait_handle=0;
        if (ipc_create_event(process,&signal_handle,&wait_handle)!=0 ||
            ipc_send(process,signal_handle,send_buffer,1,
                     ZEROOS_IPC_FLAG_NONBLOCK)!=-ZEROOS_EINVAL ||
            ipc_receive(process,wait_handle,receive_buffer,sizeof(receive_buffer),
                        ZEROOS_IPC_FLAG_NONBLOCK,&length)!=-ZEROOS_EINVAL ||
            ipc_event_signal(process,signal_handle,0)!=1 ||
            ipc_event_signal(process,signal_handle,0)!=0 ||
            ipc_event_signal(process,signal_handle,1ULL<<1)!=-ZEROOS_EINVAL ||
            ipc_event_wait_timeout(process,wait_handle,
                                   ZEROOS_IPC_FLAG_PEEK,0)!=1 ||
            ipc_event_wait_timeout(process,wait_handle,
                                   ZEROOS_IPC_FLAG_NONBLOCK,0)!=1 ||
            ipc_event_wait_timeout(process,wait_handle,
                                   ZEROOS_IPC_FLAG_NONBLOCK,0)!=-ZEROOS_EAGAIN ||
            ipc_event_wait_timeout(process,wait_handle,1ULL<<2,0)!=-ZEROOS_EINVAL ||
            ipc_event_wait_timeout(process,wait_handle,0,0)!=-ZEROOS_ETIMEDOUT ||
            ipc_event_wait_timeout(process,wait_handle,0,2)!=-ZEROOS_ETIMEDOUT ||
            ipc_close(process,signal_handle)!=0 ||
            ipc_event_wait_timeout(process,wait_handle,
                                   ZEROOS_IPC_FLAG_NONBLOCK,0)!=-ZEROOS_EPIPE ||
            ipc_close(process,wait_handle)!=0 || ipc_debug_validate()!=0) {
            (void)ipc_close(process,signal_handle);
            (void)ipc_close(process,wait_handle);
                return -1;
        }

    }
    return 0;

fail:
    (void)ipc_close(process,local);
    (void)ipc_close(process,peer);
    return -1;
}

static void process_wait_probe_entry(void *argument) {
    (void)argument;
}

/* Same exclusive claim protocol as userspace_reap_zombie_process, but the
 * zombie holds two thread slots: claim the process first (thread_reap on a
 * ZOMBIE owner requires reap_claimed), detach both threads, then reap. */
static int userspace_reap_two_thread_process(struct process *process,
                                             struct thread *thread0,
                                             struct thread *thread1,
                                             uint64_t *status_out) {
    uint64_t status=0;

    if (!process || process->state!=PROCESS_ZOMBIE ||
        !thread0 || !thread1 ||
        thread0->process!=process || thread1->process!=process ||
        thread0->state!=THREAD_ZOMBIE || thread1->state!=THREAD_ZOMBIE)
        return -1;
    if (process_reap_claim(process)!=0)
        return -1;
    if (thread_reap(thread0,0)!=0 || thread_reap(thread1,0)!=0) {
        (void)process_reap_cancel(process);
        return -1;
    }
    if (vmm_activate_kernel()!=0 || process_reap(process,&status)!=0) {
        (void)process_reap_cancel(process);
        return -1;
    }
    if (status_out)
        *status_out=status;
    return 0;
}

static int userspace_reap_zombie_process(struct process *process,
                                         struct thread *thread,
                                         uint64_t *status_out) {
    uint64_t status=0;

    /* Kernel-owned self-test processes use the same exclusive lifetime rule
     * as syscall wait: claim the zombie process before detaching its final
     * thread, then reset the process slot only while the claim is held. */
    if (!process || process->state!=PROCESS_ZOMBIE ||
        (thread && (thread->process!=process ||
                    thread->state!=THREAD_ZOMBIE)))
        return -1;
    if (process_reap_claim(process)!=0)
        return -1;
    if (thread && thread_reap(thread,&status)!=0)
        goto cancel_claim;
    if (vmm_activate_kernel()!=0 || process_reap(process,&status)!=0)
        goto cancel_claim;
    if (status_out)
        *status_out=status;
    return 0;

cancel_claim:
    (void)process_reap_cancel(process);
    return -1;
}

static int userspace_child_wait_wakeup_self_test(void) {
    process_id_t parent_pid=0;
    process_id_t child_pid=0;
    thread_id_t tid=0;
    struct process *parent=0;
    struct process *child=0;
    struct thread *thread=0;
    uint64_t wait_flags=0;
    uint64_t status=~0ULL;
    int result=-1;

    if (process_create(0,&parent_pid)!=0)
        return -1;
    parent=process_lookup(parent_pid);
    if (!parent || process_set_limits(parent,1,1,4)!=0 ||
        process_create(parent,&child_pid)!=0)
        goto fail;
    child=process_lookup(child_pid);
    if (!child || process_set_limits(child,1,1,4)!=0 ||
        thread_create_kernel(child,process_wait_probe_entry,child,&tid)!=0)
        goto fail;
    thread=thread_lookup(tid);
    if (!thread)
        goto fail;

    /* The child is runnable but has not been allowed to run by this monitor
     * task yet. The helper must publish the monitor as a parent waiter before
     * the scheduler switch; child exit then wakes this exact task. */
    result=process_child_wait_prepare(parent,child_pid,&wait_flags);
    if (result<0 || (result==0 && wait_queue_commit(wait_flags)!=0))
        goto fail;
    /* process_thread_exited publishes the process zombie immediately before
     * thread_exit finishes publishing the thread zombie. The parent wake may
     * therefore win the SMP race; wait for the reapability boundary rather
     * than treating that valid ordering as a failed self-test. */
    uint64_t exit_deadline=timer_ticks()+100U;
    while (thread->state!=THREAD_ZOMBIE &&
           (long long)(exit_deadline-timer_ticks())>0)
        (void)task_sleep_ticks(1);
    if (child->state!=PROCESS_ZOMBIE || thread->state!=THREAD_ZOMBIE ||
        userspace_reap_zombie_process(child,thread,&status)!=0 || status!=0 ||
        process_abort_new(parent)!=0 ||
        process_lookup(parent_pid)!=0 || process_lookup(child_pid)!=0)
        goto fail;
    parent=0;
    child=0;
    thread=0;
    return 0;

fail:
    if (child && child->state==PROCESS_ZOMBIE) {
        struct thread *reap_thread=(thread && thread->process==child &&
                                    thread->state==THREAD_ZOMBIE) ? thread : 0;
        if (userspace_reap_zombie_process(child,reap_thread,&status)==0 &&
            reap_thread)
            thread=0;
    } else if (child && child->state==PROCESS_NEW) {
        (void)process_abort_new(child);
    }
    if (parent && parent->state==PROCESS_NEW)
        (void)process_abort_new(parent);
    return -1;
}

static int userspace_ipc_generation_stress(struct process *process) {
    uint8_t byte='G';
    zeroos_ipc_handle_t local=0;
    zeroos_ipc_handle_t peer=0;
    zeroos_ipc_handle_t stale=0;
    zeroos_ipc_handle_t target_handle=0;
    process_id_t target_pid=0;
    struct process *target=0;

    for (uint64_t round=0; round<32ULL; ++round) {
        local=peer=stale=target_handle=0;
        target=0;
        if (ipc_create(process,&local,&peer)!=0)
            goto fail;
        stale=local;
        if (ipc_close(process,local)!=0 || ipc_close(process,peer)!=0 ||
            ipc_send(process,stale,&byte,1,ZEROOS_IPC_FLAG_NONBLOCK)!=
                -ZEROOS_EBADF || ipc_debug_validate()!=0)
            goto fail;
        local=peer=0;

        if (process_create(0,&target_pid)!=0)
            goto fail;
        target=process_lookup(target_pid);
        if (!target || ipc_create(process,&local,&peer)!=0 ||
            ipc_grant_rights(process,peer,target_pid,
                             ZEROOS_IPC_RIGHT_RECV|ZEROOS_IPC_RIGHT_CLOSE,
                             &target_handle)!=0 ||
            ipc_close(process,peer)!=0 || ipc_close(process,local)!=0 ||
            process_abort_new(target)!=0 || ipc_debug_validate()!=0)
            goto fail;
        target=0;
        local=peer=target_handle=0;
    }
    return 0;

fail:
    if (local)
        (void)ipc_close(process,local);
    if (peer)
        (void)ipc_close(process,peer);
    if (target && target->state==PROCESS_NEW)
        (void)process_abort_new(target);
    return -1;
}

static int userspace_shmem_self_test(struct process *process) {
    zeroos_shmem_handle_t handle=0;
    zeroos_shmem_handle_t target_handle=0;
    process_id_t target_pid=0;
    struct process *target=0;
    uint64_t first_address=ZEROOS_USER_BASE+0x10000ULL;
    uint64_t second_address=ZEROOS_USER_BASE+0x20000ULL;
    uint64_t target_address=ZEROOS_USER_BASE+0x10000ULL;
    uint64_t mapped=0;
    uint64_t physical=0;

    if (!process || shmem_create(process,0,0,&handle)!=-ZEROOS_EINVAL ||
        shmem_create(process,VMM_PAGE_SIZE*(ZEROOS_SHMEM_MAX_PAGES+1ULL),
                     0,&handle)!=-ZEROOS_EINVAL ||
        shmem_create(process,VMM_PAGE_SIZE,1,&handle)!=-ZEROOS_EINVAL ||
        shmem_create(process,VMM_PAGE_SIZE*2ULL,0,&handle)!=0)
        goto fail;
    if (shmem_map(process,handle,first_address+1ULL,0,&mapped)!=-ZEROOS_EINVAL ||
        shmem_map(process,handle,first_address,ZEROOS_SHMEM_MAP_WRITE,
                  &mapped)!=0)
        goto fail;
    physical=vmm_space_translate(&process->address_space,first_address);
    if (!physical || memory_page_references(physical)!=2 ||
        !process_address_space_is_user_range(process,first_address,
                                             VMM_PAGE_SIZE*2ULL,1) ||
        !process_address_space_is_user_range(process,first_address,
                                             VMM_PAGE_SIZE*2ULL,0))
        goto fail;
    ((uint8_t *)(uint64_t)physical)[0]=0x5a;

    if (shmem_map(process,handle,second_address,0,&mapped)!=0 ||
        vmm_space_translate(&process->address_space,second_address)!=physical ||
        process_address_space_is_user_range(process,second_address,
                                            VMM_PAGE_SIZE*2ULL,1) ||
        ((uint8_t *)(uint64_t)vmm_space_translate(
            &process->address_space,second_address))[0]!=0x5a ||
        shmem_close(process,handle)!=-ZEROOS_EBUSY ||
        shmem_map(process,handle,first_address,0,&mapped)==0 ||
        shmem_unmap(process,handle,first_address+VMM_PAGE_SIZE)!=-ZEROOS_EINVAL ||
        shmem_unmap(process,handle+0x100ULL,first_address)!=-ZEROOS_EBADF)
        goto fail;
    if (shmem_unmap(process,handle,second_address)!=0 ||
        shmem_unmap(process,handle,first_address)!=0 ||
        memory_page_references(physical)!=1)
        goto fail;

    if (process_create(process,&target_pid)!=0)
        goto fail;
    target=process_lookup(target_pid);
    if (!target || shmem_grant(process,handle,target_pid,
                               ZEROOS_SHMEM_RIGHT_MAP|ZEROOS_SHMEM_RIGHT_CLOSE,
                               &target_handle)!=0 ||
        shmem_map(target,target_handle,target_address,0,&mapped)!=0 ||
        shmem_map(target,target_handle,target_address+0x10000ULL,
                  ZEROOS_SHMEM_MAP_WRITE,&mapped)!=-ZEROOS_EPERM ||
        shmem_unmap(target,target_handle,target_address)!=0 ||
        shmem_close(target,target_handle)!=0 ||
        process_abort_new(target)!=0)
        goto fail;
    target=0;
    target_handle=0;

    if (shmem_close(process,handle)!=0 || shmem_debug_validate()!=0)
        goto fail;
    handle=0;
    return 0;

fail:
    if (target)
        (void)process_abort_new(target);
    if (target_handle && target)
        (void)shmem_close(target,target_handle);
    if (handle)
        (void)shmem_close(process,handle);
    (void)shmem_debug_validate();
    return -1;
}

/* A probe thread publishes its final state (probe_state=2/3) and only then
 * returns through the kernel-thread trampoline into thread_exit(). On SMP
 * (or after a preemption between the two) the monitor can observe the final
 * state before the probe has finished exiting, so zombie status must be
 * awaited, not sampled. Bounded: a probe that never exits still fails the
 * self-test instead of hanging the boot. */
static int userspace_wait_probe_exit(const struct thread *thread,
                                     const struct process *process) {
    for (uint64_t i=0; i<100000ULL; ++i) {
        if (thread && process &&
            __atomic_load_n(&thread->state,__ATOMIC_ACQUIRE)==THREAD_ZOMBIE &&
            __atomic_load_n(&process->state,__ATOMIC_ACQUIRE)==PROCESS_ZOMBIE)
            return 0;
        scheduler_yield();
    }
    return -1;
}

static void event_probe_entry(void *argument) {
    struct process *process=(struct process *)argument;
    atomic_u64_store(&event_probe_state,1);
    int result=ipc_event_wait_timeout(process,event_probe_wait,0,
                                      ZEROOS_IPC_TIMEOUT_FOREVER);
    atomic_u64_store(&event_probe_state,result==1 ? 2 : 3);
}

static int userspace_event_blocking_self_test(void) {
    process_id_t pid=0;
    thread_id_t tid=0;
    struct thread *thread=0;
    uint64_t status=~0ULL;
    uint8_t thread_created=0;
    uint8_t blocked_seen=0;
    int result=-1;

    event_probe_process=0;
    event_probe_signal=0;
    event_probe_wait=0;
    atomic_u64_init(&event_probe_state,0);
    if (process_create(0,&pid)!=0)
        return -1;
    event_probe_process=process_lookup(pid);
    if (!event_probe_process ||
        process_set_limits(event_probe_process,1,1,4)!=0 ||
        ipc_create_event(event_probe_process,&event_probe_signal,
                         &event_probe_wait)!=0 ||
        thread_create_kernel(event_probe_process,event_probe_entry,
                             event_probe_process,&tid)!=0)
        goto fail;
    thread_created=1;
    thread=thread_lookup(tid);
    if (!thread)
        goto fail;

    for (uint64_t i=0; i<100000ULL; ++i) {
        uint64_t state=atomic_u64_load(&event_probe_state);
        struct task *task=thread->scheduler_task_id ?
                          task_lookup(thread->scheduler_task_id) : 0;
        if (state==1 && task && task->state==TASK_BLOCKED) {
            blocked_seen=1;
            break;
        }
        if (state>=2)
            break;
        scheduler_yield();
    }
    if (!blocked_seen || atomic_u64_load(&event_probe_state)!=1 ||
        ipc_event_signal(event_probe_process,event_probe_signal,0)!=1)
        goto release_waiter;
    for (uint64_t i=0; i<100000ULL; ++i) {
        if (atomic_u64_load(&event_probe_state)>=2)
            break;
        scheduler_yield();
    }
    if (atomic_u64_load(&event_probe_state)!=2 ||
        userspace_wait_probe_exit(thread,event_probe_process)!=0 ||
        thread->state!=THREAD_ZOMBIE ||
        event_probe_process->state!=PROCESS_ZOMBIE ||
        userspace_reap_zombie_process(event_probe_process,thread,&status)!=0 ||
        status!=0 ||
        process_lookup(pid)!=0 || ipc_debug_validate()!=0) {
        thread=0;
        goto fail;
    }
    thread=0;
    thread_created=0;
    event_probe_process=0;
    event_probe_signal=0;
    event_probe_wait=0;
    return 0;

release_waiter:
    /* A failed observation must still release a blocked waiter before the
     * temporary process can be reclaimed. */
    if (thread_created && event_probe_process && event_probe_signal) {
        (void)ipc_event_signal(event_probe_process,event_probe_signal,0);
        for (uint64_t i=0; i<100000ULL &&
             atomic_u64_load(&event_probe_state)<2; ++i)
            scheduler_yield();
    }
fail:
    if (event_probe_process && event_probe_process->state==PROCESS_ZOMBIE) {
        struct thread *reap_thread=(thread_created && thread &&
                                    thread->process==event_probe_process &&
                                    thread->state==THREAD_ZOMBIE) ? thread : 0;
        if (userspace_reap_zombie_process(event_probe_process,reap_thread,
                                          &status)==0 && reap_thread)
            thread=0;
    } else if (event_probe_process && event_probe_process->state==PROCESS_NEW) {
        if (event_probe_signal)
            (void)ipc_close(event_probe_process,event_probe_signal);
        if (event_probe_wait)
            (void)ipc_close(event_probe_process,event_probe_wait);
        (void)process_abort_new(event_probe_process);
    }
    event_probe_process=0;
    event_probe_signal=0;
    event_probe_wait=0;
    return result;
}

static void ipc_close_probe_entry(void *argument) {
    struct process *process=(struct process *)argument;
    uint8_t buffer[64];
    uint64_t length=0;
    int result=ipc_receive_timeout(process,ipc_close_probe_wait,
                                   buffer,sizeof(buffer),0,&length,
                                   ZEROOS_IPC_TIMEOUT_FOREVER);
    atomic_u64_store(&ipc_close_probe_state,
                     result==-ZEROOS_EPIPE ? 2 : 3);
}

static int userspace_ipc_close_wakeup_self_test(void) {
    process_id_t pid=0;
    thread_id_t tid=0;
    struct thread *thread=0;
    uint64_t status=~0ULL;
    uint8_t thread_created=0;
    uint8_t blocked_seen=0;
    int result=-1;

    ipc_close_probe_process=0;
    ipc_close_probe_signal=0;
    ipc_close_probe_wait=0;
    atomic_u64_init(&ipc_close_probe_state,0);
    if (process_create(0,&pid)!=0)
        return -1;
    ipc_close_probe_process=process_lookup(pid);
    if (!ipc_close_probe_process ||
        process_set_limits(ipc_close_probe_process,1,1,4)!=0 ||
        ipc_create(ipc_close_probe_process,&ipc_close_probe_signal,
                   &ipc_close_probe_wait)!=0 ||
        thread_create_kernel(ipc_close_probe_process,ipc_close_probe_entry,
                             ipc_close_probe_process,&tid)!=0)
        goto fail;
    thread_created=1;
    thread=thread_lookup(tid);
    if (!thread)
        goto fail;

    for (uint64_t i=0; i<100000ULL; ++i) {
        uint64_t state=atomic_u64_load(&ipc_close_probe_state);
        struct task *task=thread->scheduler_task_id ?
                          task_lookup(thread->scheduler_task_id) : 0;
        if (state==0 && task && task->state==TASK_BLOCKED) {
            blocked_seen=1;
            break;
        }
        if (state>=2)
            break;
        scheduler_yield();
    }
    if (!blocked_seen || atomic_u64_load(&ipc_close_probe_state)!=0 ||
        ipc_close(ipc_close_probe_process,ipc_close_probe_signal)!=0)
        goto release_waiter;
    ipc_close_probe_signal=0;
    for (uint64_t i=0; i<100000ULL; ++i) {
        if (atomic_u64_load(&ipc_close_probe_state)>=2)
            break;
        scheduler_yield();
    }
    if (atomic_u64_load(&ipc_close_probe_state)!=2 ||
        userspace_wait_probe_exit(thread,ipc_close_probe_process)!=0 ||
        thread->state!=THREAD_ZOMBIE ||
        ipc_close_probe_process->state!=PROCESS_ZOMBIE ||
        userspace_reap_zombie_process(ipc_close_probe_process,thread,
                                      &status)!=0 || status!=0 ||
        process_lookup(pid)!=0 || ipc_debug_validate()!=0) {
        thread=0;
        goto fail;
    }
    thread=0;
    thread_created=0;
    ipc_close_probe_process=0;
    ipc_close_probe_signal=0;
    ipc_close_probe_wait=0;
    return 0;

release_waiter:
    /* Closing the sender is the wakeup under test; if setup failed, close it
     * here as well so a receiver cannot survive temporary-process teardown. */
    if (ipc_close_probe_process && ipc_close_probe_signal) {
        (void)ipc_close(ipc_close_probe_process,ipc_close_probe_signal);
        ipc_close_probe_signal=0;
    }
    for (uint64_t i=0; i<100000ULL &&
         atomic_u64_load(&ipc_close_probe_state)<2; ++i)
        scheduler_yield();
fail:
    if (ipc_close_probe_process &&
        ipc_close_probe_process->state==PROCESS_ZOMBIE) {
        struct thread *reap_thread=(thread_created && thread &&
                                    thread->process==ipc_close_probe_process &&
                                    thread->state==THREAD_ZOMBIE) ? thread : 0;
        if (userspace_reap_zombie_process(ipc_close_probe_process,reap_thread,
                                          &status)==0 && reap_thread)
            thread=0;
    } else if (ipc_close_probe_process &&
               ipc_close_probe_process->state==PROCESS_NEW) {
        if (ipc_close_probe_signal)
            (void)ipc_close(ipc_close_probe_process,ipc_close_probe_signal);
        if (ipc_close_probe_wait)
            (void)ipc_close(ipc_close_probe_process,ipc_close_probe_wait);
        (void)process_abort_new(ipc_close_probe_process);
    }
    ipc_close_probe_process=0;
    ipc_close_probe_signal=0;
    ipc_close_probe_wait=0;
    return result;
}

static void ipc_send_probe_entry(void *argument) {
    struct process *process=(struct process *)argument;
    uint8_t byte='S';
    int result;
    atomic_u64_store(&ipc_send_probe_state,1);
    result=ipc_send_timeout(process,ipc_send_probe_signal,&byte,1,0,
                            ZEROOS_IPC_TIMEOUT_FOREVER);
    atomic_u64_store(&ipc_send_probe_state,result==1 ? 2 : 3);
}

static void ipc_pipe_probe_entry(void *argument) {
    struct process *process=(struct process *)argument;
    uint8_t byte='W';
    atomic_u64_store(&ipc_pipe_probe_state,1);
    int result=ipc_pipe_write_timeout(process,ipc_pipe_probe_writer,&byte,1,0,
                                      ZEROOS_IPC_TIMEOUT_FOREVER);
    atomic_u64_store(&ipc_pipe_probe_state,result==1 ? 2 : 3);
    while (!atomic_u64_load(&ipc_pipe_probe_release))
        scheduler_yield();
}

static int userspace_ipc_pipe_wakeup_self_test(void) {
    process_id_t pid=0;
    thread_id_t tid=0;
    struct thread *thread=0;
    uint64_t status=~0ULL;
    uint8_t thread_created=0;
    uint8_t blocked_seen=0;
    uint8_t fill[128], first=0;
    uint8_t drain[ZEROOS_SYSCALL_MAX_TRANSFER];
    uint64_t length=0;
    uint32_t stage=0;
    int read_result=-999;
    int drain_result=-999;
    int result=-1;

    ipc_pipe_probe_process=0;
    ipc_pipe_probe_writer=0;
    ipc_pipe_probe_reader=0;
    atomic_u64_init(&ipc_pipe_probe_state,0);
    atomic_u64_init(&ipc_pipe_probe_release,0);
    if (process_create(0,&pid)!=0)
        return -1;
    ipc_pipe_probe_process=process_lookup(pid);
    if (!ipc_pipe_probe_process ||
        process_set_limits(ipc_pipe_probe_process,1,1,4)!=0 ||
        ipc_create_pipe(ipc_pipe_probe_process,&ipc_pipe_probe_writer,
                        &ipc_pipe_probe_reader)!=0)
        goto fail;
    stage=1;
    for (uint32_t i=0; i<sizeof(fill); ++i)
        fill[i]='F';
    for (uint32_t i=0; i<ZEROOS_IPC_PIPE_CAPACITY/sizeof(fill); ++i)
        if (ipc_pipe_write_timeout(ipc_pipe_probe_process,
                                   ipc_pipe_probe_writer,fill,sizeof(fill),
                                   ZEROOS_IPC_FLAG_NONBLOCK,0)!=sizeof(fill))
            goto fail;
    stage=2;
    if (thread_create_kernel(ipc_pipe_probe_process,ipc_pipe_probe_entry,
                             ipc_pipe_probe_process,&tid)!=0)
        goto fail;
    stage=3;
    thread_created=1;
    thread=thread_lookup(tid);
    if (!thread)
        goto release_writer;

    for (uint64_t i=0; i<100000ULL; ++i) {
        uint64_t state=atomic_u64_load(&ipc_pipe_probe_state);
        struct task *task=thread->scheduler_task_id ?
                          task_lookup(thread->scheduler_task_id) : 0;
        if (state==1 && task && task->state==TASK_BLOCKED) {
            blocked_seen=1;
            break;
        }
        if (state>=2)
            break;
        scheduler_yield();
    }
    if (!blocked_seen || atomic_u64_load(&ipc_pipe_probe_state)!=1)
        goto release_writer;
    stage=4;
    read_result=ipc_pipe_read_timeout(ipc_pipe_probe_process,
                                      ipc_pipe_probe_reader,&first,1,
                                      ZEROOS_IPC_FLAG_NONBLOCK,&length,0);
    if (read_result!=1 || length!=1 || first!='F')
        goto release_writer;

    for (uint64_t i=0; i<100000ULL &&
         atomic_u64_load(&ipc_pipe_probe_state)<2; ++i)
        scheduler_yield();
    if (atomic_u64_load(&ipc_pipe_probe_state)!=2)
        goto release_writer;
    for (uint32_t chunk=0;
         chunk<ZEROOS_IPC_PIPE_CAPACITY/sizeof(drain); ++chunk) {
        drain_result=ipc_pipe_read_timeout(ipc_pipe_probe_process,
                                           ipc_pipe_probe_reader,drain,
                                           sizeof(drain),
                                           ZEROOS_IPC_FLAG_NONBLOCK,
                                           &length,0);
        if (drain_result!=(int)sizeof(drain) || length!=sizeof(drain))
            goto release_writer;
        for (uint32_t i=0; i<sizeof(drain); ++i) {
            uint32_t offset=chunk*(uint32_t)sizeof(drain)+i;
            uint8_t expected=offset+1U==ZEROOS_IPC_PIPE_CAPACITY ? 'W' : 'F';
            if (drain[i]!=expected)
                goto release_writer;
        }
    }
    stage=5;
    stage=6;

    if (ipc_close(ipc_pipe_probe_process,ipc_pipe_probe_writer)!=0 ||
        ipc_close(ipc_pipe_probe_process,ipc_pipe_probe_reader)!=0 ||
        ipc_debug_validate()!=0)
        goto release_writer;
    stage=7;
    ipc_pipe_probe_writer=0;
    ipc_pipe_probe_reader=0;
    atomic_u64_store(&ipc_pipe_probe_release,1);
    if (userspace_wait_probe_exit(thread,ipc_pipe_probe_process)!=0 ||
        thread->state!=THREAD_ZOMBIE ||
        ipc_pipe_probe_process->state!=PROCESS_ZOMBIE ||
        userspace_reap_zombie_process(ipc_pipe_probe_process,thread,
                                      &status)!=0 || status!=0 ||
        process_lookup(pid)!=0) {
        thread=0;
        goto fail;
    }
    thread=0;
    thread_created=0;
    ipc_pipe_probe_process=0;
    ipc_pipe_probe_writer=0;
    ipc_pipe_probe_reader=0;
    return 0;

release_writer:
    atomic_u64_store(&ipc_pipe_probe_release,1);
    if (ipc_pipe_probe_process && ipc_pipe_probe_reader) {
        (void)ipc_close(ipc_pipe_probe_process,ipc_pipe_probe_reader);
        ipc_pipe_probe_reader=0;
    }
    if (thread_created && thread)
        (void)userspace_wait_probe_exit(thread,ipc_pipe_probe_process);
fail:
    serial_write_public("ZEROOS: pipe blocked-writer probe failed at stage ");
    userspace_write_decimal(stage);
    serial_write_public(" (read=");
    userspace_write_decimal((uint64_t)(read_result<0 ? -read_result :
                                                        read_result));
    serial_write_public(", length=");
    userspace_write_decimal(length);
    serial_write_public(", byte=");
    userspace_write_decimal(first);
    serial_write_public(", state=");
    userspace_write_decimal(atomic_u64_load(&ipc_pipe_probe_state));
    serial_write_public(", drain=");
    userspace_write_decimal((uint64_t)(drain_result<0 ? -drain_result :
                                                        drain_result));
    serial_write_public(")");
    serial_write_public(".\n");
    if (ipc_pipe_probe_process &&
        ipc_pipe_probe_process->state==PROCESS_ZOMBIE) {
        struct thread *reap_thread=(thread_created && thread &&
                                    thread->process==ipc_pipe_probe_process &&
                                    thread->state==THREAD_ZOMBIE) ? thread : 0;
        if (userspace_reap_zombie_process(ipc_pipe_probe_process,reap_thread,
                                          &status)==0 && reap_thread)
            thread=0;
    } else if (ipc_pipe_probe_process &&
               ipc_pipe_probe_process->state!=PROCESS_UNUSED) {
        if (ipc_pipe_probe_writer)
            (void)ipc_close(ipc_pipe_probe_process,ipc_pipe_probe_writer);
        if (ipc_pipe_probe_reader)
            (void)ipc_close(ipc_pipe_probe_process,ipc_pipe_probe_reader);
        if (ipc_pipe_probe_process->state==PROCESS_NEW)
            (void)process_abort_new(ipc_pipe_probe_process);
    }
    ipc_pipe_probe_process=0;
    ipc_pipe_probe_writer=0;
    ipc_pipe_probe_reader=0;
    return result;
}

static int userspace_ipc_send_wakeup_self_test(void) {
    process_id_t pid=0;
    thread_id_t tid=0;
    struct thread *thread=0;
    uint8_t byte='F';
    uint64_t length=0;
    uint64_t status=~0ULL;
    uint8_t thread_created=0;
    uint8_t blocked_seen=0;
    int result=-1;

    ipc_send_probe_process=0;
    ipc_send_probe_signal=0;
    ipc_send_probe_wait=0;
    atomic_u64_init(&ipc_send_probe_state,0);
    if (process_create(0,&pid)!=0)
        return -1;
    ipc_send_probe_process=process_lookup(pid);
    if (!ipc_send_probe_process ||
        process_set_limits(ipc_send_probe_process,1,1,4)!=0 ||
        ipc_create(ipc_send_probe_process,&ipc_send_probe_signal,
                   &ipc_send_probe_wait)!=0)
        goto fail;
    for (uint32_t i=0; i<ZEROOS_IPC_QUEUE_DEPTH; ++i)
        if (ipc_send(ipc_send_probe_process,ipc_send_probe_signal,&byte,1,
                     ZEROOS_IPC_FLAG_NONBLOCK)!=1)
            goto fail;
    if (thread_create_kernel(ipc_send_probe_process,ipc_send_probe_entry,
                             ipc_send_probe_process,&tid)!=0)
        goto fail;
    thread_created=1;
    thread=thread_lookup(tid);
    if (!thread)
        goto fail;

    for (uint64_t i=0; i<100000ULL; ++i) {
        uint64_t state=atomic_u64_load(&ipc_send_probe_state);
        struct task *task=thread->scheduler_task_id ?
                          task_lookup(thread->scheduler_task_id) : 0;
        if (state==1 && task && task->state==TASK_BLOCKED) {
            blocked_seen=1;
            break;
        }
        if (state>=2)
            break;
        scheduler_yield();
    }
    if (!blocked_seen || atomic_u64_load(&ipc_send_probe_state)!=1 ||
        ipc_receive(ipc_send_probe_process,ipc_send_probe_wait,&byte,
                    sizeof(byte),ZEROOS_IPC_FLAG_NONBLOCK,&length)!=1 ||
        length!=1)
        goto release_sender;
    for (uint64_t i=0; i<100000ULL; ++i) {
        if (atomic_u64_load(&ipc_send_probe_state)>=2)
            break;
        scheduler_yield();
    }
    if (atomic_u64_load(&ipc_send_probe_state)!=2 ||
        userspace_wait_probe_exit(thread,ipc_send_probe_process)!=0 ||
        thread->state!=THREAD_ZOMBIE ||
        ipc_send_probe_process->state!=PROCESS_ZOMBIE ||
        userspace_reap_zombie_process(ipc_send_probe_process,thread,
                                      &status)!=0 || status!=0 ||
        process_lookup(pid)!=0 || ipc_debug_validate()!=0) {
        thread=0;
        goto fail;
    }
    thread=0;
    thread_created=0;
    ipc_send_probe_process=0;
    ipc_send_probe_signal=0;
    ipc_send_probe_wait=0;
    return 0;

release_sender:
    /* Closing the sender cancels a failed blocked-send observation, allowing
     * the temporary process to follow the ordinary zombie/reap path. */
    if (ipc_send_probe_process && ipc_send_probe_signal) {
        (void)ipc_close(ipc_send_probe_process,ipc_send_probe_signal);
        ipc_send_probe_signal=0;
    }
    for (uint64_t i=0; i<100000ULL &&
         atomic_u64_load(&ipc_send_probe_state)<2; ++i)
        scheduler_yield();
fail:
    if (ipc_send_probe_process &&
        ipc_send_probe_process->state==PROCESS_ZOMBIE) {
        struct thread *reap_thread=(thread_created && thread &&
                                    thread->process==ipc_send_probe_process &&
                                    thread->state==THREAD_ZOMBIE) ? thread : 0;
        if (userspace_reap_zombie_process(ipc_send_probe_process,reap_thread,
                                          &status)==0 && reap_thread)
            thread=0;
    } else if (ipc_send_probe_process &&
               ipc_send_probe_process->state==PROCESS_NEW) {
        if (ipc_send_probe_signal)
            (void)ipc_close(ipc_send_probe_process,ipc_send_probe_signal);
        if (ipc_send_probe_wait)
            (void)ipc_close(ipc_send_probe_process,ipc_send_probe_wait);
        (void)process_abort_new(ipc_send_probe_process);
    }
    ipc_send_probe_process=0;
    ipc_send_probe_signal=0;
    ipc_send_probe_wait=0;
    return result;
}

/* ---- Stage 2 FR-USP-11: pipe exact-semantics stress ---- */

static int ipc_mproc_write_pattern(struct process *process, uint32_t id) {
    uint8_t chunk[128];
    uint64_t written=0;

    while (written<ZEROOS_STAGE2_MPROC_BYTES) {
        uint64_t want=ZEROOS_STAGE2_MPROC_BYTES-written;
        int result;
        if (want>sizeof(chunk))
            want=sizeof(chunk);
        for (uint64_t i=0; i<want; ++i)
            chunk[i]=(uint8_t)(((id&1U)<<7)|((written+i)&0x7fU));
        /* Partial transfers are legal: resume at the first unwritten byte
         * so the per-writer stream stays contiguous and in order. */
        result=ipc_pipe_write_timeout(process,ipc_mproc_writer,chunk,want,0,
                                      ZEROOS_IPC_TIMEOUT_FOREVER);
        if (result<0)
            return -1;
        written+=(uint64_t)result;
    }
    return 0;
}

static void ipc_mproc_writer_entry(void *argument, uint32_t id) {
    int result;
    atomic_u64_store(&ipc_mproc_state[id],1);
    result=ipc_mproc_write_pattern((struct process *)argument,id);
    atomic_u64_store(&ipc_mproc_state[id],result==0 ? 2 : 3);
    /* A successful writer keeps the process alive until the drainer has
     * verified the whole stream: exiting would turn the single-owner
     * process into a zombie under the drainer's in-flight reads. */
    if (result==0)
        while (!atomic_u64_load(&ipc_mproc_release))
            scheduler_yield();
}

static void ipc_mproc_writer0_entry(void *argument) {
    ipc_mproc_writer_entry(argument,0);
}

static void ipc_mproc_writer1_entry(void *argument) {
    ipc_mproc_writer_entry(argument,1);
}

/* Two concurrent producers plus this drainer: every byte must arrive
 * exactly once, in each producer's write order, with no corruption. */
static int userspace_ipc_pipe_concurrency_self_test(void) {
    process_id_t pid=0;
    thread_id_t tid[2]={0,0};
    struct thread *threads[2]={0,0};
    uint64_t status=~0ULL;
    uint32_t threads_created=0;
    uint64_t counts[2]={0,0};
    uint64_t total=0;
    uint32_t stage=0;
    int result=-1;

    ipc_mproc_process=0;
    ipc_mproc_writer=0;
    ipc_mproc_reader=0;
    atomic_u64_init(&ipc_mproc_state[0],0);
    atomic_u64_init(&ipc_mproc_state[1],0);
    atomic_u64_init(&ipc_mproc_release,0);
    if (process_create(0,&pid)!=0)
        return -1;
    ipc_mproc_process=process_lookup(pid);
    stage=1;
    if (!ipc_mproc_process ||
        process_set_limits(ipc_mproc_process,2,1,4)!=0 ||
        ipc_create_pipe(ipc_mproc_process,&ipc_mproc_writer,
                        &ipc_mproc_reader)!=0)
        goto fail;
    stage=2;
    if (thread_create_kernel(ipc_mproc_process,ipc_mproc_writer0_entry,
                             ipc_mproc_process,&tid[0])!=0)
        goto fail;
    threads_created=1;
    stage=3;
    if (thread_create_kernel(ipc_mproc_process,ipc_mproc_writer1_entry,
                             ipc_mproc_process,&tid[1])!=0)
        goto fail;
    threads_created=2;
    threads[0]=thread_lookup(tid[0]);
    threads[1]=thread_lookup(tid[1]);
    if (!threads[0] || !threads[1])
        goto fail;
    stage=4;
    while (total<2U*ZEROOS_STAGE2_MPROC_BYTES) {
        uint8_t buf[ZEROOS_SYSCALL_MAX_TRANSFER];
        uint64_t length=0;
        int read_result=ipc_pipe_read_timeout(ipc_mproc_process,
                                              ipc_mproc_reader,buf,
                                              sizeof(buf),0,&length,500);
        if (read_result==-ZEROOS_ETIMEDOUT) {
            stage=5;
            goto fail;
        }
        if (read_result<0 || length==0 || length!=(uint64_t)read_result) {
            stage=6;
            goto fail;
        }
        for (uint64_t i=0; i<length; ++i) {
            uint8_t byte=buf[i];
            uint32_t id=byte>>7;
            if (id>1U || (byte&0x7fU)!=(uint8_t)(counts[id]&0x7fU)) {
                stage=7;
                goto fail;
            }
            ++counts[id];
        }
        total+=length;
    }
    stage=8;
    if (counts[0]!=ZEROOS_STAGE2_MPROC_BYTES ||
        counts[1]!=ZEROOS_STAGE2_MPROC_BYTES)
        goto fail;
    for (uint64_t i=0; i<100000ULL; ++i) {
        if (atomic_u64_load(&ipc_mproc_state[0])==2 &&
            atomic_u64_load(&ipc_mproc_state[1])==2)
            break;
        scheduler_yield();
    }
    if (atomic_u64_load(&ipc_mproc_state[0])!=2 ||
        atomic_u64_load(&ipc_mproc_state[1])!=2) {
        stage=9;
        goto fail;
    }
    stage=10;
    /* Release the spinning writers so they can exit and publish the
     * process zombie the reap below waits for. */
    atomic_u64_store(&ipc_mproc_release,1);
    for (uint64_t i=0; i<100000ULL; ++i) {
        if (threads[0]->state==THREAD_ZOMBIE &&
            threads[1]->state==THREAD_ZOMBIE &&
            ipc_mproc_process->state==PROCESS_ZOMBIE)
            break;
        scheduler_yield();
    }
    if (threads[0]->state!=THREAD_ZOMBIE || threads[1]->state!=THREAD_ZOMBIE ||
        ipc_mproc_process->state!=PROCESS_ZOMBIE ||
        ipc_debug_validate()!=0)
        goto fail;
    stage=11;
    if (userspace_reap_two_thread_process(ipc_mproc_process,threads[0],
                                          threads[1],&status)!=0) {
        stage=12;
        goto fail;
    }
    if (status!=0 || process_lookup(pid)!=0) {
        stage=13;
        goto fail;
    }
    threads_created=0;
    ipc_mproc_process=0;
    ipc_mproc_writer=0;
    ipc_mproc_reader=0;
    return 0;

fail:
    /* Closing either handle wakes a blocked producer with EPIPE, and the
     * release flag frees a spinner, so every spawned thread can reach its
     * exit path before the slot is reclaimed. */
    atomic_u64_store(&ipc_mproc_release,1);
    if (ipc_mproc_process && ipc_mproc_reader) {
        (void)ipc_close(ipc_mproc_process,ipc_mproc_reader);
        ipc_mproc_reader=0;
    }
    if (ipc_mproc_process && ipc_mproc_writer) {
        (void)ipc_close(ipc_mproc_process,ipc_mproc_writer);
        ipc_mproc_writer=0;
    }
    for (uint32_t t=0; t<threads_created; ++t)
        if (threads[t])
            (void)userspace_wait_probe_exit(threads[t],ipc_mproc_process);
    if (ipc_mproc_process && ipc_mproc_process->state==PROCESS_ZOMBIE) {
        if (threads_created==2 && threads[0] && threads[1] &&
            threads[0]->state==THREAD_ZOMBIE &&
            threads[1]->state==THREAD_ZOMBIE)
            (void)userspace_reap_two_thread_process(ipc_mproc_process,
                                                    threads[0],threads[1],
                                                    &status);
        else if (threads_created==1 && threads[0] &&
                 threads[0]->state==THREAD_ZOMBIE)
            (void)userspace_reap_zombie_process(ipc_mproc_process,threads[0],
                                                &status);
    } else if (ipc_mproc_process &&
               ipc_mproc_process->state==PROCESS_NEW) {
        (void)process_abort_new(ipc_mproc_process);
    }
    serial_write_public("ZEROOS: pipe multi-producer probe failed at stage ");
    userspace_write_decimal(stage);
    serial_write_public(" (t0_state=");
    userspace_write_decimal(threads[0] ? threads[0]->state : 99);
    serial_write_public(" t0_sched=");
    userspace_write_decimal(threads[0] ?
                            (uint64_t)threads[0]->scheduler_task_id : 99);
    serial_write_public(" t1_state=");
    userspace_write_decimal(threads[1] ? threads[1]->state : 99);
    serial_write_public(" t1_sched=");
    userspace_write_decimal(threads[1] ?
                            (uint64_t)threads[1]->scheduler_task_id : 99);
    serial_write_public(" proc=");
    userspace_write_decimal(ipc_mproc_process ?
                            ipc_mproc_process->state : 99);
    serial_write_public(").\n");
    ipc_mproc_process=0;
    ipc_mproc_writer=0;
    ipc_mproc_reader=0;
    return result;
}

static void ipc_race_reader_entry(void *argument) {
    struct process *process=(struct process *)argument;
    uint8_t byte=0;
    uint64_t length=0;
    int result;
    atomic_u64_store(&ipc_race_state,1);
    result=ipc_pipe_read_timeout(process,ipc_race_peer,&byte,1,0,&length,
                                 ZEROOS_IPC_TIMEOUT_FOREVER);
    atomic_u64_store(&ipc_race_state,result==-ZEROOS_EPIPE ? 2 : 3);
}

static void ipc_race_writer_entry(void *argument) {
    struct process *process=(struct process *)argument;
    uint8_t byte='W';
    int result;
    atomic_u64_store(&ipc_race_state,1);
    result=ipc_pipe_write_timeout(process,ipc_race_local,&byte,1,0,
                                  ZEROOS_IPC_TIMEOUT_FOREVER);
    atomic_u64_store(&ipc_race_state,result==-ZEROOS_EPIPE ? 2 : 3);
}

static void ipc_race_timeout_writer_entry(void *argument) {
    struct process *process=(struct process *)argument;
    uint8_t byte='T';
    int result;
    atomic_u64_store(&ipc_race_state,1);
    if (ipc_race_sleep_ticks)
        (void)task_sleep_ticks(ipc_race_sleep_ticks);
    result=ipc_pipe_write_timeout(process,ipc_race_local,&byte,1,0,
                                  ZEROOS_IPC_TIMEOUT_FOREVER);
    atomic_u64_store(&ipc_race_state,result==1 ? 2 : 3);
    /* Keep the process alive through the drainer's exactly-once rechecks;
     * exiting first would zombie it and turn them into EINVAL. */
    if (result==1)
        while (!atomic_u64_load(&ipc_race_release))
            scheduler_yield();
}

/* MICRO-REQ section 15 stress: close during blocked operations (both
 * directions) and a writer wake racing a reader timeout. */
static int userspace_ipc_pipe_race_self_test(void) {
    static const uint8_t race_fill[ZEROOS_SYSCALL_MAX_TRANSFER]={0};
    int overall=-1;

    for (uint32_t iter=0; iter<4U; ++iter) {
        process_id_t pid=0;
        thread_id_t tid=0;
        struct thread *thread=0;
        uint64_t status=~0ULL;
        uint8_t thread_created=0;
        uint8_t blocked_seen=0;
        uint8_t reader_variant=(iter&1U)==0;
        uint32_t stage=0;
        int result=-1;

        atomic_u64_init(&ipc_race_state,0);
        atomic_u64_init(&ipc_race_release,0);
        ipc_race_local=0;
        ipc_race_peer=0;
        ipc_race_process=0;
        if (process_create(0,&pid)!=0)
            goto out;
        ipc_race_process=process_lookup(pid);
        stage=1;
        if (!ipc_race_process ||
            process_set_limits(ipc_race_process,1,1,4)!=0 ||
            ipc_create_pipe(ipc_race_process,&ipc_race_local,
                            &ipc_race_peer)!=0)
            goto iter_fail;
        stage=2;
        if (reader_variant) {
            if (thread_create_kernel(ipc_race_process,ipc_race_reader_entry,
                                     ipc_race_process,&tid)!=0)
                goto iter_fail;
        } else {
            for (uint32_t w=0;
                 w<ZEROOS_IPC_PIPE_CAPACITY/ZEROOS_SYSCALL_MAX_TRANSFER; ++w)
                if (ipc_pipe_write_timeout(ipc_race_process,ipc_race_local,
                                           race_fill,sizeof(race_fill),
                                           ZEROOS_IPC_FLAG_NONBLOCK,0)
                        !=(int)sizeof(race_fill))
                    goto iter_fail;
            if (thread_create_kernel(ipc_race_process,ipc_race_writer_entry,
                                     ipc_race_process,&tid)!=0)
                goto iter_fail;
        }
        thread_created=1;
        thread=thread_lookup(tid);
        if (!thread)
            goto iter_fail;
        stage=3;
        for (uint64_t i=0; i<100000ULL; ++i) {
            uint64_t state=atomic_u64_load(&ipc_race_state);
            struct task *task=thread->scheduler_task_id ?
                              task_lookup(thread->scheduler_task_id) : 0;
            if (state==1 && task && task->state==TASK_BLOCKED) {
                blocked_seen=1;
                break;
            }
            if (state>=2)
                break;
            scheduler_yield();
        }
        if (!blocked_seen || atomic_u64_load(&ipc_race_state)!=1) {
            stage=4;
            goto iter_fail;
        }
        stage=5;
        /* Closing the opposite handle is the wakeup under test. */
        if (reader_variant) {
            if (ipc_close(ipc_race_process,ipc_race_local)!=0) {
                stage=6;
                goto iter_fail;
            }
            ipc_race_local=0;
        } else {
            if (ipc_close(ipc_race_process,ipc_race_peer)!=0) {
                stage=7;
                goto iter_fail;
            }
            ipc_race_peer=0;
        }
        for (uint64_t i=0; i<100000ULL &&
             atomic_u64_load(&ipc_race_state)<2; ++i)
            scheduler_yield();
        if (atomic_u64_load(&ipc_race_state)!=2) {
            stage=8;
            goto iter_fail;
        }
        stage=9;
        if (userspace_wait_probe_exit(thread,ipc_race_process)!=0 ||
            thread->state!=THREAD_ZOMBIE ||
            ipc_race_process->state!=PROCESS_ZOMBIE ||
            userspace_reap_zombie_process(ipc_race_process,thread,&status)!=0 ||
            status!=0 || process_lookup(pid)!=0) {
            thread=0;
            goto iter_fail;
        }
        continue;

iter_fail:
        result=-1;
        (void)result;
        if (ipc_race_process && ipc_race_local) {
            (void)ipc_close(ipc_race_process,ipc_race_local);
            ipc_race_local=0;
        }
        if (ipc_race_process && ipc_race_peer) {
            (void)ipc_close(ipc_race_process,ipc_race_peer);
            ipc_race_peer=0;
        }
        if (thread_created && thread && ipc_race_process)
            (void)userspace_wait_probe_exit(thread,ipc_race_process);
        if (ipc_race_process && ipc_race_process->state==PROCESS_ZOMBIE) {
            struct thread *reap_thread=(thread_created && thread &&
                                        thread->process==ipc_race_process &&
                                        thread->state==THREAD_ZOMBIE) ?
                                       thread : 0;
            if (userspace_reap_zombie_process(ipc_race_process,reap_thread,
                                              &status)==0 && reap_thread)
                thread=0;
        } else if (ipc_race_process &&
                   ipc_race_process->state==PROCESS_NEW) {
            (void)process_abort_new(ipc_race_process);
        }
        serial_write_public(
            "ZEROOS: pipe close-race probe failed at stage ");
        userspace_write_decimal(stage);
        serial_write_public(".\n");
        ipc_race_process=0;
        ipc_race_local=0;
        ipc_race_peer=0;
        goto out;
    }

    /* Timeout-vs-wake: a delayed writer races the reader's deadline; the
     * byte must be observed exactly once whether the wake or the timeout
     * wins. */
    for (uint32_t iter=0; iter<8U; ++iter) {
        process_id_t pid=0;
        thread_id_t tid=0;
        struct thread *thread=0;
        uint64_t status=~0ULL;
        uint8_t thread_created=0;
        uint32_t stage=0;
        uint8_t got=0;
        uint64_t length=0;
        int read_result;
        int result=-1;

        atomic_u64_init(&ipc_race_state,0);
        atomic_u64_init(&ipc_race_release,0);
        ipc_race_local=0;
        ipc_race_peer=0;
        ipc_race_process=0;
        ipc_race_sleep_ticks=2+(iter%3U);
        if (process_create(0,&pid)!=0)
            goto out;
        ipc_race_process=process_lookup(pid);
        stage=1;
        if (!ipc_race_process ||
            process_set_limits(ipc_race_process,1,1,4)!=0 ||
            ipc_create_pipe(ipc_race_process,&ipc_race_local,
                            &ipc_race_peer)!=0)
            goto timeout_fail;
        stage=2;
        if (thread_create_kernel(ipc_race_process,
                                 ipc_race_timeout_writer_entry,
                                 ipc_race_process,&tid)!=0)
            goto timeout_fail;
        thread_created=1;
        thread=thread_lookup(tid);
        if (!thread)
            goto timeout_fail;
        stage=3;
        read_result=ipc_pipe_read_timeout(ipc_race_process,ipc_race_peer,
                                          &got,1,0,&length,3);
        if (read_result==1) {
            if (length!=1 || got!='T') {
                stage=4;
                goto timeout_fail;
            }
        } else if (read_result==-ZEROOS_ETIMEDOUT) {
            for (uint64_t i=0; i<100000ULL &&
                 atomic_u64_load(&ipc_race_state)<2; ++i)
                scheduler_yield();
            if (atomic_u64_load(&ipc_race_state)!=2) {
                stage=5;
                goto timeout_fail;
            }
            if (ipc_pipe_read_timeout(ipc_race_process,ipc_race_peer,&got,1,
                                      ZEROOS_IPC_FLAG_NONBLOCK,&length,0)!=1
                    || length!=1 || got!='T') {
                stage=6;
                goto timeout_fail;
            }
        } else {
            stage=7;
            goto timeout_fail;
        }
        stage=8;
        for (uint64_t i=0; i<100000ULL &&
             atomic_u64_load(&ipc_race_state)<2; ++i)
            scheduler_yield();
        if (atomic_u64_load(&ipc_race_state)!=2) {
            stage=9;
            goto timeout_fail;
        }
        /* Exactly once: a second nonblocking read must find nothing. */
        if (ipc_pipe_read_timeout(ipc_race_process,ipc_race_peer,&got,1,
                                  ZEROOS_IPC_FLAG_NONBLOCK,&length,0)
                !=-ZEROOS_EAGAIN) {
            stage=10;
            goto timeout_fail;
        }
        stage=11;
        atomic_u64_store(&ipc_race_release,1);
        if (userspace_wait_probe_exit(thread,ipc_race_process)!=0 ||
            thread->state!=THREAD_ZOMBIE ||
            ipc_race_process->state!=PROCESS_ZOMBIE ||
            userspace_reap_zombie_process(ipc_race_process,thread,&status)!=0 ||
            status!=0 || process_lookup(pid)!=0) {
            thread=0;
            goto timeout_fail;
        }
        continue;

timeout_fail:
        (void)result;
        atomic_u64_store(&ipc_race_release,1);
        if (ipc_race_process && ipc_race_local) {
            (void)ipc_close(ipc_race_process,ipc_race_local);
            ipc_race_local=0;
        }
        if (ipc_race_process && ipc_race_peer) {
            (void)ipc_close(ipc_race_process,ipc_race_peer);
            ipc_race_peer=0;
        }
        if (thread_created && thread && ipc_race_process)
            (void)userspace_wait_probe_exit(thread,ipc_race_process);
        if (ipc_race_process && ipc_race_process->state==PROCESS_ZOMBIE) {
            struct thread *reap_thread=(thread_created && thread &&
                                        thread->process==ipc_race_process &&
                                        thread->state==THREAD_ZOMBIE) ?
                                       thread : 0;
            if (userspace_reap_zombie_process(ipc_race_process,reap_thread,
                                              &status)==0 && reap_thread)
                thread=0;
        } else if (ipc_race_process &&
                   ipc_race_process->state==PROCESS_NEW) {
            (void)process_abort_new(ipc_race_process);
        }
        serial_write_public(
            "ZEROOS: pipe timeout-race probe failed at stage ");
        userspace_write_decimal(stage);
        serial_write_public(".\n");
        ipc_race_process=0;
        ipc_race_local=0;
        ipc_race_peer=0;
        goto out;
    }
    overall=0;
out:
    ipc_race_process=0;
    ipc_race_local=0;
    ipc_race_peer=0;
    ipc_race_sleep_ticks=0;
    return overall;
}

/* ---- Stage 2 FR-USP-15: event pending/delivery ordering ---- */

static int userspace_event_ordering_self_test(struct process *process) {
    zeroos_ipc_handle_t signal_handle=0;
    zeroos_ipc_handle_t wait_handle=0;

    if (!process || ipc_create_event(process,&signal_handle,&wait_handle)!=0)
        return -1;
    /* Fresh event: nothing pending. */
    if (ipc_event_wait_timeout(process,wait_handle,
                               ZEROOS_IPC_FLAG_NONBLOCK,0)!=-ZEROOS_EAGAIN)
        goto fail;
    /* One signal creates one pending occurrence; a second signal coalesces
     * into it instead of queueing a duplicate delivery. */
    if (ipc_event_signal(process,signal_handle,0)!=1 ||
        ipc_event_signal(process,signal_handle,0)!=0)
        goto fail;
    /* Delivery consumes the occurrence exactly once. */
    if (ipc_event_wait_timeout(process,wait_handle,
                               ZEROOS_IPC_FLAG_NONBLOCK,0)!=1 ||
        ipc_event_wait_timeout(process,wait_handle,
                               ZEROOS_IPC_FLAG_NONBLOCK,0)!=-ZEROOS_EAGAIN)
        goto fail;
    /* PEEK observes the pending occurrence without consuming it. */
    if (ipc_event_signal(process,signal_handle,0)!=1 ||
        ipc_event_wait_timeout(process,wait_handle,
                               ZEROOS_IPC_FLAG_NONBLOCK|
                               ZEROOS_IPC_FLAG_PEEK,0)!=1 ||
        ipc_event_wait_timeout(process,wait_handle,
                               ZEROOS_IPC_FLAG_NONBLOCK,0)!=1 ||
        ipc_event_wait_timeout(process,wait_handle,
                               ZEROOS_IPC_FLAG_NONBLOCK,0)!=-ZEROOS_EAGAIN)
        goto fail;
    /* Signal-before-wait: pending state survives until a waiter consumes
     * it, so the blocking wait returns immediately (no lost wakeup). */
    if (ipc_event_signal(process,signal_handle,0)!=1 ||
        ipc_event_wait_timeout(process,wait_handle,0,
                               ZEROOS_IPC_TIMEOUT_FOREVER)!=1 ||
        ipc_event_wait_timeout(process,wait_handle,
                               ZEROOS_IPC_FLAG_NONBLOCK,0)!=-ZEROOS_EAGAIN)
        goto fail;
    /* A finite timeout on an empty event expires without fabricating a
     * delivery, and the next signal is still observed exactly once. */
    if (ipc_event_wait_timeout(process,wait_handle,0,1)!=-ZEROOS_ETIMEDOUT)
        goto fail;
    if (ipc_event_signal(process,signal_handle,0)!=1 ||
        ipc_event_wait_timeout(process,wait_handle,
                               ZEROOS_IPC_FLAG_NONBLOCK,0)!=1 ||
        ipc_event_wait_timeout(process,wait_handle,
                               ZEROOS_IPC_FLAG_NONBLOCK,0)!=-ZEROOS_EAGAIN)
        goto fail;
    if (ipc_close(process,signal_handle)!=0)
        goto fail;
    signal_handle=0;
    if (ipc_close(process,wait_handle)!=0)
        goto fail;
    return 0;

fail:
    if (signal_handle)
        (void)ipc_close(process,signal_handle);
    if (wait_handle)
        (void)ipc_close(process,wait_handle);
    return -1;
}

/* ---- Stage 2 FR-USP-15: signal/wait exact accounting + race ---- */

static void ipc_evacc_waiter_entry(void *argument) {
    struct process *process=(struct process *)argument;
    atomic_u64_store(&ipc_evacc_state,1);
    for (uint32_t i=0; i<32; ++i) {
        int result=ipc_event_wait_timeout(process,ipc_evacc_wait,0,
                                          ZEROOS_IPC_TIMEOUT_FOREVER);
        if (result!=1) {
            atomic_u64_store(&ipc_evacc_state,3);
            return;
        }
        atomic_u64_store(&ipc_evacc_count,
                         atomic_u64_load(&ipc_evacc_count)+1U);
    }
    atomic_u64_store(&ipc_evacc_state,2);
}

/* Ping-pong: each of 32 signals must produce exactly one wakeup, in order
 * with the consumption of the previous one - no lost and no duplicate
 * wakeups under a continuously blocked waiter. */
static int userspace_event_accounting_self_test(void) {
    process_id_t pid=0;
    thread_id_t tid=0;
    struct thread *thread=0;
    uint64_t status=~0ULL;
    uint8_t thread_created=0;
    uint32_t stage=0;
    int result=-1;

    ipc_evacc_process=0;
    ipc_evacc_signal=0;
    ipc_evacc_wait=0;
    atomic_u64_init(&ipc_evacc_count,0);
    atomic_u64_init(&ipc_evacc_state,0);
    if (process_create(0,&pid)!=0)
        return -1;
    ipc_evacc_process=process_lookup(pid);
    stage=1;
    if (!ipc_evacc_process ||
        process_set_limits(ipc_evacc_process,1,1,4)!=0 ||
        ipc_create_event(ipc_evacc_process,&ipc_evacc_signal,
                         &ipc_evacc_wait)!=0)
        goto fail;
    stage=2;
    if (thread_create_kernel(ipc_evacc_process,ipc_evacc_waiter_entry,
                             ipc_evacc_process,&tid)!=0)
        goto fail;
    thread_created=1;
    thread=thread_lookup(tid);
    if (!thread)
        goto fail;
    stage=3;
    for (uint32_t round=0; round<32; ++round) {
        uint64_t spins=0;
        while (atomic_u64_load(&ipc_evacc_count)!=round) {
            if (atomic_u64_load(&ipc_evacc_state)>=3 ||
                ++spins>1000000ULL) {
                stage=4;
                goto fail;
            }
            scheduler_yield();
        }
        /* Pending must be clear here: a coalesced signal would mean the
         * previous wakeup was never consumed (duplicate/lost accounting). */
        if (ipc_event_signal(ipc_evacc_process,ipc_evacc_signal,0)!=1) {
            stage=5;
            goto fail;
        }
        spins=0;
        while (atomic_u64_load(&ipc_evacc_count)!=round+1U) {
            if (atomic_u64_load(&ipc_evacc_state)>=3 ||
                ++spins>1000000ULL) {
                stage=6;
                goto fail;
            }
            scheduler_yield();
        }
    }
    stage=7;
    for (uint64_t i=0; i<100000ULL &&
         atomic_u64_load(&ipc_evacc_state)<2; ++i)
        scheduler_yield();
    if (atomic_u64_load(&ipc_evacc_state)!=2) {
        stage=8;
        goto fail;
    }
    stage=9;
    if (userspace_wait_probe_exit(thread,ipc_evacc_process)!=0 ||
        thread->state!=THREAD_ZOMBIE ||
        ipc_evacc_process->state!=PROCESS_ZOMBIE ||
        userspace_reap_zombie_process(ipc_evacc_process,thread,&status)!=0 ||
        status!=0 || process_lookup(pid)!=0 || ipc_debug_validate()!=0) {
        thread=0;
        goto fail;
    }
    thread=0;
    thread_created=0;
    ipc_evacc_process=0;
    ipc_evacc_signal=0;
    ipc_evacc_wait=0;
    return 0;

fail:
    if (thread_created && ipc_evacc_process && ipc_evacc_signal) {
        (void)ipc_close(ipc_evacc_process,ipc_evacc_signal);
        ipc_evacc_signal=0;
        for (uint64_t i=0; i<100000ULL && thread &&
             atomic_u64_load(&ipc_evacc_state)<2; ++i)
            scheduler_yield();
    }
    if (ipc_evacc_process && ipc_evacc_process->state==PROCESS_ZOMBIE) {
        struct thread *reap_thread=(thread_created && thread &&
                                    thread->process==ipc_evacc_process &&
                                    thread->state==THREAD_ZOMBIE) ? thread : 0;
        if (userspace_reap_zombie_process(ipc_evacc_process,reap_thread,
                                          &status)==0 && reap_thread)
            thread=0;
    } else if (ipc_evacc_process &&
               ipc_evacc_process->state==PROCESS_NEW) {
        if (ipc_evacc_signal)
            (void)ipc_close(ipc_evacc_process,ipc_evacc_signal);
        if (ipc_evacc_wait)
            (void)ipc_close(ipc_evacc_process,ipc_evacc_wait);
        (void)process_abort_new(ipc_evacc_process);
    }
    serial_write_public("ZEROOS: event accounting probe failed at stage ");
    userspace_write_decimal(stage);
    serial_write_public(".\n");
    ipc_evacc_process=0;
    ipc_evacc_signal=0;
    ipc_evacc_wait=0;
    return result;
}

static void ipc_evtmr_waiter_entry(void *argument) {
    struct process *process=(struct process *)argument;
    int result;
    atomic_u64_store(&ipc_evtmr_state,1);
    result=ipc_event_wait_timeout(process,ipc_evtmr_wait,0,3);
    if (result==1) {
        /* Consumed the raced signal: nothing may be deliverable again.
         * The recheck runs here because this thread's exit turns the
         * single-thread process into a zombie, which later IPC calls on
         * it would reject. */
        int recheck=ipc_event_wait_timeout(process,ipc_evtmr_wait,
                                           ZEROOS_IPC_FLAG_NONBLOCK,0);
        atomic_u64_store(&ipc_evtmr_state,
                         recheck==-ZEROOS_EAGAIN ? 2 : 5);
        return;
    }
    if (result==-ZEROOS_ETIMEDOUT) {
        /* Timed out before the signal: the signal still has to land exactly
         * once (main always signals exactly once), so consume it here and
         * prove no duplicate delivery follows. */
        int consume=ipc_event_wait_timeout(process,ipc_evtmr_wait,0,
                                           ZEROOS_IPC_TIMEOUT_FOREVER);
        int again=ipc_event_wait_timeout(process,ipc_evtmr_wait,
                                         ZEROOS_IPC_FLAG_NONBLOCK,0);
        atomic_u64_store(&ipc_evtmr_state,
                         (consume==1 && again==-ZEROOS_EAGAIN) ? 4 : 6);
        return;
    }
    atomic_u64_store(&ipc_evtmr_state,3);
}

/* Wake/timeout race: a signal delivered near the waiter's deadline must
 * either win (consumed once) or lose (pending exactly once afterwards). */
static int userspace_event_timeout_race_self_test(void) {
    int overall=-1;

    for (uint32_t iter=0; iter<8U; ++iter) {
        process_id_t pid=0;
        thread_id_t tid=0;
        struct thread *thread=0;
        uint64_t status=~0ULL;
        uint8_t thread_created=0;
        uint32_t stage=0;
        uint64_t state;
        int result=-1;

        ipc_evtmr_process=0;
        ipc_evtmr_signal=0;
        ipc_evtmr_wait=0;
        atomic_u64_init(&ipc_evtmr_state,0);
        if (process_create(0,&pid)!=0)
            goto out;
        ipc_evtmr_process=process_lookup(pid);
        stage=1;
        if (!ipc_evtmr_process ||
            process_set_limits(ipc_evtmr_process,1,1,4)!=0 ||
            ipc_create_event(ipc_evtmr_process,&ipc_evtmr_signal,
                             &ipc_evtmr_wait)!=0)
            goto iter_fail;
        stage=2;
        if (thread_create_kernel(ipc_evtmr_process,ipc_evtmr_waiter_entry,
                                 ipc_evtmr_process,&tid)!=0)
            goto iter_fail;
        thread_created=1;
        thread=thread_lookup(tid);
        if (!thread)
            goto iter_fail;
        stage=3;
        (void)task_sleep_ticks(3);
        if (ipc_event_signal(ipc_evtmr_process,ipc_evtmr_signal,0)!=1) {
            stage=4;
            goto iter_fail;
        }
        for (uint64_t i=0; i<100000ULL &&
             atomic_u64_load(&ipc_evtmr_state)<2; ++i)
            scheduler_yield();
        state=atomic_u64_load(&ipc_evtmr_state);
        /* The waiter performs its own exactly-once rechecks while it is
         * still the live thread of the process; state 2 = signal won and
         * reverified empty, state 4 = timeout won, signal landed later and
         * was consumed exactly once. 5/6 = recheck violated, 3 = wrong
         * errno. */
        if (state!=2 && state!=4) {
            serial_write_public("ZEROOS: evtmr waiter state=");
            userspace_write_decimal(state);
            serial_write_public(".\n");
            stage=5;
            goto iter_fail;
        }
        stage=8;
        if (userspace_wait_probe_exit(thread,ipc_evtmr_process)!=0 ||
            thread->state!=THREAD_ZOMBIE ||
            ipc_evtmr_process->state!=PROCESS_ZOMBIE ||
            userspace_reap_zombie_process(ipc_evtmr_process,thread,&status)!=0 ||
            status!=0 || process_lookup(pid)!=0) {
            thread=0;
            goto iter_fail;
        }
        continue;

iter_fail:
        (void)result;
        if (ipc_evtmr_process && ipc_evtmr_signal) {
            (void)ipc_close(ipc_evtmr_process,ipc_evtmr_signal);
            ipc_evtmr_signal=0;
        }
        if (ipc_evtmr_process && ipc_evtmr_wait) {
            (void)ipc_close(ipc_evtmr_process,ipc_evtmr_wait);
            ipc_evtmr_wait=0;
        }
        if (thread_created && thread && ipc_evtmr_process)
            (void)userspace_wait_probe_exit(thread,ipc_evtmr_process);
        if (ipc_evtmr_process && ipc_evtmr_process->state==PROCESS_ZOMBIE) {
            struct thread *reap_thread=(thread_created && thread &&
                                        thread->process==ipc_evtmr_process &&
                                        thread->state==THREAD_ZOMBIE) ?
                                       thread : 0;
            if (userspace_reap_zombie_process(ipc_evtmr_process,reap_thread,
                                              &status)==0 && reap_thread)
                thread=0;
        } else if (ipc_evtmr_process &&
                   ipc_evtmr_process->state==PROCESS_NEW) {
            (void)process_abort_new(ipc_evtmr_process);
        }
        serial_write_public(
            "ZEROOS: event timeout-race probe failed at stage ");
        userspace_write_decimal(stage);
        serial_write_public(".\n");
        ipc_evtmr_process=0;
        ipc_evtmr_signal=0;
        ipc_evtmr_wait=0;
        goto out;
    }
    overall=0;
out:
    ipc_evtmr_process=0;
    ipc_evtmr_signal=0;
    ipc_evtmr_wait=0;
    return overall;
}

static int userspace_resource_self_test(struct process *process) {
    struct zeroos_ipc_pair pairs[ZEROOS_IPC_MAX_ENDPOINTS/2U];
    zeroos_shmem_handle_t shmem_handles[ZEROOS_SHMEM_MAX_OBJECTS];
    process_id_t first_pid=0;
    process_id_t second_pid=0;
    struct process *first=0;
    struct process *second=0;
    uint32_t pair_count=0;
    uint32_t shmem_count=0;
    int result=-1;

    if (!process || process_set_limits(process,4,1,16)!=0)
        return -1;
    if (process_create(process,&first_pid)!=0)
        goto restore_limit;
    first=process_lookup(first_pid);
    if (!first || first->state!=PROCESS_NEW)
        goto cleanup_children;
    if (process_create(process,&second_pid)==0) {
        second=process_lookup(second_pid);
        goto cleanup_children;
    }
    if (process_abort_new(first)!=0)
        goto restore_limit;
    first=0;
    if (process_set_limits(process,4,4,16)!=0)
        return -1;

    while (pair_count<ZEROOS_IPC_MAX_ENDPOINTS/2U) {
        if (ipc_create(process,&pairs[pair_count].local,
                       &pairs[pair_count].peer)!=0)
            goto cleanup_ipc;
        ++pair_count;
    }
    {
        zeroos_ipc_handle_t extra_local=0;
        zeroos_ipc_handle_t extra_peer=0;
        if (ipc_create(process,&extra_local,&extra_peer)!=-ZEROOS_ENOMEM)
            goto cleanup_ipc;
    }
    while (shmem_count<ZEROOS_SHMEM_MAX_OBJECTS) {
        if (shmem_create(process,VMM_PAGE_SIZE,0,
                         &shmem_handles[shmem_count])!=0)
            goto cleanup_shmem;
        ++shmem_count;
    }
    {
        zeroos_shmem_handle_t extra=0;
        if (shmem_create(process,VMM_PAGE_SIZE,0,&extra)!=-ZEROOS_ENOMEM) {
            if (extra)
                (void)shmem_close(process,extra);
            goto cleanup_shmem;
        }
    }
    result=0;

cleanup_shmem:
    while (shmem_count) {
        --shmem_count;
        (void)shmem_close(process,shmem_handles[shmem_count]);
    }
    if (result==0 && shmem_debug_validate()!=0)
        result=-1;

cleanup_ipc:
    while (pair_count) {
        --pair_count;
        (void)ipc_close(process,pairs[pair_count].local);
        (void)ipc_close(process,pairs[pair_count].peer);
    }
    if (result==0 && ipc_debug_validate()!=0)
        result=-1;
    return result;

cleanup_children:
    if (second && second->state==PROCESS_NEW)
        (void)process_abort_new(second);
    if (first && first->state==PROCESS_NEW)
        (void)process_abort_new(first);
restore_limit:
    (void)process_set_limits(process,4,4,16);
    return -1;
}

static void userspace_release_page(struct process *process,
                                   uint64_t virtual_address,
                                   void *physical) {
    if (process_address_space_unmap_page(process,virtual_address)==0 &&
        physical)
        page_free(physical);
}

static int userspace_start_manager(void) {
    uint64_t image_size=0;
    uint64_t pid=0;
    uint64_t controller_pid=0;
    thread_id_t tid=0;
    struct process *process=0;
    struct process *controller=0;
    struct thread *thread=0;
    struct zeroos_elf_load_result load_result={0};
    void *stack_page=0;
    zeroos_ipc_handle_t signal_handle=0;
    zeroos_ipc_handle_t wait_handle=0;
    zeroos_ipc_handle_t manager_wait=0;
    uint8_t image_loaded=0;
    uint8_t stack_mapped=0;

    if (manager_started)
        return 0;
    if (process_create(0,&controller_pid)!=0)
        return -1;
    controller=process_lookup(controller_pid);
    if (!controller || process_set_limits(controller,1,1,4)!=0 ||
        ipc_create_event(controller,&signal_handle,&wait_handle)!=0)
        goto fail;
    if (process_create(0,&pid)!=0)
        goto fail;
    process=process_lookup(pid);
    if (!process || process_set_limits(process,1,2,8)!=0 ||
        ipc_grant_rights(controller,wait_handle,process->pid,
                         ZEROOS_IPC_RIGHT_RECV,&manager_wait)!=0)
        goto fail;
    image_size=build_manager_elf(manager_wait);
    if (!image_size ||
        elf_load_image(process,manager_elf_image,image_size,ZEROOS_USER_BASE,
                        ZEROOS_ELF_LOAD_STATIC,&load_result)!=0 ||
        load_result.entry!=ZEROOS_USER_CODE_BASE+MANAGER_ELF_ENTRY_OFFSET)
        goto fail;
    image_loaded=1;
    stack_page=page_alloc_zero();
    if (!stack_page ||
        process_address_space_map_page(process,ZEROOS_USER_STACK_PAGE,
                                       (uint64_t)stack_page,
                                       VMM_USER|VMM_WRITABLE|VMM_NO_EXECUTE)!=0)
        goto fail;
    page_free(stack_page);
    stack_page=0;
    stack_mapped=1;
    if (thread_create_user(process,load_result.entry,
                           ZEROOS_USER_STACK_TOP,&tid)!=0)
        goto fail;
    thread=thread_lookup(tid);
    if (!thread)
        goto fail;
    manager_process=process;
    manager_thread=thread;
    manager_controller=controller;
    manager_shutdown_signal=signal_handle;
    manager_shutdown_wait=wait_handle;
    manager_started=1;
    manager_shutdown_sent=0;
    manager_reaped=0;
    serial_write_public("ZEROOS: userspace service manager process published.\n");
    serial_write_public("ZEROOS: persistent userspace service manager published.\n");
    return 0;

fail:
    if (stack_page)
        page_free(stack_page);
    if (stack_mapped && process)
        userspace_release_page(process,ZEROOS_USER_STACK_PAGE,0);
    if (image_loaded && process)
        (void)elf_unload_image(process,&load_result);
    if (process && process->state==PROCESS_NEW)
        (void)process_abort_new(process);
    if (controller) {
        if (signal_handle)
            (void)ipc_close(controller,signal_handle);
        if (wait_handle)
            (void)ipc_close(controller,wait_handle);
        if (controller->state==PROCESS_NEW)
            (void)process_abort_new(controller);
    }
    return -1;
}

static int userspace_start_service(uint64_t attempt) {
    const char *message;
    uint64_t message_length;
    uint64_t request_length;
    uint64_t image_size;
    uint64_t worker_pid=0;
    uint64_t controller_pid=0;
    thread_id_t thread_id=0;
    struct process *worker=0;
    struct process *controller=0;
    struct thread *thread=0;
    struct zeroos_elf_load_result load_result={0};
    void *stack_page=0;
    uint8_t image_loaded=0;
    uint8_t stack_mapped=0;
    zeroos_ipc_handle_t controller_handle=0;
    zeroos_ipc_handle_t controller_peer=0;
    zeroos_ipc_handle_t worker_handle=0;

    if (attempt!=1 && attempt!=2)
        return -1;
    if (attempt==1) {
        message=service_message_one;
        message_length=sizeof(service_message_one)-1U;
        request_length=sizeof(service_request_one)-1U;
    } else {
        message=service_message_two;
        message_length=sizeof(service_message_two)-1U;
        request_length=sizeof(service_request_two)-1U;
    }
    image_size=build_service_elf(0,0,message,message_length,
                                 attempt==1 ? 7U : 0U);
    if (!image_size)
        return -1;

    if (process_create(0,&controller_pid)!=0)
        return -1;
    controller=process_lookup(controller_pid);
    if (!controller || process_set_limits(controller,1,1,4)!=0)
        goto fail;
    if (process_create(0,&worker_pid)!=0)
        goto fail;
    worker=process_lookup(worker_pid);
    if (!worker || process_set_limits(worker,1,1,16)!=0)
        goto fail;

    /* The supervisor keeps one endpoint pair in a kernel-owned controller
     * process.  Only the worker receives the granted capability, so delivery
     * below exercises the same cross-process capability path as production
     * services rather than a same-owner shortcut. */
    if (ipc_create(controller,&controller_handle,&controller_peer)!=0 ||
        ipc_grant_rights(controller,controller_peer,worker->pid,
                         ZEROOS_IPC_RIGHT_SEND|ZEROOS_IPC_RIGHT_RECV|
                         ZEROOS_IPC_RIGHT_CLOSE,
                         &worker_handle)!=0)
        goto fail;
    image_size=build_service_elf(worker_handle,controller->pid,message,
                                 message_length,attempt==1 ? 7U : 0U);
    if (!image_size ||
        elf_load_image(worker,service_elf_image,image_size,ZEROOS_USER_BASE,
                        ZEROOS_ELF_LOAD_STATIC,&load_result)!=0 ||
        load_result.entry!=ZEROOS_USER_CODE_BASE+SERVICE_ELF_ENTRY_OFFSET)
        goto fail;
    image_loaded=1;

    stack_page=page_alloc_zero();
    if (!stack_page ||
        process_address_space_map_page(worker,ZEROOS_USER_STACK_PAGE,
                                       (uint64_t)stack_page,
                                       VMM_USER|VMM_WRITABLE|VMM_NO_EXECUTE)!=0)
        goto fail;
    page_free(stack_page);
    stack_page=0;
    stack_mapped=1;

    if (thread_create_user(worker,load_result.entry,
                           ZEROOS_USER_STACK_TOP,&thread_id)!=0)
        goto fail;
    thread=thread_lookup(thread_id);
    if (!thread) {
        serial_write_public("ZEROOS PANIC: service thread lookup failed.\n");
        for (;;) __asm__ volatile ("cli; hlt");
    }

    service_controller=controller;
    service_process=worker;
    service_thread=thread;
    service_controller_handle=controller_handle;
    service_controller_peer=controller_peer;
    service_attempt=attempt;
    service_expected_length=message_length;
    service_request_length=request_length;
    service_request_sent=0;
    service_started=1;
    if (attempt==1)
        serial_write_public("ZEROOS: service capability least-privilege grant passed.\n");
    if (attempt==1)
        serial_write_public("ZEROOS: service manager launched isolated IPC service attempt 1.\n");
    else
        serial_write_public("ZEROOS: service manager launched isolated IPC service attempt 2.\n");
    serial_write_public("ZEROOS: isolated service process setup complete.\n");
    return 0;

fail:
    if (stack_page)
        page_free(stack_page);
    if (stack_mapped && worker)
        userspace_release_page(worker,ZEROOS_USER_STACK_PAGE,0);
    if (image_loaded && worker)
        (void)elf_unload_image(worker,&load_result);
    if (worker && worker->state==PROCESS_NEW)
        (void)process_abort_new(worker);
    if (controller) {
        (void)ipc_close(controller,controller_handle);
        (void)ipc_close(controller,controller_peer);
        if (controller->state==PROCESS_NEW)
            (void)process_abort_new(controller);
    }
    return -1;
}

static int userspace_finish_service(void) {
    uint8_t receive_buffer[ZEROOS_IPC_MAX_MESSAGE];
    uint64_t received_length=0;
    uint64_t status=0;
    int receive_result;

    if (!service_started || !service_controller || !service_process ||
        !service_thread)
        return -1;
    if (service_thread->state!=THREAD_ZOMBIE) {
        struct task *task=task_lookup(service_thread->scheduler_task_id);
        if (!service_request_sent && task && task->state==TASK_BLOCKED) {
            const char *request=service_attempt==1 ?
                               service_request_one : service_request_two;
            if (ipc_send(service_controller,service_controller_handle,
                         request,service_request_length,
                         ZEROOS_IPC_FLAG_NONBLOCK)!=
                    (int)service_request_length)
                return -1;
            service_request_sent=1;
            serial_write_public("ZEROOS: blocking IPC wait/wake path passed.\n");
        }
        return 0;
    }
    receive_result=ipc_receive(service_controller,service_controller_handle,
                               receive_buffer,sizeof(receive_buffer),
                               ZEROOS_IPC_FLAG_NONBLOCK,&received_length);
    if (receive_result<0 || (uint64_t)receive_result!=service_expected_length ||
        received_length!=service_expected_length) {
        if (service_thread->state==THREAD_ZOMBIE) {
            if (service_thread->exit_status==9)
                serial_write_public("ZEROOS PANIC: service worker exact grant-denial assertion failed.\n");
            else
                serial_write_public("ZEROOS PANIC: isolated service exited before IPC reply.\n");
        }
        return -1;
    }
    for (uint64_t i=0; i<service_expected_length; ++i) {
        uint8_t expected;
        if (service_attempt==1)
            expected=(uint8_t)service_message_one[i];
        else
            expected=(uint8_t)service_message_two[i];
        if (receive_buffer[i]!=expected)
            return -1;
    }
    if (!service_process || !service_thread ||
        service_process->state!=PROCESS_ZOMBIE ||
        service_thread->state!=THREAD_ZOMBIE ||
        userspace_reap_zombie_process(service_process,service_thread,
                                      &status)!=0)
        return -1;

    (void)ipc_close(service_controller,service_controller_handle);
    (void)ipc_close(service_controller,service_controller_peer);
    if (service_controller->state!=PROCESS_NEW ||
        process_abort_new(service_controller)!=0 || ipc_debug_validate()!=0)
        return -1;

    service_process=0;
    service_thread=0;
    service_controller=0;
    service_controller_handle=0;
    service_controller_peer=0;
    service_started=0;
    if (service_attempt==1) {
        if (status!=7)
            return -1;
        serial_write_public("ZEROOS: service worker grant denial passed.\n");
        serial_write_public("ZEROOS: service manager restarted failed service after IPC delivery.\n");
        if (userspace_start_service(2)!=0)
            return -1;
        return 0;
    }
    if (status!=0)
        return -1;
    service_recovered=1;
    serial_write_public("ZEROOS: isolated service IPC/restart recovery passed.\n");
    return 0;
}

int userspace_system_init(void) {
    if (userspace_initialized)
        return 0;
    /* Stage-tagged so a boot panic names the exact failing validator. */
    if (syscall_debug_validate()!=0) {
        klog("ZEROOS: userspace init: syscall_debug_validate failed");
        return -1;
    }
    if (ipc_debug_validate()!=0) {
        klog("ZEROOS: userspace init: ipc_debug_validate failed");
        return -1;
    }
    if (shmem_debug_validate()!=0) {
        klog("ZEROOS: userspace init: shmem_debug_validate failed");
        return -1;
    }
    if (elf_debug_validate()!=0) {
        klog("ZEROOS: userspace init: elf_debug_validate failed");
        return -1;
    }
    if (elf_system_init()!=0) {
        klog("ZEROOS: userspace init: elf_system_init failed");
        return -1;
    }
    if (exec_system_init()!=0) {
        klog("ZEROOS: userspace init: exec_system_init failed");
        return -1;
    }
    if (exec_debug_validate()!=0) {
        klog("ZEROOS: userspace init: exec_debug_validate failed");
        return -1;
    }
    init_process=0;
    init_thread=0;
    service_process=0;
    service_thread=0;
    service_controller=0;
    service_controller_handle=0;
    service_controller_peer=0;
    manager_process=0;
    manager_thread=0;
    manager_controller=0;
    manager_shutdown_signal=0;
    manager_shutdown_wait=0;
    manager_started=0;
    manager_shutdown_sent=0;
    manager_reaped=0;
    service_attempt=0;
    service_expected_length=0;
    service_request_length=0;
    service_request_sent=0;
    service_started=0;
    service_recovered=0;
    init_started=0;
    init_reaped=0;
    userspace_initialized=1;
    return 0;
}

static void userspace_write_decimal(uint64_t value) {
    char digits[21];
    uint32_t count=0;
    do {
        digits[count++]=(char)('0'+value%10U);
        value/=10U;
    } while (value && count<sizeof(digits)-1U);
    char text[22];
    for (uint32_t i=0; i<count; ++i)
        text[i]=digits[count-1U-i];
    text[count]=0;
    serial_write_public(text);
}

/* Diagnostic only: identifies which init-load precondition failed. */
static void userspace_report_elf_failure(int result, uint64_t entry) {
    serial_write_public("ZEROOS: userspace init setup failed (stage=elf-load, error=");
    userspace_write_decimal((uint64_t)(result<0 ? -result : result));
    serial_write_public(", entry_ok=");
    userspace_write_decimal(entry==ZEROOS_USER_CODE_BASE+INIT_ELF_ENTRY_OFFSET);
    serial_write_public(", free_pages=");
    userspace_write_decimal(memory_free_pages());
    serial_write_public(").\n");
}

int userspace_start_init(void) {
    void *stack_page=0;
    process_id_t pid=0;
    thread_id_t tid=0;
    struct zeroos_elf_load_result load_result={0};
    uint64_t image_size=build_init_elf();
    uint8_t image_loaded=0;
    uint8_t stack_mapped=0;

    if (!userspace_initialized || init_started)
        return init_started ? 0 : -1;
    if (process_create(0,&pid)!=0)
        return -1;
    init_process=process_lookup(pid);
    if (!init_process || process_set_limits(init_process,4,4,16)!=0)
        goto fail;
    if (userspace_ipc_self_test(init_process)!=0) {
        serial_write_public("ZEROOS PANIC: capability IPC queue self-test failed.\n");
        goto fail;
    }
    serial_write_public("ZEROOS: capability IPC queue/backpressure self-test passed.\n");
    serial_write_public("ZEROOS: capability IPC negative/timeout semantics passed.\n");
    if (userspace_ipc_pipe_wakeup_self_test()!=0) {
        serial_write_public("ZEROOS PANIC: blocking IPC pipe-writer wakeup self-test failed.\n");
        goto fail;
    }
    serial_write_public("ZEROOS: IPC pipe blocked-writer wakeup passed.\n");
    if (userspace_ipc_generation_stress(init_process)!=0) {
        serial_write_public("ZEROOS PANIC: IPC capability generation stress failed.\n");
        goto fail;
    }
    serial_write_public("ZEROOS: IPC capability generation/revocation stress passed.\n");
    if (userspace_child_wait_wakeup_self_test()!=0) {
        serial_write_public("ZEROOS PANIC: child wait/wakeup self-test failed.\n");
        goto fail;
    }
    serial_write_public("ZEROOS: blocking child wait/wakeup path passed.\n");
    serial_write_public("ZEROOS: event and pipe IPC foundations self-test passed.\n");
    if (userspace_event_blocking_self_test()!=0) {
        serial_write_public("ZEROOS PANIC: blocking event wait/wake self-test failed.\n");
        goto fail;
    }
    serial_write_public("ZEROOS: blocking event wait/wake path passed.\n");
    if (userspace_ipc_close_wakeup_self_test()!=0) {
        serial_write_public("ZEROOS PANIC: blocking IPC close-wakeup self-test failed.\n");
        goto fail;
    }
    serial_write_public("ZEROOS: blocking IPC close-wakeup path passed.\n");
    if (userspace_ipc_send_wakeup_self_test()!=0) {
        serial_write_public("ZEROOS PANIC: blocking IPC send-wakeup self-test failed.\n");
        goto fail;
    }
    serial_write_public("ZEROOS: blocking IPC send-wakeup path passed.\n");
    if (userspace_event_ordering_self_test(init_process)!=0) {
        serial_write_public("ZEROOS PANIC: event ordering self-test failed.\n");
        goto fail;
    }
    serial_write_public("ZEROOS: event pending/delivery ordering self-test passed.\n");
    if (userspace_event_accounting_self_test()!=0) {
        serial_write_public("ZEROOS PANIC: event accounting self-test failed.\n");
        goto fail;
    }
    serial_write_public("ZEROOS: event signal/wait accounting stress passed.\n");
    if (userspace_event_timeout_race_self_test()!=0) {
        serial_write_public("ZEROOS PANIC: event timeout-race self-test failed.\n");
        goto fail;
    }
    serial_write_public("ZEROOS: event wake/timeout race stress passed.\n");
    if (userspace_ipc_pipe_concurrency_self_test()!=0) {
        serial_write_public("ZEROOS PANIC: pipe concurrency self-test failed.\n");
        goto fail;
    }
    serial_write_public("ZEROOS: pipe multi-producer integrity stress passed.\n");
    if (userspace_ipc_pipe_race_self_test()!=0) {
        serial_write_public("ZEROOS PANIC: pipe race self-test failed.\n");
        goto fail;
    }
    serial_write_public("ZEROOS: pipe close/timeout race stress passed.\n");
    if (userspace_shmem_self_test(init_process)!=0) {
        serial_write_public("ZEROOS PANIC: shared-memory lifecycle self-test failed.\n");
        goto fail;
    }
    serial_write_public("ZEROOS: shared-memory map/grant/lifecycle self-test passed.\n");
    if (userspace_resource_self_test(init_process)!=0) {
        serial_write_public("ZEROOS PANIC: userspace resource exhaustion self-test failed.\n");
        goto fail;
    }
    serial_write_public("ZEROOS: userspace resource exhaustion/recovery passed.\n");

    int elf_result=elf_load_image(init_process,init_elf_image,image_size,
                                  ZEROOS_USER_BASE,ZEROOS_ELF_LOAD_STATIC,
                                  &load_result);
    if (elf_result!=0 ||
        load_result.entry!=ZEROOS_USER_CODE_BASE+INIT_ELF_ENTRY_OFFSET) {
        userspace_report_elf_failure(elf_result,load_result.entry);
        goto fail;
    }
    image_loaded=1;

    stack_page=page_alloc_zero();
    if (!stack_page ||
        process_address_space_map_page(init_process,ZEROOS_USER_STACK_PAGE,
                                       (uint64_t)stack_page,
                                       VMM_USER|VMM_WRITABLE|VMM_NO_EXECUTE)!=0) {
        serial_write_public("ZEROOS: userspace init setup failed (stage=stack-map).\n");
        goto fail;
    }
    page_free(stack_page);
    stack_page=0;
    stack_mapped=1;

    if (thread_create_user(init_process,load_result.entry,
                           ZEROOS_USER_STACK_TOP,&tid)!=0) {
        serial_write_public("ZEROOS: userspace init setup failed (stage=thread-create).\n");
        goto fail;
    }
    init_thread=thread_lookup(tid);
    if (!init_thread) {
        serial_write_public("ZEROOS PANIC: published user thread lookup failed.\n");
        for (;;) __asm__ volatile ("cli; hlt");
    }

    init_started=1;
    if (userspace_start_service(1)!=0) {
        serial_write_public("ZEROOS: userspace init setup failed (stage=service-start).\n");
        return -1;
    }
    serial_write_public("ZEROOS: userspace init process published.\n");
    return 0;

fail:
    if (stack_page)
        page_free(stack_page);
    if (stack_mapped && init_process)
        userspace_release_page(init_process,ZEROOS_USER_STACK_PAGE,0);
    if (image_loaded && init_process)
        (void)elf_unload_image(init_process,&load_result);
    if (init_process) {
        if (process_abort_new(init_process)==0)
            init_process=0;
    }
    return -1;
}

int user_thread_enter(struct thread *thread) {
    struct process *process;
    if (!thread || !thread_is_user(thread) ||
        !(process=thread->process) ||
        !vmm_space_is_executable(&process->address_space,
                                 thread->user_entry,1) ||
        !process_address_space_is_user_range(process,thread->user_stack-1ULL,1,1))
        return -1;
    if (vmm_space_activate(&process->address_space)!=0)
        return -1;
    zeroos_user_enter(thread->user_entry,thread->user_stack);
    return -1;
}

/* Identifies which init-reap precondition failed (and the encoded init exit
 * status, see INIT_FAILURE_STATUS_BASE) so CI logs name the failing check. */
static void userspace_report_reap_failure(const char *stage, uint64_t status) {
    serial_write_public("ZEROOS: init reap failed (stage=");
    serial_write_public(stage);
    serial_write_public(", exit_status=");
    userspace_write_decimal(status);
    serial_write_public(").\n");
}

int userspace_service_step(void) {
    uint64_t status=0;
    if (!init_started)
        return 0;
    if (!init_reaped) {
        if (service_started) {
            if (userspace_finish_service()!=0)
                return -1;
            if (service_started || !service_recovered)
                return 0;
        }
        if (!init_thread || init_thread->state!=THREAD_ZOMBIE)
            return 0;
        if (!init_process || init_process->state!=PROCESS_ZOMBIE) {
            userspace_report_reap_failure("process-state",status);
            return -1;
        }
        if (userspace_reap_zombie_process(init_process,init_thread,
                                          &status)!=0) {
            userspace_report_reap_failure("process-reap",status);
            return -1;
        }
        if (ipc_debug_validate()!=0) {
            userspace_report_reap_failure("ipc-validate",status);
            return -1;
        }
        if (status!=0) {
            userspace_report_reap_failure("exit-status",status);
            return -1;
        }
        init_reaped=1;
        serial_write_public("ZEROOS: userspace negative syscall/fault/malformed-ELF probes passed.\n");
        serial_write_public("ZEROOS: init userspace process reaped cleanly.\n");
    }
    if (!service_recovered)
        return 0;
    if (!manager_started)
        return userspace_start_manager();
    if (!manager_shutdown_sent) {
        struct task *manager_task=manager_thread &&
                                  manager_thread->scheduler_task_id ?
                                  task_lookup(manager_thread->scheduler_task_id) : 0;
        if (!manager_thread || manager_thread->state==THREAD_ZOMBIE)
            return -1;
        if (!manager_task || manager_task->state!=TASK_BLOCKED)
            return 0;
        if (!manager_controller ||
            ipc_event_signal(manager_controller,manager_shutdown_signal,0)!=1)
            return -1;
        manager_shutdown_sent=1;
        serial_write_public("ZEROOS: persistent service manager shutdown event delivered.\n");
        return 0;
    }
    if (!manager_thread || manager_thread->state!=THREAD_ZOMBIE)
        return 0;
    if (!manager_thread || manager_thread->state!=THREAD_ZOMBIE ||
        !manager_process || manager_process->state!=PROCESS_ZOMBIE ||
        userspace_reap_zombie_process(manager_process,manager_thread,
                                      &status)!=0 || status!=0)
        return -1;
    if (!manager_controller || manager_controller->state!=PROCESS_NEW ||
        ipc_close(manager_controller,manager_shutdown_signal)!=0 ||
        ipc_close(manager_controller,manager_shutdown_wait)!=0 ||
        process_abort_new(manager_controller)!=0 || ipc_debug_validate()!=0)
        return -1;
    manager_reaped=1;
    manager_process=0;
    manager_thread=0;
    manager_controller=0;
    manager_shutdown_signal=0;
    manager_shutdown_wait=0;
    serial_write_public("ZEROOS: userspace service manager reaped cleanly.\n");
    serial_write_public("ZEROOS: persistent userspace service manager reaped cleanly.\n");
    return 0;
}

int userspace_debug_validate(void) {
    if (!userspace_initialized ||
        ZEROOS_USER_STACK_FLOOR<=ZEROOS_USER_BASE ||
        ZEROOS_USER_STACK_FLOOR>=ZEROOS_USER_STACK_PAGE ||
        (ZEROOS_USER_STACK_FLOOR&(VMM_PAGE_SIZE-1ULL))!=0 ||
        ZEROOS_USER_STACK_PAGE>=ZEROOS_USER_STACK_TOP ||
        ZEROOS_USER_STACK_TOP>ZEROOS_USER_STACK_PAGE+VMM_PAGE_SIZE ||
        (ZEROOS_USER_STACK_TOP&0xfULL)!=0)
        return -1;
    if (init_reaped && (!init_process || !init_thread || service_started ||
                        !service_recovered))
        return -1;
    if (manager_started && !manager_reaped) {
        if (!manager_process || !manager_thread || !manager_controller ||
            !manager_shutdown_signal || !manager_shutdown_wait)
            return -1;
        return 0;
    }
    if (manager_reaped && (manager_process || manager_thread ||
                           manager_controller || manager_shutdown_signal ||
                           manager_shutdown_wait))
        return -1;
    return init_reaped && service_recovered && manager_reaped ? 1 : 0;
}
