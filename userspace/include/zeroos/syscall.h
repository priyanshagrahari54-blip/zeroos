#ifndef ZEROOS_USERSPACE_SYSCALL_H
#define ZEROOS_USERSPACE_SYSCALL_H

/* Public Ring-3 syscall surface. The header intentionally uses fixed-width
 * C types so it can be consumed by a freestanding runtime without importing
 * kernel-private headers. */
#include <stdint.h>

#define ZEROOS_SYSCALL_VECTOR 128U
/* ABI version encoding: major in bits 31..16, minor in bits 15..0. A major
 * bump is a breaking layout/flag change; a minor bump is strictly additive
 * (new feature bit or appended structure field) and older callers stay valid.
 * The handshake compares the major field only. */
#define ZEROOS_SYSCALL_ABI_VERSION_MAJOR 1U
#define ZEROOS_SYSCALL_ABI_VERSION_MINOR 5U
#define ZEROOS_SYSCALL_ABI_VERSION \
    ((ZEROOS_SYSCALL_ABI_VERSION_MAJOR << 16) | ZEROOS_SYSCALL_ABI_VERSION_MINOR)
#define ZEROOS_SYSCALL_ABI_MAJOR(version) ((version) >> 16)
#define ZEROOS_SYSCALL_ABI_MINOR(version) ((version) & 0xffffU)
#define ZEROOS_SYSCALL_MAX_TRANSFER 512U
#define ZEROOS_IPC_MAX_MESSAGE 256U
#define ZEROOS_IPC_PIPE_CAPACITY (ZEROOS_IPC_MAX_MESSAGE * 8U)

enum zeroos_syscall_id {
    ZEROOS_SYS_ABI_INFO = 0,
    ZEROOS_SYS_EXIT = 1,
    ZEROOS_SYS_WRITE = 2,
    ZEROOS_SYS_GETPID = 3,
    ZEROOS_SYS_GETTID = 4,
    ZEROOS_SYS_YIELD = 5,
    ZEROOS_SYS_IPC_CREATE = 6,
    ZEROOS_SYS_IPC_GRANT = 7,
    ZEROOS_SYS_IPC_CLOSE = 8,
    ZEROOS_SYS_IPC_SEND = 9,
    ZEROOS_SYS_IPC_RECEIVE = 10,
    ZEROOS_SYS_SPAWN = 11,
    ZEROOS_SYS_WAIT = 12,
    ZEROOS_SYS_PIPE_CREATE = 13,
    ZEROOS_SYS_PIPE_WRITE = 14,
    ZEROOS_SYS_PIPE_READ = 15,
    ZEROOS_SYS_EVENT_CREATE = 16,
    ZEROOS_SYS_EVENT_SIGNAL = 17,
    ZEROOS_SYS_EVENT_WAIT = 18,
    ZEROOS_SYS_EVENT_CLOSE = 19,
    ZEROOS_SYS_SHM_CREATE = 20,
    ZEROOS_SYS_SHM_GRANT = 21,
    ZEROOS_SYS_SHM_MAP = 22,
    ZEROOS_SYS_SHM_UNMAP = 23,
    ZEROOS_SYS_SHM_CLOSE = 24,
    ZEROOS_SYS_OPEN = 25,
    ZEROOS_SYS_CLOSE = 26,
    ZEROOS_SYS_READ = 27,
    ZEROOS_SYS_FILE_WRITE = 28,
    ZEROOS_SYS_PREAD = 29,
    ZEROOS_SYS_PWRITE = 30,
    ZEROOS_SYS_SEEK = 31,
    ZEROOS_SYS_FSTAT = 32,
    ZEROOS_SYS_STAT = 33,
    ZEROOS_SYS_READDIR = 34,
    ZEROOS_SYS_MKDIR = 35,
    ZEROOS_SYS_UNLINK = 36,
    ZEROOS_SYS_RMDIR = 37,
    ZEROOS_SYS_RENAME = 38,
    ZEROOS_SYS_LINK = 39,
    ZEROOS_SYS_FSYNC = 40,
    ZEROOS_SYS_FTRUNCATE = 41,
    ZEROOS_SYS_STATFS = 42,
    ZEROOS_SYS_CHMOD = 43,
    ZEROOS_SYS_GETCRED = 44,
    ZEROOS_SYS_SETCRED = 45,
    ZEROOS_SYS_MMAP = 46,
    ZEROOS_SYS_MUNMAP = 47,
    ZEROOS_SYS_MSYNC = 48,
    ZEROOS_SYS_DUP = 49,
    ZEROOS_SYS_CHOWN = 50,
    ZEROOS_SYS_DISPLAY_INFO = 51,
    ZEROOS_SYS_DISPLAY_PRESENT = 52,
    ZEROOS_SYS_INPUT_POLL = 53,
    ZEROOS_SYS_INPUT_WAIT = 54,
    ZEROOS_SYS_PCI_LIST = 55,
    ZEROOS_SYS_POWER = 56,
    ZEROOS_SYS_RANDOM = 57,
    ZEROOS_SYS_CLOCK = 58,
    ZEROOS_SYS_SOCKET_BIND = 59,
    ZEROOS_SYS_SOCKET_SEND = 60,
    ZEROOS_SYS_SOCKET_RECEIVE = 61,
    ZEROOS_SYS_SOCKET_CLOSE = 62,
    ZEROOS_SYS_SESSION_OPEN = 63,
    ZEROOS_SYS_SESSION_CTL = 64,
    ZEROOS_SYS_SESSION_INFO = 65,
    ZEROOS_SYS_IPC_PEER_INFO = 66,
    ZEROOS_SYS_PROC_ACCOUNT = 67,
    ZEROOS_SYS_MAX
};

#define ZEROOS_WAIT_VALID_FLAGS ZEROOS_WAIT_FLAG_NONBLOCK
#define ZEROOS_IPC_VALID_FLAGS (ZEROOS_IPC_FLAG_NONBLOCK | ZEROOS_IPC_FLAG_PEEK)
#define ZEROOS_PAGE_SIZE 4096U
#define ZEROOS_EXEC_MAX_IMAGE (64U * 1024U)
#define ZEROOS_EXEC_MAX_ARGUMENTS 16U
#define ZEROOS_EXEC_MAX_STRING 128U

enum zeroos_error {
    ZEROOS_EPERM = 1,
    ZEROOS_ENOENT = 2,
    ZEROOS_E2BIG = 7,
    ZEROOS_ECHILD = 10,
    ZEROOS_EINTR = 4,
    ZEROOS_EBADF = 9,
    ZEROOS_EAGAIN = 11,
    ZEROOS_ENOMEM = 12,
    ZEROOS_EFAULT = 14,
    ZEROOS_EBUSY = 16,
    ZEROOS_EINVAL = 22,
    ZEROOS_ENOSYS = 38,
    ZEROOS_EOVERFLOW = 75,
    ZEROOS_EPIPE = 32,
    ZEROOS_ETIMEDOUT = 110,
    ZEROOS_EIO = 5,
    ZEROOS_ENXIO = 6,
    ZEROOS_EACCES = 13,
    ZEROOS_EEXIST = 17,
    ZEROOS_EXDEV = 18,
    ZEROOS_ENODEV = 19,
    ZEROOS_ENOTDIR = 20,
    ZEROOS_EISDIR = 21,
    ZEROOS_ENFILE = 23,
    ZEROOS_EMFILE = 24,
    ZEROOS_EFBIG = 27,
    ZEROOS_ENOSPC = 28,
    ZEROOS_ESPIPE = 29,
    ZEROOS_EROFS = 30,
    ZEROOS_EMLINK = 31,
    ZEROOS_ENAMETOOLONG = 36,
    ZEROOS_ENOTEMPTY = 39,
    ZEROOS_ENOTSUP = 95,
    ZEROOS_ESTALE = 116,
    ZEROOS_EUCLEAN = 117,
    ZEROOS_ECANCELED = 125,
    ZEROOS_EADDRINUSE = 98,
    ZEROOS_ENETUNREACH = 101,
    ZEROOS_EMSGSIZE = 90,
    ZEROOS_ENOBUFS = 105
};

#define ZEROOS_WAIT_FLAG_NONBLOCK (1ULL << 0)
#define ZEROOS_IPC_FLAG_NONBLOCK (1ULL << 0)
#define ZEROOS_IPC_FLAG_PEEK     (1ULL << 1)
#define ZEROOS_IPC_RIGHT_SEND    (1U << 0)
#define ZEROOS_IPC_RIGHT_RECV    (1U << 1)
#define ZEROOS_IPC_RIGHT_GRANT   (1U << 2)
#define ZEROOS_IPC_RIGHT_CLOSE   (1U << 3)
#define ZEROOS_IPC_ALL_RIGHTS    (ZEROOS_IPC_RIGHT_SEND | \
                                  ZEROOS_IPC_RIGHT_RECV | \
                                  ZEROOS_IPC_RIGHT_GRANT | \
                                  ZEROOS_IPC_RIGHT_CLOSE)

#define ZEROOS_SHMEM_RIGHT_MAP   (1U << 0)
#define ZEROOS_SHMEM_RIGHT_WRITE (1U << 1)
#define ZEROOS_SHMEM_RIGHT_GRANT (1U << 2)
#define ZEROOS_SHMEM_RIGHT_CLOSE (1U << 3)
#define ZEROOS_SHMEM_ALL_RIGHTS  (ZEROOS_SHMEM_RIGHT_MAP | \
                                  ZEROOS_SHMEM_RIGHT_WRITE | \
                                  ZEROOS_SHMEM_RIGHT_GRANT | \
                                  ZEROOS_SHMEM_RIGHT_CLOSE)
#define ZEROOS_SHMEM_MAP_WRITE   (1ULL << 0)

#define ZEROOS_ABI_FEATURE_PROCESS (1ULL << 0)
#define ZEROOS_ABI_FEATURE_MEMORY  (1ULL << 1)
#define ZEROOS_ABI_FEATURE_IPC     (1ULL << 2)
#define ZEROOS_ABI_FEATURE_INIT    (1ULL << 3)
#define ZEROOS_ABI_FEATURE_PIPE    (1ULL << 4)
#define ZEROOS_ABI_FEATURE_EVENT   (1ULL << 5)
#define ZEROOS_ABI_FEATURE_SHMEM   (1ULL << 6)
#define ZEROOS_ABI_FEATURE_DISPLAY (1ULL << 8)
#define ZEROOS_ABI_FEATURE_PRESENT (1ULL << 9)
#define ZEROOS_ABI_FEATURE_INPUT (1ULL << 10)
#define ZEROOS_ABI_FEATURE_PCI   (1ULL << 11)
#define ZEROOS_ABI_FEATURE_POWER (1ULL << 12)
#define ZEROOS_ABI_FEATURE_RANDOM (1ULL << 13)
#define ZEROOS_ABI_FEATURE_TIME (1ULL << 14)
#define ZEROOS_ABI_FEATURE_NET (1ULL << 15)
#define ZEROOS_ABI_FEATURE_SESSION (1ULL << 16)
#define ZEROOS_ABI_FEATURE_IPC_PEER (1ULL << 17)
#define ZEROOS_ABI_FEATURE_SESSION_SWITCH (1ULL << 18)
#define ZEROOS_ABI_FEATURE_PROC_ACCOUNT (1ULL << 19)

/* Display geometry (ABI): must match kernel/fb.h and kernel/syscall.h. */
#define ZEROOS_DISPLAY_FORMAT_INDEXED     0U
#define ZEROOS_DISPLAY_FORMAT_RGB565      1U
#define ZEROOS_DISPLAY_FORMAT_RGB888      2U
#define ZEROOS_DISPLAY_FORMAT_XRGB8888    3U
#define ZEROOS_DISPLAY_FORMAT_EGA_TEXT    4U

#define ZEROOS_DISPLAY_FLAG_PRESENT       (1U << 0)
#define ZEROOS_DISPLAY_FLAG_TEXT_FALLBACK (1U << 1)

struct zeroos_display_info {
    uint64_t physical_address;
    uint64_t byte_size;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t bpp;
    uint32_t format;
    uint32_t flags;
};

/* File/VFS ABI (feature ZEROOS_ABI_FEATURE_FILES, additive to ABI v1).
 * Layouts are fixed; see docs/VFS.md for semantics. */
#define ZEROOS_ABI_FEATURE_FILES   (1ULL << 7)
#define ZEROOS_FILE_MAX_TRANSFER (1024U * 1024U)
#define ZEROOS_PATH_MAX 256U
#define ZEROOS_NAME_MAX 255U
#define ZEROOS_MAX_FDS 32U
#define ZEROOS_MMAP_MAX_PAGES 64U
#define ZEROOS_MMAP_MAX_REGIONS 4U
#define ZEROOS_O_RDONLY 0x0000U
#define ZEROOS_O_WRONLY 0x0001U
#define ZEROOS_O_RDWR 0x0002U
#define ZEROOS_O_CREAT 0x0040U
#define ZEROOS_O_EXCL 0x0080U
#define ZEROOS_O_TRUNC 0x0200U
#define ZEROOS_O_APPEND 0x0400U
#define ZEROOS_O_DIRECTORY 0x10000U
#define ZEROOS_SEEK_SET 0U
#define ZEROOS_SEEK_CUR 1U
#define ZEROOS_SEEK_END 2U
#define ZEROOS_FSYNC_DATAONLY 1U
#define ZEROOS_MMAP_PROT_WRITE 1U
#define ZEROOS_S_IFMT 0xf000U
#define ZEROOS_S_IFREG 0x8000U
#define ZEROOS_S_IFDIR 0x4000U

/* Input event kinds; values mirror kernel/input_core.h enum input_kind
 * (gated by abi_consistency.py). */
enum zeroos_input_kind {
    ZEROOS_INPUT_KIND_KEY = 1,
    ZEROOS_INPUT_KIND_POINTER = 2,
    ZEROOS_INPUT_KIND_TOUCH = 3,
    ZEROOS_INPUT_KIND_DEVICE_GONE = 4
};

/* Key codes: printable keys carry their ASCII value; non-printable keys
 * live above 0xFF. Values are gate-checked between headers. */
enum zeroos_keycode {
    ZEROOS_KEY_NONE = 0,
    ZEROOS_KEY_ESCAPE = 256,
    ZEROOS_KEY_ENTER = 257,
    ZEROOS_KEY_BACKSPACE = 258,
    ZEROOS_KEY_TAB = 259,
    ZEROOS_KEY_UP = 272,
    ZEROOS_KEY_DOWN = 273,
    ZEROOS_KEY_LEFT = 274,
    ZEROOS_KEY_RIGHT = 275,
    ZEROOS_KEY_HOME = 276,
    ZEROOS_KEY_END = 277,
    ZEROOS_KEY_PAGE_UP = 278,
    ZEROOS_KEY_PAGE_DOWN = 279,
    ZEROOS_KEY_INSERT = 280,
    ZEROOS_KEY_DELETE = 281,
    ZEROOS_KEY_F1 = 288,
    ZEROOS_KEY_F2 = 289,
    ZEROOS_KEY_F3 = 290,
    ZEROOS_KEY_F4 = 291,
    ZEROOS_KEY_F5 = 292,
    ZEROOS_KEY_F6 = 293,
    ZEROOS_KEY_F7 = 294,
    ZEROOS_KEY_F8 = 295,
    ZEROOS_KEY_F9 = 296,
    ZEROOS_KEY_F10 = 297,
    ZEROOS_KEY_F11 = 298,
    ZEROOS_KEY_F12 = 299,
    ZEROOS_KEY_SHIFT_L = 304,
    ZEROOS_KEY_SHIFT_R = 305,
    ZEROOS_KEY_CTRL_L = 306,
    ZEROOS_KEY_CTRL_R = 307,
    ZEROOS_KEY_ALT_L = 308,
    ZEROOS_KEY_ALT_R = 309,
    ZEROOS_KEY_SUPER_L = 310,
    ZEROOS_KEY_SUPER_R = 311,
    ZEROOS_KEY_CAPS_LOCK = 312
};

/* Pointer codes for KIND_POINTER events. Motion uses code 0 with x/y as
 * relative deltas (device orientation, y up) and value = button mask;
 * button transitions use codes 1..5 with value = pressed (1/0).
 * Values mirror kernel/mouse_core.h enum pointer_code (drift-gated). */
enum zeroos_pointer_code {
    ZEROOS_POINTER_MOTION = 0,
    ZEROOS_POINTER_BTN_LEFT = 1,
    ZEROOS_POINTER_BTN_RIGHT = 2,
    ZEROOS_POINTER_BTN_MIDDLE = 3,
    ZEROOS_POINTER_BTN_SIDE = 4,
    ZEROOS_POINTER_BTN_EXTRA = 5
};

#define ZEROOS_INPUT_FLAG_DOWN   (1U << 0)
#define ZEROOS_INPUT_FLAG_REPEAT (1U << 1)

/* Input event (ABI copy of kernel input_core.h struct input_event;
 * abi_consistency.py gates the struct bodies against each other). */
struct zeroos_input_event {
    uint64_t timestamp;
    uint32_t device_id;
    int32_t x, y, value;
    uint16_t code;
    uint8_t kind, flags;
    uint32_t reserved;
};

/* Time (ZEROOS_SYS_CLOCK). Must match kernel/syscall.h byte for byte. */
struct zeroos_clock_info {
    uint64_t monotonic_ns;
    uint64_t wallclock_seconds;
    uint32_t tick_hz;
    uint32_t padding;
};

/* Socket metadata (ZEROOS_SYS_SOCKET_RECEIVE): IPv4 addresses are host
 * integers holding network-order bytes (192.0.2.1 = 0xc0000201U). */
struct zeroos_socket_receive_info {
    uint32_t source_address;
    uint16_t source_port;
    uint16_t length;
};

typedef uint64_t zeroos_handle_t;
typedef zeroos_handle_t zeroos_ipc_handle_t;
typedef zeroos_handle_t zeroos_shmem_handle_t;

struct zeroos_stat {
    uint64_t ino;
    uint64_t size;
    uint64_t blocks;
    uint32_t mode;
    uint32_t links;
    uint32_t uid;
    uint32_t gid;
    uint64_t atime_ns;
    uint64_t mtime_ns;
    uint64_t ctime_ns;
    uint32_t dev;
    uint32_t block_size;
};

struct zeroos_statfs {
    uint64_t block_size;
    uint64_t total_blocks;
    uint64_t free_blocks;
    uint64_t total_inodes;
    uint64_t free_inodes;
    uint32_t flags;
    uint32_t name_max;
};

struct zeroos_dirent {
    uint64_t ino;
    uint32_t type;
    uint32_t name_len;
    char name[256];
};

/* PCI device snapshot returned by ZEROOS_SYS_PCI_LIST. Fixed layout so the
 * kernel and a freestanding Ring-3 runtime agree without shared headers.
 * A BAR entry is zero-filled when that BAR is absent. */
struct zeroos_pci_device_info {
    uint8_t bus;
    uint8_t slot;
    uint8_t function;
    uint8_t revision;
    uint16_t vendor;
    uint16_t device;
    uint8_t class_code;
    uint8_t subclass;
    uint8_t prog_if;
    uint8_t header_type;
    uint32_t reserved;   /* explicit padding: always zero on output */
    uint64_t bar_base[6];
    uint64_t bar_size[6];
};

struct zeroos_abi_info {
    uint32_t version;
    uint32_t size;
    uint64_t features;
    uint64_t max_transfer;
};

struct zeroos_ipc_pair {
    zeroos_ipc_handle_t local;
    zeroos_ipc_handle_t peer;
};

/* Authenticated sender identity of the next queued IPC message (Section K).
 * Filled by ZEROOS_SYS_IPC_PEER_INFO from the kernel's process record at send
 * time; never supplied by userspace. pid/generation identify the sender
 * process (generation guards PID reuse), uid/gid its credentials, sequence
 * the kernel's monotonic message counter. */
struct zeroos_ipc_sender_info {
    uint64_t pid;
    uint64_t generation;
    uint32_t uid;
    uint32_t gid;
    uint64_t sequence;
};

/* Per-process resource accounting (Section G). Read-only snapshot filled by
 * ZEROOS_SYS_PROC_ACCOUNT; every field is a monotonic charge except the
 * ceilings, which are the explicit limits in force (0 = no ceiling).
 * Must stay byte-identical between the public and kernel headers
 * (userspace/tests/abi_consistency.py gates it). */
struct zeroos_proc_account {
    uint64_t pid;
    uint64_t cpu_ticks;
    uint64_t resident_pages;
    uint64_t open_fds;
    uint64_t ipc_handles;
    uint64_t shm_handles;
    uint64_t children;
    uint64_t cpu_tick_limit;
};

static inline uint64_t zeroos_syscall6(uint64_t number,
                                      uint64_t arg0, uint64_t arg1,
                                      uint64_t arg2, uint64_t arg3,
                                      uint64_t arg4, uint64_t arg5) {
    register uint64_t r10 __asm__("r10")=arg3;
    register uint64_t r8 __asm__("r8")=arg4;
    register uint64_t r9 __asm__("r9")=arg5;
    __asm__ volatile ("int $0x80"
                      : "+a"(number)
                      : "D"(arg0), "S"(arg1), "d"(arg2),
                        "r"(r10), "r"(r8), "r"(r9)
                      : "rcx", "r11", "memory");
    return number;
}

static inline int64_t zeroos_syscall_result(uint64_t result) {
    return (int64_t)result;
}

static inline int64_t zeroos_abi_info(struct zeroos_abi_info *info) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_ABI_INFO,(uint64_t)(uintptr_t)info,sizeof(*info),0,0,0,0));
}

static inline int64_t zeroos_exit(uint64_t status) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_EXIT,status,0,0,0,0,0));
}

static inline int64_t zeroos_write(uint64_t fd, const void *buffer,
                                   uint64_t length) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_WRITE,fd,(uint64_t)(uintptr_t)buffer,length,0,0,0));
}

static inline int64_t zeroos_getpid(void) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_GETPID,0,0,0,0,0,0));
}

static inline int64_t zeroos_gettid(void) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_GETTID,0,0,0,0,0,0));
}

static inline int64_t zeroos_yield(void) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_YIELD,0,0,0,0,0,0));
}

static inline int64_t zeroos_ipc_create(struct zeroos_ipc_pair *pair) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_IPC_CREATE,(uint64_t)(uintptr_t)pair,sizeof(*pair),0,0,0,0));
}

static inline int64_t zeroos_ipc_grant(zeroos_ipc_handle_t source,
                                       uint64_t target_pid,
                                       uint8_t rights,
                                       zeroos_ipc_handle_t *target) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_IPC_GRANT,source,target_pid,(uint64_t)(uintptr_t)target,
        rights,0,0));
}

static inline int64_t zeroos_ipc_close(zeroos_ipc_handle_t handle) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_IPC_CLOSE,handle,0,0,0,0,0));
}

static inline int64_t zeroos_ipc_send(zeroos_ipc_handle_t handle,
                                      const void *data, uint64_t length,
                                      uint64_t flags, uint64_t timeout) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_IPC_SEND,handle,(uint64_t)(uintptr_t)data,length,flags,0,
        timeout));
}

static inline int64_t zeroos_ipc_receive(zeroos_ipc_handle_t handle,
                                         void *data, uint64_t capacity,
                                         uint64_t flags, uint64_t *length,
                                         uint64_t timeout) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_IPC_RECEIVE,handle,(uint64_t)(uintptr_t)data,capacity,
        flags,(uint64_t)(uintptr_t)length,timeout));
}

static inline int64_t zeroos_spawn(const void *image, uint64_t image_size,
                                   const uint64_t *argv, uint64_t argc,
                                   const uint64_t *envp, uint64_t envc) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_SPAWN,(uint64_t)(uintptr_t)image,image_size,
        (uint64_t)(uintptr_t)argv,argc,(uint64_t)(uintptr_t)envp,envc));
}

static inline int64_t zeroos_wait(uint64_t pid, uint64_t *status,
                                  uint64_t flags, uint64_t timeout) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_WAIT,pid,(uint64_t)(uintptr_t)status,flags,timeout,0,0));
}

static inline int64_t zeroos_pipe_create(struct zeroos_ipc_pair *pair) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_PIPE_CREATE,(uint64_t)(uintptr_t)pair,sizeof(*pair),0,0,0,0));
}

static inline int64_t zeroos_pipe_write(zeroos_ipc_handle_t handle,
                                        const void *data, uint64_t length,
                                        uint64_t flags, uint64_t timeout) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_PIPE_WRITE,handle,(uint64_t)(uintptr_t)data,length,flags,0,
        timeout));
}

static inline int64_t zeroos_pipe_read(zeroos_ipc_handle_t handle,
                                       void *data, uint64_t capacity,
                                       uint64_t flags, uint64_t *length,
                                       uint64_t timeout) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_PIPE_READ,handle,(uint64_t)(uintptr_t)data,capacity,flags,
        (uint64_t)(uintptr_t)length,timeout));
}

static inline int64_t zeroos_event_create(struct zeroos_ipc_pair *pair) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_EVENT_CREATE,(uint64_t)(uintptr_t)pair,sizeof(*pair),0,0,0,0));
}

static inline int64_t zeroos_event_signal(zeroos_handle_t handle,
                                          uint64_t flags) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_EVENT_SIGNAL,handle,0,0,flags,0,0));
}

static inline int64_t zeroos_event_wait(zeroos_handle_t handle,
                                        uint64_t flags, uint64_t timeout) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_EVENT_WAIT,handle,0,0,flags,0,timeout));
}

static inline int64_t zeroos_event_close(zeroos_handle_t handle) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_EVENT_CLOSE,handle,0,0,0,0,0));
}

static inline int64_t zeroos_shmem_create(uint64_t size, uint64_t flags,
                                          zeroos_shmem_handle_t *handle) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_SHM_CREATE,size,flags,(uint64_t)(uintptr_t)handle,0,0,0));
}

static inline int64_t zeroos_shmem_grant(zeroos_shmem_handle_t source,
                                         uint64_t target_pid, uint8_t rights,
                                         zeroos_shmem_handle_t *target) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_SHM_GRANT,source,target_pid,(uint64_t)(uintptr_t)target,
        rights,0,0));
}

static inline int64_t zeroos_shmem_map(zeroos_shmem_handle_t handle,
                                       uintptr_t address, uint64_t flags) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_SHM_MAP,handle,address,flags,0,0,0));
}

static inline int64_t zeroos_shmem_unmap(zeroos_shmem_handle_t handle,
                                         uintptr_t address) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_SHM_UNMAP,handle,address,0,0,0,0));
}

static inline int64_t zeroos_shmem_close(zeroos_shmem_handle_t handle) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_SHM_CLOSE,handle,0,0,0,0,0));
}

/* Display geometry; flags tell whether a linear framebuffer is live. */
static inline int64_t zeroos_display_info(struct zeroos_display_info *info) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_DISPLAY_INFO,(uint64_t)(uintptr_t)info,sizeof(*info),
        0,0,0,0));
}

/* Pixel-mapping present: copy a source rectangle of the scanout format
 * into the live framebuffer. stride is the source row pitch in bytes;
 * pixels must reference a readable buffer of (height-1)*stride +
 * width*bpp/8 bytes. Fails ENOENT when no linear framebuffer is live. */
static inline int64_t zeroos_display_present(uint32_t x, uint32_t y,
                                             uint32_t width, uint32_t height,
                                             uint32_t stride,
                                             const void *pixels) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_DISPLAY_PRESENT,(uint64_t)x,(uint64_t)y,(uint64_t)width,
        (uint64_t)height,(uint64_t)stride,(uint64_t)(uintptr_t)pixels));
}

/* Input: nonblocking drain (0 with event, -EAGAIN when empty) and
 * blocking wait. timeout is in scheduler ticks; 0 waits forever.
 * flags accepts ZEROOS_WAIT_FLAG_NONBLOCK only. */
static inline int64_t zeroos_input_poll(struct zeroos_input_event *event) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_INPUT_POLL,(uint64_t)(uintptr_t)event,0,0,0,0,0));
}
static inline int64_t zeroos_input_wait(struct zeroos_input_event *event,
                                        uint64_t flags,
                                        uint64_t timeout_ticks) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_INPUT_WAIT,(uint64_t)(uintptr_t)event,flags,
        timeout_ticks,0,0,0));
}

/* PCI: fill `devices` with up to `capacity` snapshots of the devices the
 * kernel enumerated at boot. Returns the number of entries written, or a
 * negative errno. */
static inline int64_t zeroos_pci_list(struct zeroos_pci_device_info *devices,
                                      uint64_t capacity) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_PCI_LIST,(uint64_t)(uintptr_t)devices,capacity,0,0,0,0));
}

/* ACPI power control. action is one of ZEROOS_POWER_ACTION_*:
 *   POWEROFF (0) / REBOOT (1): quiesce filesystems, then issue the ACPI S5
 *     or reset write plan. The call returns only on failure (negative errno).
 *   STATUS (2): return the platform capability bits, without side effects.
 * Requires uid 0 (root); other callers receive -EPERM. */
#define ZEROOS_POWER_ACTION_POWEROFF 0U
#define ZEROOS_POWER_ACTION_REBOOT   1U
#define ZEROOS_POWER_ACTION_STATUS   2U
#define ZEROOS_POWER_CAP_S5         (1U << 0)
#define ZEROOS_POWER_CAP_FADT_RESET (1U << 1)
#define ZEROOS_POWER_CAP_HW_REDUCED (1U << 2)

static inline int64_t zeroos_power(uint64_t action) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_POWER,action,0,0,0,0,0));
}

/* ---- time / clock (ZEROOS_SYS_CLOCK) ---- */

static inline int64_t zeroos_clock_info_get(struct zeroos_clock_info *info) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_CLOCK,(uint64_t)(uintptr_t)info,sizeof(*info),0,0,0,0));
}

static inline int64_t zeroos_clock_monotonic_ns(void) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_CLOCK,0,0,0,0,0,0));
}

static inline int64_t zeroos_clock_wallclock_seconds(void) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_CLOCK,0,0,0,1,0,0));
}

/* ---- entropy (ZEROOS_SYS_RANDOM) ---- */

static inline int64_t zeroos_random(void *buffer, uint64_t length) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_RANDOM,(uint64_t)(uintptr_t)buffer,length,0,0,0,0));
}

/* ---- UDP sockets (ZEROOS_SYS_SOCKET_*) ----
 * bind: local_port 0 asks for an ephemeral port; returns a generation-tagged
 * handle (positive) or a negative errno. Handles are owner-bound: another
 * process cannot use them.
 * send: destination_address is the host-integer network-order IPv4 form
 * (192.0.2.1 = 0xc0000201U). Returns bytes queued, or negative errno.
 * receive: returns the datagram length, -EAGAIN when empty, -EMSGSIZE when
 * `capacity` is too small (the datagram stays queued), -EBADF for a stale or
 * foreign handle.
 * close: releases the handle; a second close is -EBADF. */

static inline int64_t zeroos_socket_bind(uint16_t local_port) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_SOCKET_BIND,local_port,0,0,0,0,0));
}

static inline int64_t zeroos_socket_send(uint64_t handle,
                                         uint32_t destination_address,
                                         uint16_t destination_port,
                                         const void *payload,
                                         uint16_t length) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_SOCKET_SEND,handle,destination_address,destination_port,
        (uint64_t)(uintptr_t)payload,length,0));
}

static inline int64_t zeroos_socket_receive(
    uint64_t handle, void *buffer, uint16_t capacity,
    struct zeroos_socket_receive_info *info) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_SOCKET_RECEIVE,handle,(uint64_t)(uintptr_t)buffer,capacity,
        (uint64_t)(uintptr_t)info,0,0));
}

static inline int64_t zeroos_socket_close(uint64_t handle) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_SOCKET_CLOSE,handle,0,0,0,0,0));
}

/* ---- login sessions (ZEROOS_SYS_SESSION_*) ----
 * open: name (UTF-8-free printable ASCII), uid/gid (root may select another
 * identity), capability mask (ZEROOS_SESSION_CAP_*). Returns a handle
 * (>0) that identifies this process's session; a process can hold at most
 * one session. While bound, the process's IPC/file/socket/display syscalls
 * are limited to the session's effective capabilities; a locked session has
 * none, and after logout the mask is permanently zero.
 * ctl: action is ZEROOS_SESSION_ACTION_LOCK/UNLOCK/LOGOUT/DETACH.
 * info: fills struct zeroos_session_info (zeroed, bound=0 when unbound). */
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
#define ZEROOS_SESSION_ACTION_LOCK   0U
#define ZEROOS_SESSION_ACTION_UNLOCK 1U
#define ZEROOS_SESSION_ACTION_LOGOUT 2U
/* Detach: release the process's session binding. Only valid for a root
 * process whose bound session is already LOGGED_OUT (so no capability is
 * regained); unlocks are refused for logged-out sessions. Returns -EPERM
 * while the session is ACTIVE or LOCKED, or for a non-root process. */
#define ZEROOS_SESSION_ACTION_DETACH 3U
/* Switch: fast user switching. Bring the caller's own session to the
 * console. At most one ACTIVE session owns the console (DISPLAY capability);
 * a second DISPLAY session opens LOCKED, and this action moves the
 * console to its session. The outgoing owner stays live and is locked (zero
 * effective capabilities, delegated handles revoked) so it can switch back
 * without re-authenticating. Only the session owner may call it; no
 * authentication is repeated and no capability is added. Returns -EBADF for
 * a free/forged handle, -EINVAL for a logged-out session or one that did not
 * request ZEROOS_SESSION_CAP_DISPLAY. */
#define ZEROOS_SESSION_ACTION_SWITCH 4U
#define ZEROOS_SESSION_STATE_FREE       0U
#define ZEROOS_SESSION_STATE_ACTIVE     1U
#define ZEROOS_SESSION_STATE_LOCKED     2U
#define ZEROOS_SESSION_STATE_LOGGED_OUT 3U

struct zeroos_session_info {
    uint64_t handle;
    uint64_t capabilities;
    uint64_t granted;
    uint32_t uid;
    uint32_t gid;
    uint32_t state;
    uint32_t bound;
};

static inline int64_t zeroos_session_open(const char *name, uint32_t name_len,
                                          uint32_t uid, uint32_t gid,
                                          uint64_t capabilities,
                                          uint64_t *handle_out) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_SESSION_OPEN,(uint64_t)(uintptr_t)name,name_len,
        (uint64_t)uid,(uint64_t)gid,capabilities,
        (uint64_t)(uintptr_t)handle_out));
}

static inline int64_t zeroos_session_ctl(uint64_t handle, uint32_t action) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_SESSION_CTL,handle,(uint64_t)action,0,0,0,0));
}

static inline int64_t zeroos_session_info(struct zeroos_session_info *info) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_SESSION_INFO,(uint64_t)(uintptr_t)info,
        sizeof(*info),0,0,0,0));
}

/* Authenticated sender of the next queued message on `handle` (receive right
 * required). Returns 0 and fills `info`, -ZEROOS_EAGAIN when the queue is
 * empty, -ZEROOS_EBADF for an invalid/insufficient handle, -ZEROOS_ENOTSUP if
 * the kernel does not provide peer identity. */
static inline int64_t zeroos_ipc_peer_info(zeroos_ipc_handle_t handle,
                                           struct zeroos_ipc_sender_info *info) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_IPC_PEER_INFO,(uint64_t)(uintptr_t)info,
        sizeof(*info),handle,0,0,0));
}

/* Snapshot the calling process's resource accounting (Section G). Pass
 * pid=0 for the caller; any other pid must belong to the same uid or the
 * caller must be uid 0. Returns 0 and fills info, -ZEROOS_EPERM for another
 * user's process, -ZEROOS_ENOENT for an unknown pid, -ZEROOS_EFAULT for a
 * short or unmapped buffer. */
static inline int64_t zeroos_proc_account(uint64_t pid,
                                          struct zeroos_proc_account *info) {
    return zeroos_syscall_result(zeroos_syscall6(
        ZEROOS_SYS_PROC_ACCOUNT,pid,(uint64_t)(uintptr_t)info,
        sizeof(*info),0,0,0));
}

#endif
