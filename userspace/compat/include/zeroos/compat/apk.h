/* Bounded APK/ZIP structural inspection only. This does not authenticate,
 * verify payload CRCs, decompress/extract or install an APK, check overlap among
 * all local payload ranges, or execute DEX/native code. */
#ifndef ZEROOS_COMPAT_APK_H
#define ZEROOS_COMPAT_APK_H

#include <stdint.h>

#define ZAPK_OK 0
#define ZAPK_BADARG (-1)
#define ZAPK_TRUNCATED (-2)
#define ZAPK_BAD_ZIP (-3)
#define ZAPK_UNSUPPORTED (-4)
#define ZAPK_UNSAFE_PATH (-5)

#define ZAPK_METHOD_STORE 0U
#define ZAPK_METHOD_DEFLATE 8U

struct zapk_entry_ref {
    uint32_t local_header_offset;
    uint32_t data_offset;
    uint32_t compressed_size;
    uint32_t uncompressed_size;
    uint16_t compression_method;
    uint16_t general_flags;
};

struct zapk_info {
    uint16_t entry_count;
    uint16_t manifest_count;
    uint16_t dex_count;
    uint16_t arm64_library_count;
    uint16_t x86_64_library_count;
    uint64_t total_uncompressed_bytes;
    struct zapk_entry_ref manifest;
    struct zapk_entry_ref first_dex;
};

/* Validate classic single-disk ZIP bounds and local/central header agreement.
 * ZIP64, encryption, and compression methods other than STORE/DEFLATE are
 * explicitly unsupported. Output is unchanged on failure. */
int zapk_inspect(const uint8_t *archive, uint32_t archive_size,
                 struct zapk_info *out_info);
const char *zapk_result_str(int result);

#endif
