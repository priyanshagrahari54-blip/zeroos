/* Classic ZIP/APK structure scanner. No allocation, extraction or crypto. */
#include <zeroos/compat/apk.h>

static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void zero_bytes(void *memory, uint32_t length) {
    uint8_t *bytes=(uint8_t *)memory;
    uint32_t i;
    for (i=0; i<length; ++i)
        bytes[i]=0;
}

static int bytes_equal(const uint8_t *a, const char *b, uint32_t length) {
    uint32_t i;
    for (i=0; i<length; ++i)
        if (a[i]!=(uint8_t)b[i])
            return 0;
    return 1;
}

static int bytes_suffix(const uint8_t *name, uint16_t length,
                        const char *suffix, uint32_t suffix_length) {
    uint32_t i;
    if ((uint32_t)length<suffix_length)
        return 0;
    for (i=0; i<suffix_length; ++i)
        if (name[(uint32_t)length-suffix_length+i]!=(uint8_t)suffix[i])
            return 0;
    return 1;
}

static int safe_archive_path(const uint8_t *name, uint16_t length) {
    uint32_t i, component_start=0;
    if (!name || !length || name[0]=='/')
        return 0;
    for (i=0; i<=length; ++i) {
        if (i==length || name[i]=='/') {
            uint32_t component_length=i-component_start;
            int trailing_slash=(i==length && length>0 && name[length-1U]=='/');
            if (!component_length) {
                if (trailing_slash && i==length)
                    break;
                return 0;
            }
            if ((component_length==1U && name[component_start]=='.') ||
                (component_length==2U && name[component_start]=='.' &&
                 name[component_start+1U]=='.'))
                return 0;
            component_start=i+1U;
        } else if (name[i]=='\\' || name[i]==':' || name[i]<0x20U ||
                   name[i]==0x7fU) {
            return 0;
        }
    }
    return 1;
}

static int is_dex_name(const uint8_t *name, uint16_t length) {
    uint32_t i=7U;
    if (length<11U || !bytes_equal(name,"classes",7U))
        return 0;
    if (name[i]=='.')
        return bytes_suffix(name,length,".dex",4U) && length==11U;
    if (name[i]<'0' || name[i]>'9')
        return 0;
    while (i<length && name[i]>='0' && name[i]<='9')
        ++i;
    return i+4U==length && bytes_equal(name+i,".dex",4U);
}

static int is_arm64_library(const uint8_t *name, uint16_t length) {
    return length>17U && bytes_equal(name,"lib/arm64-v8a/",14U) &&
           bytes_suffix(name,length,".so",3U);
}

static int is_x86_64_library(const uint8_t *name, uint16_t length) {
    return length>14U && bytes_equal(name,"lib/x86_64/",11U) &&
           bytes_suffix(name,length,".so",3U);
}

static int eocd_find(const uint8_t *archive, uint32_t archive_size,
                     uint32_t *out_offset) {
    uint32_t start, pos;
    if (archive_size<22U)
        return ZAPK_TRUNCATED;
    start=archive_size>65557U ? archive_size-65557U : 0U;
    pos=archive_size-22U;
    for (;;) {
        if (rd32(archive+pos)==0x06054b50U) {
            uint16_t comment_length=rd16(archive+pos+20U);
            if ((uint64_t)pos+22ULL+comment_length==archive_size) {
                *out_offset=pos;
                return ZAPK_OK;
            }
        }
        if (pos==start)
            break;
        --pos;
    }
    return ZAPK_BAD_ZIP;
}

int zapk_inspect(const uint8_t *archive, uint32_t archive_size,
                 struct zapk_info *out_info) {
    struct zapk_info result;
    uint32_t eocd_offset, cd_offset, cd_size, cd_pos;
    uint16_t entries_disk, entry_count;
    uint64_t cd_end;
    uint32_t entry_index;
    int rc;

    if (!archive || !out_info)
        return ZAPK_BADARG;
    rc=eocd_find(archive,archive_size,&eocd_offset);
    if (rc!=ZAPK_OK)
        return rc;

    if (rd16(archive+eocd_offset+4U)!=0U ||
        rd16(archive+eocd_offset+6U)!=0U)
        return ZAPK_UNSUPPORTED; /* multi-disk ZIP */
    entries_disk=rd16(archive+eocd_offset+8U);
    entry_count=rd16(archive+eocd_offset+10U);
    cd_size=rd32(archive+eocd_offset+12U);
    cd_offset=rd32(archive+eocd_offset+16U);
    if (entries_disk==0xffffU || entry_count==0xffffU ||
        cd_size==0xffffffffU || cd_offset==0xffffffffU)
        return ZAPK_UNSUPPORTED; /* ZIP64 */
    if (entries_disk!=entry_count)
        return ZAPK_UNSUPPORTED;
    cd_end=(uint64_t)cd_offset+cd_size;
    if (cd_offset>eocd_offset || cd_end!=eocd_offset)
        return ZAPK_BAD_ZIP;

    zero_bytes(&result,(uint32_t)sizeof(result));
    result.entry_count=entry_count;
    cd_pos=cd_offset;
    for (entry_index=0; entry_index<entry_count; ++entry_index) {
        const uint8_t *central;
        const uint8_t *local;
        const uint8_t *name;
        uint16_t flags, method, name_length, extra_length, comment_length;
        uint16_t local_name_length, local_extra_length;
        uint32_t compressed_size, uncompressed_size, local_offset;
        uint64_t central_record_size, local_data_offset, data_end;
        uint64_t descriptor_offset;
        struct zapk_entry_ref ref;

        if ((uint64_t)cd_pos+46ULL>cd_end)
            return ZAPK_TRUNCATED;
        central=archive+cd_pos;
        if (rd32(central)!=0x02014b50U)
            return ZAPK_BAD_ZIP;
        flags=rd16(central+8U);
        method=rd16(central+10U);
        compressed_size=rd32(central+20U);
        uncompressed_size=rd32(central+24U);
        name_length=rd16(central+28U);
        extra_length=rd16(central+30U);
        comment_length=rd16(central+32U);
        local_offset=rd32(central+42U);
        central_record_size=46ULL+name_length+extra_length+comment_length;
        if ((uint64_t)cd_pos+central_record_size>cd_end)
            return ZAPK_TRUNCATED;
        if (rd16(central+34U)!=0U)
            return ZAPK_UNSUPPORTED; /* entry begins on another disk */
        if (compressed_size==0xffffffffU || uncompressed_size==0xffffffffU ||
            local_offset==0xffffffffU)
            return ZAPK_UNSUPPORTED; /* ZIP64 per-entry fields */
        if (flags & ((1U<<0)|(1U<<6)|(1U<<13)))
            return ZAPK_UNSUPPORTED; /* encrypted archive/entry */
        if (method!=ZAPK_METHOD_STORE && method!=ZAPK_METHOD_DEFLATE)
            return ZAPK_UNSUPPORTED;
        name=central+46U;
        if (!safe_archive_path(name,name_length))
            return ZAPK_UNSAFE_PATH;
        if (local_offset>=cd_offset ||
            (uint64_t)local_offset+30ULL>cd_offset)
            return ZAPK_BAD_ZIP;
        local=archive+local_offset;
        if (rd32(local)!=0x04034b50U)
            return ZAPK_BAD_ZIP;
        if (rd16(local+6U)!=flags || rd16(local+8U)!=method)
            return ZAPK_BAD_ZIP;
        local_name_length=rd16(local+26U);
        local_extra_length=rd16(local+28U);
        if (local_name_length!=name_length ||
            (uint64_t)local_offset+30ULL+local_name_length+
                local_extra_length>cd_offset)
            return ZAPK_BAD_ZIP;
        {
            uint32_t name_index;
            for (name_index=0; name_index<name_length; ++name_index)
                if (local[30U+name_index]!=name[name_index])
                    return ZAPK_BAD_ZIP;
        }
        if (!(flags & (1U<<3)) &&
            (rd32(local+14U)!=rd32(central+16U) ||
             rd32(local+18U)!=compressed_size ||
             rd32(local+22U)!=uncompressed_size))
            return ZAPK_BAD_ZIP;
        local_data_offset=(uint64_t)local_offset+30ULL+local_name_length+
                          local_extra_length;
        data_end=local_data_offset+compressed_size;
        if (data_end>cd_offset)
            return ZAPK_BAD_ZIP;
        if (flags & (1U<<3)) {
            descriptor_offset=data_end;
            if (descriptor_offset+4ULL<=cd_offset &&
                rd32(archive+descriptor_offset)==0x08074b50U)
                descriptor_offset+=4ULL;
            if (descriptor_offset+12ULL>cd_offset)
                return ZAPK_TRUNCATED;
            if (rd32(archive+descriptor_offset)!=rd32(central+16U) ||
                rd32(archive+descriptor_offset+4ULL)!=compressed_size ||
                rd32(archive+descriptor_offset+8ULL)!=uncompressed_size)
                return ZAPK_BAD_ZIP;
        }

        ref.local_header_offset=local_offset;
        ref.data_offset=(uint32_t)local_data_offset;
        ref.compressed_size=compressed_size;
        ref.uncompressed_size=uncompressed_size;
        ref.compression_method=method;
        ref.general_flags=flags;
        if (result.total_uncompressed_bytes>UINT64_MAX-uncompressed_size)
            return ZAPK_BAD_ZIP;
        result.total_uncompressed_bytes+=uncompressed_size;

        if (name_length==19U && bytes_equal(name,"AndroidManifest.xml",19U)) {
            if (++result.manifest_count>1U)
                return ZAPK_BAD_ZIP;
            result.manifest=ref;
        } else if (is_dex_name(name,name_length)) {
            if (result.dex_count==0U)
                result.first_dex=ref;
            ++result.dex_count;
        }
        if (is_arm64_library(name,name_length))
            ++result.arm64_library_count;
        if (is_x86_64_library(name,name_length))
            ++result.x86_64_library_count;
        cd_pos+=(uint32_t)central_record_size;
    }
    if ((uint64_t)cd_pos!=cd_end)
        return ZAPK_BAD_ZIP;
    *out_info=result;
    return ZAPK_OK;
}

const char *zapk_result_str(int result) {
    switch (result) {
    case ZAPK_OK: return "ok";
    case ZAPK_BADARG: return "bad argument";
    case ZAPK_TRUNCATED: return "truncated ZIP structure";
    case ZAPK_BAD_ZIP: return "inconsistent ZIP structure";
    case ZAPK_UNSUPPORTED: return "unsupported ZIP feature";
    case ZAPK_UNSAFE_PATH: return "unsafe ZIP entry path";
    default: return "unknown ZIP result";
    }
}
