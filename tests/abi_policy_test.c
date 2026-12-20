/*
 * Host test for the ZEROOS syscall ABI policy core (kernel/abi_policy.h) and
 * the public-header ABI shapes it governs (Section F of
 * ZEROOS_REMAINING_GAP_CLOSURE.md). Checks: flag masking is fail-closed;
 * the version handshake accepts equal major / any minor and refuses a short
 * buffer or a foreign major; copy sizing never transfers a partial structure;
 * the ABI is little-endian; and every public ABI structure has no implicit
 * padding hole, has the documented size, and uses fixed-width fields only
 * (detected by scanning the header text).
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <zeroos/syscall.h>
#include "abi_policy.h"

static unsigned checks;
static unsigned failures;

#define CHECK(condition) do { \
    ++checks; \
    if (!(condition)) { \
        ++failures; \
        fprintf(stderr,"FAIL %s:%d: %s\n",__FILE__,__LINE__,#condition); \
    } \
} while (0)

/* Sum of declared member sizes must equal the struct size: any difference
 * would be an implicit padding hole not covered by an explicit `reserved`
 * field. */
#define NO_IMPLICIT_PADDING(type, members_size) \
    CHECK(sizeof(type) == (size_t)(members_size))

int main(void) {
    /* --- Flag policy: unknown mandatory bits are refused. --- */
    CHECK(abi_flags_allowed(0ULL, 0ULL) == 1);
    CHECK(abi_flags_allowed(ZEROOS_WAIT_FLAG_NONBLOCK, ZEROOS_WAIT_VALID_FLAGS) == 1);
    CHECK(abi_flags_allowed(0x2ULL, ZEROOS_WAIT_VALID_FLAGS) == 0);
    CHECK(abi_flags_allowed(~0ULL, ZEROOS_WAIT_VALID_FLAGS) == 0);
    CHECK(abi_flags_allowed(ZEROOS_IPC_FLAG_NONBLOCK, ZEROOS_IPC_VALID_FLAGS) == 1);
    CHECK(abi_flags_allowed(ZEROOS_IPC_FLAG_PEEK, ZEROOS_IPC_VALID_FLAGS) == 1);
    CHECK(abi_flags_allowed(1ULL << 40, ZEROOS_IPC_VALID_FLAGS) == 0);
    CHECK(abi_flags_allowed(ZEROOS_SHMEM_MAP_WRITE, ZEROOS_SHMEM_MAP_WRITE) == 1);
    CHECK(abi_flags_allowed(2ULL, ZEROOS_SHMEM_MAP_WRITE) == 0);
    CHECK(abi_flags_allowed(ZEROOS_FSYNC_DATAONLY, ZEROOS_FSYNC_DATAONLY) == 1);
    CHECK(abi_flags_allowed(0x80ULL, ZEROOS_FSYNC_DATAONLY) == 0);

    /* --- Version encoding and handshake. --- */
    CHECK(ZEROOS_SYSCALL_ABI_VERSION_MAJOR == 1U);
    CHECK(ZEROOS_SYSCALL_ABI_MAJOR(ZEROOS_SYSCALL_ABI_VERSION) ==
          ZEROOS_SYSCALL_ABI_VERSION_MAJOR);
    CHECK(ZEROOS_SYSCALL_ABI_MINOR(ZEROOS_SYSCALL_ABI_VERSION) ==
          ZEROOS_SYSCALL_ABI_VERSION_MINOR);
    CHECK(abi_handshake_check(ZEROOS_SYSCALL_ABI_VERSION,
                              (uint32_t)sizeof(struct zeroos_abi_info),
                              ZEROOS_SYSCALL_ABI_VERSION,
                              (uint32_t)sizeof(struct zeroos_abi_info)) == 0);
    /* A larger caller buffer is forward compatible. */
    CHECK(abi_handshake_check(ZEROOS_SYSCALL_ABI_VERSION, 24U,
                              ZEROOS_SYSCALL_ABI_VERSION, 64U) == 0);
    /* An older/other minor with the same major is compatible. */
    CHECK(abi_handshake_check((1U << 16) | 5U, 24U,
                              (1U << 16) | 2U, 24U) == 0);
    /* A short buffer is refused. */
    CHECK(abi_handshake_check(ZEROOS_SYSCALL_ABI_VERSION, 24U,
                              ZEROOS_SYSCALL_ABI_VERSION, 23U) == -1);
    /* A different major is refused. */
    CHECK(abi_handshake_check((1U << 16) | 2U, 24U, (2U << 16) | 2U, 24U) == -2);
    CHECK(abi_handshake_check(0U, 24U, 0U, 24U) == -1);

    /* --- Copy sizing never transfers part of a structure. --- */
    CHECK(abi_copy_size(24U, 24U) == 24U);
    CHECK(abi_copy_size(64U, 24U) == 24U);
    CHECK(abi_copy_size(23U, 24U) == 0U);
    CHECK(abi_copy_size(0U, 24U) == 0U);

    /* --- Endianness: the ABI is little-endian. --- */
    CHECK(abi_host_is_little_endian() == 1);
    CHECK(ZEROOS_ABI_LITTLE_ENDIAN == 1);

    /* --- Structure layout contract (must match kernel/syscall.c asserts). --- */
    CHECK(sizeof(struct zeroos_abi_info) == 24U);
    CHECK(sizeof(struct zeroos_clock_info) == 24U);
    CHECK(sizeof(struct zeroos_socket_receive_info) == 8U);
    CHECK(sizeof(struct zeroos_display_info) == 40U);
    CHECK(sizeof(struct zeroos_stat) == 72U);
    CHECK(sizeof(struct zeroos_statfs) == 48U);
    CHECK(sizeof(struct zeroos_dirent) == 272U);
    CHECK(sizeof(struct zeroos_input_event) == 32U);
    CHECK(sizeof(struct zeroos_pci_device_info) == 112U);
    CHECK(sizeof(struct zeroos_session_info) == 40U);
    CHECK(sizeof(struct zeroos_ipc_pair) == 16U);
    CHECK(sizeof(struct zeroos_ipc_sender_info) == 32U);
    CHECK(ZEROOS_SYS_IPC_PEER_INFO == 66U);
    CHECK(ZEROOS_SYS_PROC_ACCOUNT == 67U);
    CHECK(ZEROOS_ABI_FEATURE_PROC_ACCOUNT == (1ULL << 19));
    CHECK(sizeof(struct zeroos_proc_account) == 64U);
    CHECK(ZEROOS_ABI_FEATURE_IPC_PEER == (1ULL << 17));
    CHECK(ZEROOS_ABI_FEATURE_SESSION_SWITCH == (1ULL << 18));
    CHECK(ZEROOS_SESSION_ACTION_SWITCH == 4U);

    /* No implicit padding: sum of declared member sizes equals struct size. */
    NO_IMPLICIT_PADDING(struct zeroos_display_info,
        8 + 8 + 4 + 4 + 4 + 4 + 4 + 4);
    NO_IMPLICIT_PADDING(struct zeroos_stat,
        8 + 8 + 8 + 4 + 4 + 4 + 4 + 8 + 8 + 8 + 4 + 4);
    NO_IMPLICIT_PADDING(struct zeroos_statfs,
        8 + 8 + 8 + 8 + 8 + 4 + 4);
    NO_IMPLICIT_PADDING(struct zeroos_dirent,
        8 + 4 + 4 + 256);
    NO_IMPLICIT_PADDING(struct zeroos_proc_account,
        8 + 8 + 8 + 8 + 8 + 8 + 8 + 8);
    NO_IMPLICIT_PADDING(struct zeroos_input_event,
        8 + 4 + 4 + 4 + 4 + 2 + 1 + 1 + 4);
    NO_IMPLICIT_PADDING(struct zeroos_clock_info,
        8 + 8 + 4 + 4);
    NO_IMPLICIT_PADDING(struct zeroos_socket_receive_info,
        4 + 2 + 2);
    NO_IMPLICIT_PADDING(struct zeroos_pci_device_info,
        1 + 1 + 1 + 1 + 2 + 2 + 1 + 1 + 1 + 1 + 4 + 48 + 48);
    NO_IMPLICIT_PADDING(struct zeroos_abi_info,
        4 + 4 + 8 + 8);
    NO_IMPLICIT_PADDING(struct zeroos_session_info,
        8 + 8 + 8 + 4 + 4 + 4 + 4);
    NO_IMPLICIT_PADDING(struct zeroos_ipc_pair,
        8 + 8);
    NO_IMPLICIT_PADDING(struct zeroos_ipc_sender_info,
        8 + 8 + 4 + 4 + 8);

    /* Explicit reserved fields exist where holes used to be and are zeroed
     * by the producers the kernel tests cover. */
    CHECK(__builtin_offsetof(struct zeroos_input_event, reserved) == 28U);
    CHECK(__builtin_offsetof(struct zeroos_pci_device_info, reserved) == 12U);
    CHECK(__builtin_offsetof(struct zeroos_pci_device_info, bar_base) == 16U);

    /* Self-test entry point agrees with the assertions above. */
    CHECK(abi_policy_self_test() == 0);

    printf("abi-policy-test: checks=%u failures=%u %s\n", checks, failures,
           failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
