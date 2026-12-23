/* Compound File Binary container-header checks for the scratch Windows
 * installer track. This does not prove the file is an MSI database, parse
 * MSI tables, extract streams, execute custom actions or install software. */
#ifndef ZEROOS_COMPAT_MSI_H
#define ZEROOS_COMPAT_MSI_H

#include <stdint.h>

#define ZMSI_OK 0
#define ZMSI_BADARG (-1)
#define ZMSI_TRUNCATED (-2)
#define ZMSI_BAD_MAGIC (-3)
#define ZMSI_BAD_LAYOUT (-4)
#define ZMSI_UNSUPPORTED (-5)
#define ZMSI_WORKSPACE_TOO_SMALL (-6)

struct zmsi_cfb_info {
    uint16_t major_version;
    uint32_t sector_size;
    uint32_t sector_count;
    uint32_t fat_sector_count;
    uint32_t directory_sector;
    uint32_t directory_sector_count;
    uint32_t mini_stream_cutoff;
    uint32_t directory_entry_count;
    uint32_t msi_core_stream_mask; /* _Tables/_Columns/_StringPool/_StringData */
};

/* Validate the bounded CFB header/sector geometry used by MSI containers.
 * Output is unchanged on failure. The CFB header alone is not MSI validation. */
int zmsi_inspect_cfb_header(const uint8_t *file, uint32_t file_size,
                            struct zmsi_cfb_info *out_info);

/* Follow bounded DIFAT/FAT and directory-sector chains using caller-provided
 * FAT-sector-id scratch. Reports directory names and common MSI database
 * stream presence only; does not parse MSI tables or extract/install files. */
int zmsi_inspect_cfb_directory(const uint8_t *file, uint32_t file_size,
                               uint32_t *fat_sector_ids,
                               uint32_t fat_sector_capacity,
                               struct zmsi_cfb_info *out_info);
const char *zmsi_result_str(int result);

#endif
