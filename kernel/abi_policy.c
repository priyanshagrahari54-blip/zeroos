#include "abi_policy.h"

int abi_handshake_check(uint32_t kernel_version, uint32_t kernel_size,
                        uint32_t caller_version, uint32_t caller_size) {
    if (kernel_version == 0U || kernel_size == 0U)
        return -1;
    if (caller_size < kernel_size)
        return -1;
    /* Major must match; a higher caller minor is forward-compatible (it may
     * know optional trailing fields this kernel does not), a lower caller
     * minor is fine because every minor bump is strictly additive. */
    if ((caller_version >> 16) != (kernel_version >> 16))
        return -2;
    return 0;
}

uint32_t abi_copy_size(uint32_t capacity, uint32_t structure_size) {
    if (capacity < structure_size)
        return 0U;
    return structure_size;
}

int abi_host_is_little_endian(void) {
#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__)
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    return 0;
#else
    return 1;
#endif
#else
    /* No compiler byte-order macro: the ABI is only defined for x86-64, so
     * fail closed rather than guessing. */
    return ZEROOS_ABI_LITTLE_ENDIAN ? 1 : 0;
#endif
}

int abi_policy_self_test(void) {
    /* Flag masking is fail-closed. */
    if (!abi_flags_allowed(0U, 0U) || !abi_flags_allowed(1ULL, 1ULL) ||
        abi_flags_allowed(2ULL, 1ULL) || abi_flags_allowed(~0ULL, 1ULL))
        return -1;
    /* Handshake: at least the structure, exact major version. */
    if (abi_handshake_check(0x10002U, 24U, 0x10002U, 24U) != 0 ||
        abi_handshake_check(0x10002U, 24U, 0x10001U, 24U) != 0 ||
        abi_handshake_check(0x10002U, 24U, 0x10002U, 32U) != 0)
        return -2;
    if (abi_handshake_check(0x10002U, 24U, 0x10002U, 23U) != -1 ||
        abi_handshake_check(0x10002U, 24U, 0x20000U, 24U) != -2 ||
        abi_handshake_check(0U, 24U, 0U, 24U) != -1)
        return -3;
    /* Copy sizing never partially transfers a structure. */
    if (abi_copy_size(24U, 24U) != 24U || abi_copy_size(32U, 24U) != 24U ||
        abi_copy_size(23U, 24U) != 0U || abi_copy_size(0U, 24U) != 0U)
        return -4;
    if (!abi_host_is_little_endian())
        return -5;
    /* Optional trailing field: present only when the buffer really covers it;
     * arithmetic must not overflow. */
    if (!abi_optional_field_present(48U, 40U, 8U) ||
        abi_optional_field_present(44U, 40U, 8U) ||
        abi_optional_field_present(40U, 40U, 8U) ||
        abi_optional_field_present(0U, 0U, 8U) ||
        abi_optional_field_present(48U, 40U, 0U) ||
        abi_optional_field_present(0xffffffffU, 0xfffffff0U, 0x20U))
        return -6;
    return 0;
}
