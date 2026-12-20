#ifndef ZEROOS_ABI_POLICY_H
#define ZEROOS_ABI_POLICY_H

/*
 * ZEROOS syscall ABI policy core (pure, host-testable).
 *
 * Section F of ZEROOS_REMAINING_GAP_CLOSURE.md: one place that states the
 * rules every public syscall structure and flag word obeys, and lets the host
 * test prove the rules without booting the kernel:
 *
 *   1. Endianness. The syscall ABI is little-endian only. A structure is a
 *      packed sequence of little-endian scalars with no host-endian fields;
 *      kernel and Ring 3 are both x86-64 (see docs/ZEROOS_MASTER/ABI.md).
 *   2. Alignment and padding. Every structure crossing the boundary is laid
 *      out with natural alignment, has no implicit padding holes, and any
 *      explicit tail hole is a zeroed `reserved` field (structure size is a
 *      multiple of every member alignment).
 *   3. Fixed widths. Only uint8_t/int8_t/uint16_t/int16_t/uint32_t/int32_t/
 *      uint64_t/int64_t appear in public structures; never `int`, `long`,
 *      `size_t` or `unsigned long` (those follow the compiler, not the ABI).
 *   4. Versioning. `struct zeroos_abi_info` carries the ABI version (major
 *      integer), the expected structure size, the feature bitmask and the
 *      maximum transfer. A caller passes its own buffer size; the kernel
 *      refuses a buffer smaller than the structure (`-EFAULT`), never writes
 *      more than the caller's capacity, and the caller rejects a version
 *      mismatch.
 *   5. Reserved fields and forward compatibility. Reserved fields are zero on
 *      input and zero on output; a kernel never reads a reserved field and a
 *      caller never requires one. A caller may pass a *larger* output buffer
 *      than the structure (optional trailing fields); the kernel writes only
 *      the structure and copies back `min(capacity, sizeof)`. A kernel may
 *      extend a structure only by appending fields and bumping the ABI minor.
 *   6. Unknown mandatory flags. Every flags argument is masked against its
 *      `*_VALID_FLAGS` word; an unknown bit is `-EINVAL` (fail closed), never
 *      ignored. Unknown bits in a *request* word are never silently dropped.
 *   7. Optional fields. Only fields documented as optional (currently none)
 *      are ignored when unknown; the lookup is explicit so adding one is a
 *      deliberate change with a test.
 */

#include "types.h"

#define ZEROOS_ABI_LITTLE_ENDIAN 1U

enum abi_flag_policy {
    ABI_FLAGS_MANDATORY = 0,      /* unknown bit => -EINVAL */
    ABI_FLAGS_OPTIONAL_IGNORED = 1 /* unknown bit ignored (explicitly allowed) */
};

/* Returns 1 when `requested` has no bits outside `valid`, 0 otherwise. */
static inline int abi_flags_allowed(uint64_t requested, uint64_t valid) {
    return (requested & ~valid) == 0ULL;
}

/* Checks the `struct zeroos_abi_info` handshake. `caller_size` is the buffer
 * the caller passed; `kernel_version`/`kernel_size` are the kernel's. Returns
 * 0 when the handshake is acceptable: the buffer is at least what the kernel
 * would write and the caller's ABI major version matches. `-1` on a short
 * buffer, `-2` on a version mismatch. */
int abi_handshake_check(uint32_t kernel_version, uint32_t kernel_size,
                        uint32_t caller_version, uint32_t caller_size);

/* Returns the number of bytes a kernel may copy into a caller buffer of
 * `capacity` when transferring `structure_size` bytes: the minimum, or 0 if
 * `capacity` is smaller than `structure_size` (the caller gets -EFAULT from
 * the syscall instead of a partial structure). */
uint32_t abi_copy_size(uint32_t capacity, uint32_t structure_size);

/* Returns 1 when a caller buffer of `capacity` bytes carries the optional
 * trailing field starting at `field_offset` with `field_size` bytes. An
 * absent optional field is ignored only when the field is explicitly declared
 * optional (ABI_FLAGS_OPTIONAL_IGNORED above). Structures growing optional
 * trailing fields must append them and bump the ABI minor. */
static inline int abi_optional_field_present(uint32_t capacity,
                                             uint32_t field_offset,
                                             uint32_t field_size) {
    if (field_size == 0U)
        return 0;
    if (field_offset > capacity)
        return 0;
    if (field_size > capacity - field_offset)
        return 0;
    return 1;
}

/* Endianness probe for the build: returns 1 when the host is little-endian
 * (the only supported ABI byte order). */
int abi_host_is_little_endian(void);

/* Boot self-test: validates the policy helpers and the ABI shapes supplied by
 * the caller (sizes/alignments measured at compile time in syscall.c). Returns
 * 0 on success, negative on a contract violation. */
int abi_policy_self_test(void);

#endif
