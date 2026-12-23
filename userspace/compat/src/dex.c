#include <zeroos/compat/dex.h>

static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0]|((uint16_t)p[1]<<8));
}

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|
           ((uint32_t)p[3]<<24);
}

static int table_range(uint32_t count, uint32_t offset, uint32_t width,
                       uint32_t file_size) {
    uint64_t bytes=(uint64_t)count*width;
    if (count==0)
        return offset==0;
    return offset>=ZDEX_HEADER_SIZE && (offset&3U)==0 &&
           (uint64_t)offset+bytes<=file_size;
}

int zdex_inspect(const uint8_t *dex, uint32_t buffer_size,
                 struct zdex_info *out_info) {
    static const uint8_t prefix[4]={'d','e','x','\n'};
    struct zdex_info result;
    uint32_t encoded_size, header_size, endian, map_off;
    uint32_t data_size, data_off, map_count;
    uint32_t counts[6], offsets[6];
    static const uint8_t widths[6]={4,4,12,8,8,32};
    uint32_t version;

    if (!dex)
        return ZDEX_BADARG;
    if (buffer_size<ZDEX_HEADER_SIZE)
        return ZDEX_TRUNCATED;
    if (dex[0]!=prefix[0] || dex[1]!=prefix[1] || dex[2]!=prefix[2] ||
        dex[3]!=prefix[3] || dex[7]!=0)
        return ZDEX_BAD_MAGIC;
    version=(uint32_t)(dex[4]-'0')*100U+
            (uint32_t)(dex[5]-'0')*10U+(uint32_t)(dex[6]-'0');
    if (dex[4]<'0'||dex[4]>'9'||dex[5]<'0'||dex[5]>'9'||
        dex[6]<'0'||dex[6]>'9'||
        (version!=35U && (version<37U || version>41U)))
        return ZDEX_UNSUPPORTED;

    encoded_size=rd32(dex+32U);
    header_size=rd32(dex+36U);
    endian=rd32(dex+40U);
    map_off=rd32(dex+52U);
    data_size=rd32(dex+104U);
    data_off=rd32(dex+108U);
    if (encoded_size!=buffer_size || header_size!=ZDEX_HEADER_SIZE ||
        endian!=0x12345678U || data_off<ZDEX_HEADER_SIZE ||
        (data_off&3U)!=0 || (uint64_t)data_off+data_size>buffer_size ||
        data_off+data_size!=buffer_size || data_size<4U ||
        map_off<data_off || (map_off&3U)!=0 || map_off>=buffer_size)
        return ZDEX_BAD_LAYOUT;

    counts[0]=rd32(dex+56U); offsets[0]=rd32(dex+60U);
    counts[1]=rd32(dex+64U); offsets[1]=rd32(dex+68U);
    counts[2]=rd32(dex+72U); offsets[2]=rd32(dex+76U);
    counts[3]=rd32(dex+80U); offsets[3]=rd32(dex+84U);
    counts[4]=rd32(dex+88U); offsets[4]=rd32(dex+92U);
    counts[5]=rd32(dex+96U); offsets[5]=rd32(dex+100U);
    for (uint32_t i=0; i<6U; ++i)
        if (!table_range(counts[i],offsets[i],widths[i],buffer_size))
            return ZDEX_BAD_LAYOUT;

    map_count=rd32(dex+map_off);
    if (map_count==0 || map_count>65536U ||
        (uint64_t)map_off+4ULL+(uint64_t)map_count*12ULL>buffer_size)
        return ZDEX_BAD_LAYOUT;
    {
        uint32_t prior_offset=0;
        uint32_t have_prior=0;
        for (uint32_t i=0; i<map_count; ++i) {
            const uint8_t *item=dex+map_off+4U+(uint64_t)i*12U;
            uint16_t type=rd16(item);
            uint16_t unused=rd16(item+2U);
            uint32_t size=rd32(item+4U);
            uint32_t offset=rd32(item+8U);
            if (unused!=0 || size==0 || offset>=buffer_size ||
                (have_prior && offset<prior_offset))
                return ZDEX_BAD_LAYOUT;
            /* The header map item is unique and must describe the DEX header. */
            if (type==0U && (size!=1U || offset!=0U))
                return ZDEX_BAD_LAYOUT;
            prior_offset=offset;
            have_prior=1;
        }
    }

    result.version=version;
    result.file_size=encoded_size;
    result.map_item_count=map_count;
    result.string_ids_count=counts[0];
    result.type_ids_count=counts[1];
    result.proto_ids_count=counts[2];
    result.field_ids_count=counts[3];
    result.method_ids_count=counts[4];
    result.class_defs_count=counts[5];
    result.data_size=data_size;
    result.data_offset=data_off;
    if (out_info)
        *out_info=result;
    return ZDEX_OK;
}

const char *zdex_result_str(int result) {
    switch (result) {
    case ZDEX_OK: return "ok";
    case ZDEX_BADARG: return "bad argument";
    case ZDEX_TRUNCATED: return "truncated DEX";
    case ZDEX_BAD_MAGIC: return "bad DEX magic";
    case ZDEX_BAD_LAYOUT: return "invalid DEX layout";
    case ZDEX_UNSUPPORTED: return "unsupported DEX version";
    default: return "unknown";
    }
}
