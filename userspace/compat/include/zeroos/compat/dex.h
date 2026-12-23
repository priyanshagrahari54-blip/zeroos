/* Bounded DEX header/map-list inspection for the scratch Android runtime.
 * This is structural validation only: no checksum/signature verification,
 * bytecode verification, class loading or instruction execution. */
#ifndef ZEROOS_COMPAT_DEX_H
#define ZEROOS_COMPAT_DEX_H

#include <stdint.h>

#define ZDEX_OK 0
#define ZDEX_BADARG (-1)
#define ZDEX_TRUNCATED (-2)
#define ZDEX_BAD_MAGIC (-3)
#define ZDEX_BAD_LAYOUT (-4)
#define ZDEX_UNSUPPORTED (-5)

#define ZDEX_HEADER_SIZE 112U

struct zdex_info {
    uint32_t version;       /* 35, 37, ..., 41 */
    uint32_t file_size;
    uint32_t map_item_count;
    uint32_t string_ids_count;
    uint32_t type_ids_count;
    uint32_t proto_ids_count;
    uint32_t field_ids_count;
    uint32_t method_ids_count;
    uint32_t class_defs_count;
    uint32_t data_size;
    uint32_t data_offset;
};

/* Validate bounded DEX header tables and map-list entries. file_size must
 * match the encoded DEX size. Output is unchanged on failure. */
int zdex_inspect(const uint8_t *dex, uint32_t buffer_size,
                 struct zdex_info *out_info);
const char *zdex_result_str(int result);

#endif
