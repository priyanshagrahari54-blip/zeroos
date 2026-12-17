#include <zeroos/desktop/common.h>

/* GCC's may_alias type keeps the aligned word-copy path legal under strict
 * aliasing while retaining the byte API expected by the freestanding desktop
 * runtime. The CPU target is x86-64; alignment is checked before each wider
 * access so this path never relies on unaligned loads/stores. */
typedef uint64_t zd_alias_u64 __attribute__((__may_alias__));
typedef uint32_t zd_alias_u32 __attribute__((__may_alias__));

void *zd_memset(void *destination, int value, size_t length) {
    uint8_t *bytes = (uint8_t *)destination;
    size_t index;
    for (index = 0; index < length; ++index)
        bytes[index] = (uint8_t)value;
    return destination;
}

void *zd_memcpy(void *destination, const void *source, size_t length) {
    uint8_t *out = (uint8_t *)destination;
    const uint8_t *in = (const uint8_t *)source;
    size_t index = 0;

    if (length == 0 || out == in)
        return destination;

    /* Most compositor rows have matching alignment. Copy a short prefix to
     * align both pointers, then move full words and finish the tail. */
    if ((((uintptr_t)out ^ (uintptr_t)in) & (sizeof(uint64_t) - 1U)) == 0) {
        while (index < length && ((uintptr_t)(out + index) & 7U) != 0) {
            out[index] = in[index];
            ++index;
        }
        while (length - index >= sizeof(uint64_t)) {
            *(zd_alias_u64 *)(void *)(out + index) =
                *(const zd_alias_u64 *)(const void *)(in + index);
            index += sizeof(uint64_t);
        }
    } else if ((((uintptr_t)out ^ (uintptr_t)in) & (sizeof(uint32_t) - 1U)) == 0) {
        while (index < length && ((uintptr_t)(out + index) & 3U) != 0) {
            out[index] = in[index];
            ++index;
        }
        while (length - index >= sizeof(uint32_t)) {
            *(zd_alias_u32 *)(void *)(out + index) =
                *(const zd_alias_u32 *)(const void *)(in + index);
            index += sizeof(uint32_t);
        }
    }
    while (index < length) {
        out[index] = in[index];
        ++index;
    }
    return destination;
}

void *zd_memmove(void *destination, const void *source, size_t length) {
    uint8_t *out = (uint8_t *)destination;
    const uint8_t *in = (const uint8_t *)source;
    if (out == in || length == 0)
        return destination;
    if (out < in) {
        size_t index;
        for (index = 0; index < length; ++index)
            out[index] = in[index];
    } else {
        size_t index = length;
        while (index) {
            --index;
            out[index] = in[index];
        }
    }
    return destination;
}

int zd_memcmp(const void *a, const void *b, size_t length) {
    const uint8_t *left = (const uint8_t *)a;
    const uint8_t *right = (const uint8_t *)b;
    size_t index;
    for (index = 0; index < length; ++index) {
        if (left[index] != right[index])
            return left[index] < right[index] ? -1 : 1;
    }
    return 0;
}
