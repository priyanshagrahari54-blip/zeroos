#include <zeroos/compat/msi.h>

#define CFB_FREESECT 0xffffffffU
#define CFB_ENDOFCHAIN 0xfffffffeU

static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0]|((uint16_t)p[1]<<8));
}

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|
           ((uint32_t)p[3]<<24);
}

int zmsi_inspect_cfb_header(const uint8_t *file, uint32_t file_size,
                            struct zmsi_cfb_info *out_info) {
    static const uint8_t magic[8]={0xd0,0xcf,0x11,0xe0,0xa1,0xb1,0x1a,0xe1};
    uint16_t minor, major, byte_order, sector_shift, mini_shift;
    uint32_t header_size, sector_size, sector_count;
    uint32_t dir_sector_count, fat_count, dir_sector, mini_cutoff;
    uint32_t mini_fat_sector, mini_fat_count, difat_sector, difat_count;
    uint32_t header_fat_refs=0;
    struct zmsi_cfb_info result;

    if (!file)
        return ZMSI_BADARG;
    if (file_size<512U)
        return ZMSI_TRUNCATED;
    for (uint32_t i=0; i<sizeof(magic); ++i)
        if (file[i]!=magic[i])
            return ZMSI_BAD_MAGIC;
    minor=rd16(file+24U);
    major=rd16(file+26U);
    byte_order=rd16(file+28U);
    sector_shift=rd16(file+30U);
    mini_shift=rd16(file+32U);
    if (major!=3U && major!=4U)
        return ZMSI_UNSUPPORTED;
    if (minor!=0x003eU || byte_order!=0xfffeU || mini_shift!=6U ||
        (major==3U && sector_shift!=9U) ||
        (major==4U && sector_shift!=12U))
        return ZMSI_BAD_LAYOUT;
    for (uint32_t i=34U; i<40U; ++i)
        if (file[i]!=0U)
            return ZMSI_BAD_LAYOUT;
    sector_size=1U<<sector_shift;
    header_size=sector_size;
    if (file_size<header_size || (file_size-header_size)%sector_size!=0)
        return ZMSI_BAD_LAYOUT;
    sector_count=(file_size-header_size)/sector_size;
    dir_sector_count=rd32(file+40U);
    fat_count=rd32(file+44U);
    dir_sector=rd32(file+48U);
    mini_cutoff=rd32(file+56U);
    mini_fat_sector=rd32(file+60U);
    mini_fat_count=rd32(file+64U);
    difat_sector=rd32(file+68U);
    difat_count=rd32(file+72U);
    if ((major==3U && dir_sector_count!=0U) ||
        (major==4U && dir_sector_count==0U) ||
        sector_count==0U || fat_count==0U || fat_count>sector_count ||
        dir_sector_count>sector_count || dir_sector>=sector_count ||
        mini_cutoff!=4096U ||
        (mini_fat_count==0U && mini_fat_sector!=CFB_ENDOFCHAIN &&
         mini_fat_sector!=CFB_FREESECT) ||
        mini_fat_count>sector_count ||
        (mini_fat_count!=0U && mini_fat_sector>=sector_count) ||
        (difat_count==0U && difat_sector!=CFB_ENDOFCHAIN &&
         difat_sector!=CFB_FREESECT) ||
        (difat_count!=0U && (difat_sector>=sector_count ||
                             difat_count>sector_count)))
        return ZMSI_BAD_LAYOUT;

    for (uint32_t i=0; i<109U; ++i) {
        uint32_t id=rd32(file+76U+i*4U);
        if (id==CFB_FREESECT)
            continue;
        if (id>=sector_count || id==dir_sector ||
            (mini_fat_count!=0U && id==mini_fat_sector) ||
            (difat_count!=0U && id==difat_sector))
            return ZMSI_BAD_LAYOUT;
        for (uint32_t j=0; j<i; ++j)
            if (rd32(file+76U+j*4U)==id)
                return ZMSI_BAD_LAYOUT;
        ++header_fat_refs;
    }
    if (header_fat_refs>fat_count ||
        (header_fat_refs<fat_count && difat_count==0U) ||
        (uint64_t)header_fat_refs+
            (uint64_t)difat_count*(sector_size/4U-1U)<fat_count)
        return ZMSI_BAD_LAYOUT;

    result.major_version=major;
    result.sector_size=sector_size;
    result.sector_count=sector_count;
    result.fat_sector_count=fat_count;
    result.directory_sector=dir_sector;
    result.directory_sector_count=dir_sector_count;
    result.mini_stream_cutoff=mini_cutoff;
    result.directory_entry_count=0;
    result.msi_core_stream_mask=0;
    if (out_info)
        *out_info=result;
    return ZMSI_OK;
}

static const uint8_t *cfb_sector(const uint8_t *file,
                                 const struct zmsi_cfb_info *info,
                                 uint32_t sector_id) {
    uint64_t offset=(uint64_t)info->sector_size+
                    (uint64_t)sector_id*info->sector_size;
    return file+offset;
}

static int cfb_add_fat_id(uint32_t id, uint32_t sector_count,
                          uint32_t *fat_ids, uint32_t capacity,
                          uint32_t *count) {
    if (id>=sector_count || *count>=capacity)
        return 0;
    fat_ids[(*count)++]=id;
    return 1;
}

static int cfb_collect_fat_ids(const uint8_t *file,
                               const struct zmsi_cfb_info *info,
                               uint32_t *fat_ids, uint32_t capacity) {
    uint32_t count=0;
    uint32_t current=rd32(file+68U);
    uint32_t difat_count=rd32(file+72U);
    for (uint32_t i=0; i<109U; ++i) {
        uint32_t id=rd32(file+76U+i*4U);
        if (id==CFB_FREESECT)
            continue;
        if (!cfb_add_fat_id(id,info->sector_count,fat_ids,capacity,&count))
            return 0;
    }
    for (uint32_t chain=0; chain<difat_count; ++chain) {
        const uint8_t *sector;
        uint32_t per_sector=info->sector_size/4U;
        uint32_t next;
        if (current>=info->sector_count)
            return 0;
        sector=cfb_sector(file,info,current);
        for (uint32_t i=0; i<per_sector-1U; ++i) {
            uint32_t id=rd32(sector+i*4U);
            if (id==CFB_FREESECT)
                continue;
            if (!cfb_add_fat_id(id,info->sector_count,fat_ids,capacity,
                                &count))
                return 0;
        }
        next=rd32(sector+(per_sector-1U)*4U);
        if (chain+1U==difat_count) {
            if (next!=CFB_ENDOFCHAIN && next!=CFB_FREESECT)
                return 0;
        } else {
            if (next>=info->sector_count)
                return 0;
            current=next;
        }
    }
    return count==info->fat_sector_count;
}

static int cfb_fat_entry(const uint8_t *file,
                         const struct zmsi_cfb_info *info,
                         const uint32_t *fat_ids, uint32_t sector_id,
                         uint32_t *entry_out) {
    uint32_t per_sector=info->sector_size/4U;
    uint32_t fat_index=sector_id/per_sector;
    uint32_t entry_index=sector_id%per_sector;
    if (fat_index>=info->fat_sector_count)
        return 0;
    *entry_out=rd32(cfb_sector(file,info,fat_ids[fat_index])+entry_index*4U);
    return 1;
}

static int cfb_validate_fat(const uint8_t *file,
                            const struct zmsi_cfb_info *info,
                            const uint32_t *fat_ids) {
    for (uint32_t sector=0; sector<info->sector_count; ++sector) {
        uint32_t next;
        if (!cfb_fat_entry(file,info,fat_ids,sector,&next))
            return 0;
        if (next>=info->sector_count && next!=CFB_FREESECT &&
            next!=CFB_ENDOFCHAIN && next!=0xfffffffdU &&
            next!=0xfffffffcU)
            return 0;
    }
    return 1;
}

static int cfb_chain_length(const uint8_t *file,
                            const struct zmsi_cfb_info *info,
                            const uint32_t *fat_ids, uint32_t start,
                            uint32_t *length_out) {
    uint32_t current=start;
    uint32_t length=0;
    while (length<info->sector_count) {
        uint32_t next;
        if (current>=info->sector_count ||
            !cfb_fat_entry(file,info,fat_ids,current,&next))
            return 0;
        ++length;
        if (next==CFB_ENDOFCHAIN) {
            *length_out=length;
            return 1;
        }
        if (next>=info->sector_count)
            return 0;
        current=next;
    }
    return 0; /* cycle or overlong chain */
}

static int cfb_name_is(const uint8_t *entry, const char *ascii,
                       uint16_t name_bytes) {
    uint32_t chars=(uint32_t)name_bytes/2U;
    uint32_t length=0;
    while (ascii[length])
        ++length;
    if (chars!=length+1U)
        return 0;
    for (uint32_t i=0; i<length; ++i)
        if (entry[i*2U]!=(uint8_t)ascii[i] || entry[i*2U+1U]!=0U)
            return 0;
    return entry[length*2U]==0U && entry[length*2U+1U]==0U;
}

static int cfb_validate_directory_entry(const uint8_t *entry,
                                        uint32_t entry_index,
                                        uint32_t entry_count,
                                        uint32_t sector_count,
                                        uint16_t major,
                                        uint32_t *core_mask) {
    uint8_t type=entry[66U];
    uint16_t name_bytes=rd16(entry+64U);
    uint64_t stream_size=(uint64_t)rd32(entry+120U)|
                         ((uint64_t)rd32(entry+124U)<<32);
    if (type==0U)
        return name_bytes==0U;
    if (type!=1U && type!=2U && type!=5U)
        return 0;
    if (name_bytes<2U || name_bytes>64U || (name_bytes&1U)!=0 ||
        entry[name_bytes-2U]!=0U || entry[name_bytes-1U]!=0U)
        return 0;
    for (uint32_t i=0; i<3U; ++i) {
        uint32_t child=rd32(entry+68U+i*4U);
        if (child!=CFB_FREESECT && child>=entry_count)
            return 0;
    }
    if (type==5U && entry_index!=0U)
        return 0;
    if (major==3U && rd32(entry+124U)!=0U)
        return 0;
    if (type==2U && stream_size>=4096U && stream_size!=0U &&
        rd32(entry+116U)>=sector_count)
        return 0; /* regular stream start sector is out of range */
    if (type==2U) {
        if (cfb_name_is(entry,"_Tables",name_bytes)) *core_mask|=1U;
        if (cfb_name_is(entry,"_Columns",name_bytes)) *core_mask|=2U;
        if (cfb_name_is(entry,"_StringPool",name_bytes)) *core_mask|=4U;
        if (cfb_name_is(entry,"_StringData",name_bytes)) *core_mask|=8U;
    }
    return 1;
}

int zmsi_inspect_cfb_directory(const uint8_t *file, uint32_t file_size,
                               uint32_t *fat_sector_ids,
                               uint32_t fat_sector_capacity,
                               struct zmsi_cfb_info *out_info) {
    struct zmsi_cfb_info info;
    uint32_t directory_sectors, entry_count, current;
    uint32_t core_mask=0;
    int rc=zmsi_inspect_cfb_header(file,file_size,&info);
    if (rc!=ZMSI_OK)
        return rc;
    if (!fat_sector_ids)
        return ZMSI_BADARG;
    if (fat_sector_capacity<info.fat_sector_count)
        return ZMSI_WORKSPACE_TOO_SMALL;
    if (!cfb_collect_fat_ids(file,&info,fat_sector_ids,
                             fat_sector_capacity) ||
        !cfb_validate_fat(file,&info,fat_sector_ids))
        return ZMSI_BAD_LAYOUT;
    if (!cfb_chain_length(file,&info,fat_sector_ids,info.directory_sector,
                          &directory_sectors) ||
        (info.major_version==4U &&
         directory_sectors!=info.directory_sector_count))
        return ZMSI_BAD_LAYOUT;
    {
        uint64_t slots=(uint64_t)directory_sectors*(info.sector_size/128U);
        if (slots==0U || slots>0xffffffffULL)
            return ZMSI_BAD_LAYOUT;
        entry_count=(uint32_t)slots;
    }
    current=info.directory_sector;
    for (uint32_t sector_index=0; sector_index<directory_sectors;
         ++sector_index) {
        const uint8_t *sector=cfb_sector(file,&info,current);
        uint32_t per_sector=info.sector_size/128U;
        for (uint32_t i=0; i<per_sector; ++i) {
            uint32_t entry_index=sector_index*per_sector+i;
            const uint8_t *entry=sector+i*128U;
            if (!cfb_validate_directory_entry(entry,entry_index,entry_count,
                                               info.sector_count,
                                               info.major_version,&core_mask))
                return ZMSI_BAD_LAYOUT;
        }
        if (sector_index+1U<directory_sectors) {
            if (!cfb_fat_entry(file,&info,fat_sector_ids,current,&current))
                return ZMSI_BAD_LAYOUT;
        }
    }
    {
        const uint8_t *root=cfb_sector(file,&info,info.directory_sector);
        if (rd16(root+64U)!=22U || root[66U]!=5U ||
            !cfb_name_is(root,"Root Entry",22U))
            return ZMSI_BAD_LAYOUT;
    }
    info.directory_entry_count=entry_count;
    info.msi_core_stream_mask=core_mask;
    if (out_info)
        *out_info=info;
    return ZMSI_OK;
}

const char *zmsi_result_str(int result) {
    switch (result) {
    case ZMSI_OK: return "ok";
    case ZMSI_BADARG: return "bad argument";
    case ZMSI_TRUNCATED: return "truncated CFB container";
    case ZMSI_BAD_MAGIC: return "not a CFB container";
    case ZMSI_BAD_LAYOUT: return "invalid CFB header/sector geometry";
    case ZMSI_UNSUPPORTED: return "unsupported CFB version";
    case ZMSI_WORKSPACE_TOO_SMALL: return "FAT-sector workspace too small";
    default: return "unknown";
    }
}
