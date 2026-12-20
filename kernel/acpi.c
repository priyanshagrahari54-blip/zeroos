#include "acpi.h"

#define MULTIBOOT_TAG_TYPE_END 0U
#define MULTIBOOT_TAG_TYPE_ACPI_OLD 14U
#define MULTIBOOT_TAG_TYPE_ACPI_NEW 15U

#define BOOT_IDENTITY_LIMIT (4ULL << 30)
#define BOOT_INFO_MAX (16ULL * 1024ULL * 1024ULL)
#define ACPI_HEADER_SIZE 36U
#define ACPI_RSDP_V1_SIZE 20U
#define ACPI_RSDP_V2_MIN_SIZE 36U
#define ACPI_TABLE_MAX (1ULL * 1024ULL * 1024ULL)

struct multiboot_tag {
    uint32_t type;
    uint32_t size;
} __attribute__((packed));

struct acpi_sdt_header {
    char signature[4];
    uint32_t length;
    uint8_t revision;
    uint8_t checksum;
    char oem_id[6];
    char oem_table_id[8];
    uint32_t oem_revision;
    uint32_t creator_id;
    uint32_t creator_revision;
} __attribute__((packed));

struct acpi_rsdp_v1 {
    char signature[8];
    uint8_t checksum;
    char oem_id[6];
    uint8_t revision;
    uint32_t rsdt_address;
} __attribute__((packed));

struct acpi_rsdp_v2 {
    struct acpi_rsdp_v1 v1;
    uint32_t length;
    uint64_t xsdt_address;
    uint8_t extended_checksum;
    uint8_t reserved[3];
} __attribute__((packed));

static struct acpi_info state;

static int physical_range_valid(uint64_t address, uint64_t length) {
    return length!=0 && address<BOOT_IDENTITY_LIMIT &&
           length<=BOOT_IDENTITY_LIMIT-address;
}

static int signature_is(const char *actual, const char *expected) {
    for (uint32_t i=0; i<4; ++i)
        if (actual[i]!=expected[i])
            return 0;
    return 1;
}

static int checksum_valid(const void *address, uint64_t length) {
    const uint8_t *bytes=(const uint8_t *)address;
    uint8_t sum=0;
    for (uint64_t i=0; i<length; ++i)
        sum=(uint8_t)(sum+bytes[i]);
    return sum==0;
}

static int rsdp_valid(const uint8_t *candidate, uint32_t available,
                      uint32_t *length_out) {
    const struct acpi_rsdp_v1 *v1=(const struct acpi_rsdp_v1 *)candidate;
    uint32_t length=ACPI_RSDP_V1_SIZE;

    if (available<ACPI_RSDP_V1_SIZE ||
        v1->signature[0]!='R' || v1->signature[1]!='S' ||
        v1->signature[2]!='D' || v1->signature[3]!=' ' ||
        v1->signature[4]!='P' || v1->signature[5]!='T' ||
        v1->signature[6]!='R' || v1->signature[7]!=' ' ||
        !checksum_valid(candidate,ACPI_RSDP_V1_SIZE))
        return 0;

    if (v1->revision>=2) {
        if (available<ACPI_RSDP_V2_MIN_SIZE)
            return 0;
        const struct acpi_rsdp_v2 *v2=(const struct acpi_rsdp_v2 *)candidate;
        length=v2->length;
        if (length<ACPI_RSDP_V2_MIN_SIZE || length>ACPI_TABLE_MAX ||
            length>available || !checksum_valid(candidate,length))
            return 0;
    }

    *length_out=length;
    return 1;
}

static int table_valid(uint64_t physical, const char *signature,
                       const struct acpi_sdt_header **header_out) {
    if (!physical_range_valid(physical,ACPI_HEADER_SIZE))
        return 0;

    const struct acpi_sdt_header *header=
        (const struct acpi_sdt_header *)(uint64_t)physical;
    if (header->length<ACPI_HEADER_SIZE ||
        header->length>ACPI_TABLE_MAX ||
        !physical_range_valid(physical,header->length) ||
        !checksum_valid(header,header->length) ||
        (signature && !signature_is(header->signature,signature)))
        return 0;

    if (header_out)
        *header_out=header;
    return 1;
}

/* Result of one RSDT/XSDT walk: the MADT and (optionally) the FADT. */
struct acpi_root_scan {
    uint64_t madt_physical;
    uint64_t fadt_physical;
    uint32_t fadt_length;
};

static int find_tables(uint64_t root_physical, uint8_t xsdt,
                       struct acpi_root_scan *out) {
    const struct acpi_sdt_header *root;
    if (!table_valid(root_physical,xsdt ? "XSDT" : "RSDT",&root))
        return 0;

    uint64_t entry_bytes=xsdt ? 8ULL : 4ULL;
    uint64_t payload=root->length-ACPI_HEADER_SIZE;
    if (payload%entry_bytes!=0)
        return 0;

    const uint8_t *entries=(const uint8_t *)root+ACPI_HEADER_SIZE;
    uint64_t count=payload/entry_bytes;
    for (uint64_t i=0; i<count; ++i) {
        uint64_t table_physical;
        if (xsdt)
            table_physical=*(const uint64_t *)(entries+i*8ULL);
        else
            table_physical=*(const uint32_t *)(entries+i*4ULL);

        const struct acpi_sdt_header *header;
        if (!table_valid(table_physical,0,&header)) {
            /* A malformed entry before the MADT is a broken root table and
             * fails the scan exactly as before. Once the MADT is found, an
             * unrelated bad entry (no valid FADT) is skipped: the FADT is
             * optional for boot and only powers ACPI shutdown. */
            if (out->madt_physical!=0)
                continue;
            return 0;
        }
        if (signature_is(header->signature,"APIC")) {
            out->madt_physical=table_physical;
        } else if (signature_is(header->signature,"FACP")) {
            out->fadt_physical=table_physical;
            out->fadt_length=header->length;
        }
    }
    return out->madt_physical!=0;
}

static int append_processor(uint32_t processor_uid, uint32_t apic_id,
                            uint32_t flags) {
    if (!(flags&1U))
        return 1;

    for (uint32_t i=0; i<state.processor_count; ++i) {
        struct acpi_processor *existing=&state.processors[i];
        if (existing->apic_id!=apic_id)
            continue;
        if (existing->processor_uid!=processor_uid)
            return 0;
        existing->flags|=flags;
        return 1;
    }

    if (state.processor_count>=ZEROOS_ACPI_MAX_PROCESSORS)
        return 0;
    state.processors[state.processor_count++]=(struct acpi_processor){
        .processor_uid=processor_uid,
        .apic_id=apic_id,
        .flags=flags
    };
    return 1;
}

static int parse_madt(uint64_t physical) {
    const struct acpi_sdt_header *header;
    if (!table_valid(physical,"APIC",&header) ||
        header->length<ACPI_HEADER_SIZE+8U)
        return 0;

    const uint8_t *bytes=(const uint8_t *)(uint64_t)physical;
    uint32_t lapic_address=*(const uint32_t *)(bytes+ACPI_HEADER_SIZE);
    state.local_apic_address=lapic_address;
    state.local_apic_flags=*(const uint32_t *)(bytes+ACPI_HEADER_SIZE+4U);

    uint64_t cursor=ACPI_HEADER_SIZE+8U;
    while (cursor<header->length) {
        if (header->length-cursor<2U)
            return 0;
        uint8_t type=bytes[cursor];
        uint8_t length=bytes[cursor+1U];
        if (length<2U || length>header->length-cursor)
            return 0;

        switch (type) {
        case 0: { /* Processor Local APIC. */
            if (length<8U)
                return 0;
            uint32_t flags=*(const uint32_t *)(bytes+cursor+4U);
            if (!append_processor(bytes[cursor+2U],bytes[cursor+3U],flags))
                return 0;
            break;
        }
        case 9: { /* Processor Local x2APIC. */
            if (length<16U)
                return 0;
            uint32_t apic_id=*(const uint32_t *)(bytes+cursor+4U);
            uint32_t flags=*(const uint32_t *)(bytes+cursor+8U);
            uint32_t processor_uid=*(const uint32_t *)(bytes+cursor+12U);
            if (!append_processor(processor_uid,apic_id,flags))
                return 0;
            break;
        }
        case 1: /* IOAPIC. */
            if (length<12U || state.ioapic_count>=ZEROOS_ACPI_MAX_IOAPICS)
                return 0;
            state.ioapics[state.ioapic_count].id=bytes[cursor+2U];
            state.ioapics[state.ioapic_count].address=
                *(const uint32_t *)(bytes+cursor+4U);
            state.ioapics[state.ioapic_count].gsi_base=
                *(const uint32_t *)(bytes+cursor+8U);
            if (state.ioapic_count==0)
                state.first_ioapic_address=state.ioapics[0].address;
            ++state.ioapic_count;
            break;
        case 2: /* Interrupt source override. */
            if (length<10U ||
                state.interrupt_override_count>=ZEROOS_ACPI_MAX_OVERRIDES)
                return 0;
            state.overrides[state.interrupt_override_count].bus=bytes[cursor+2U];
            state.overrides[state.interrupt_override_count].source=bytes[cursor+3U];
            state.overrides[state.interrupt_override_count].gsi=
                *(const uint32_t *)(bytes+cursor+4U);
            state.overrides[state.interrupt_override_count].flags=
                *(const uint16_t *)(bytes+cursor+8U);
            ++state.interrupt_override_count;
            break;
        case 5: /* Local APIC address override. */
            if (length<12U)
                return 0;
            state.local_apic_address=*(const uint64_t *)(bytes+cursor+4U);
            break;
        default:
            /* NMI and newer MADT records are skipped by length. */
            break;
        }
        cursor+=length;
    }

    return state.processor_count!=0 && state.local_apic_address!=0;
}

static const uint8_t *find_rsdp(uint64_t multiboot_info,
                                uint32_t total_size,
                                uint32_t *available_out) {
    const uint8_t *cursor=(const uint8_t *)(uint64_t)multiboot_info+8U;
    const uint8_t *end=(const uint8_t *)(uint64_t)multiboot_info+total_size;
    const uint8_t *old_candidate=0;
    uint32_t old_available=0;

    while (cursor+sizeof(struct multiboot_tag)<=end) {
        const struct multiboot_tag *tag=(const struct multiboot_tag *)cursor;
        if (tag->size<sizeof(*tag) || cursor+tag->size>end)
            return 0;
        if (tag->type==MULTIBOOT_TAG_TYPE_ACPI_NEW &&
            tag->size>sizeof(*tag)) {
            uint32_t available=tag->size-sizeof(*tag);
            uint32_t rsdp_length;
            if (rsdp_valid(cursor+sizeof(*tag),available,&rsdp_length)) {
                *available_out=available;
                return cursor+sizeof(*tag);
            }
        }
        if (tag->type==MULTIBOOT_TAG_TYPE_ACPI_OLD &&
            tag->size>sizeof(*tag) && !old_candidate) {
            uint32_t available=tag->size-sizeof(*tag);
            uint32_t rsdp_length;
            if (rsdp_valid(cursor+sizeof(*tag),available,&rsdp_length)) {
                old_candidate=cursor+sizeof(*tag);
                old_available=available;
            }
        }
        if (tag->type==MULTIBOOT_TAG_TYPE_END)
            break;
        uint64_t advance=((uint64_t)tag->size+7ULL)&~7ULL;
        if (advance==0 || cursor+advance<cursor || cursor+advance>end)
            return 0;
        cursor+=advance;
    }

    if (old_candidate) {
        *available_out=old_available;
        return old_candidate;
    }
    return 0;
}

int acpi_discover(uint64_t multiboot_info) {
    state=(struct acpi_info){0};
    state.initialized=1;

    if (multiboot_info==0 || !physical_range_valid(multiboot_info,8U)) {
        state.error=ZEROOS_ACPI_ERROR_NO_HANDOFF;
        return 0;
    }

    uint32_t total_size=*(const uint32_t *)(uint64_t)multiboot_info;
    if (total_size<16U || total_size>BOOT_INFO_MAX ||
        !physical_range_valid(multiboot_info,total_size)) {
        state.error=ZEROOS_ACPI_ERROR_BAD_MULTIBOOT;
        return 0;
    }

    uint32_t rsdp_available=0;
    const uint8_t *rsdp=find_rsdp(multiboot_info,total_size,&rsdp_available);
    if (!rsdp) {
        state.error=ZEROOS_ACPI_ERROR_NO_RSDP;
        return 0;
    }

    uint32_t rsdp_length=0;
    if (!rsdp_valid(rsdp,rsdp_available,&rsdp_length)) {
        state.error=ZEROOS_ACPI_ERROR_BAD_RSDP;
        return 0;
    }

    const struct acpi_rsdp_v1 *v1=(const struct acpi_rsdp_v1 *)rsdp;
    state.rsdp_physical=(uint64_t)rsdp;
    state.rsdp_revision=v1->revision;

    uint8_t xsdt=0;
    uint64_t root_physical=v1->rsdt_address;
    if (v1->revision>=2) {
        const struct acpi_rsdp_v2 *v2=(const struct acpi_rsdp_v2 *)rsdp;
        if (v2->xsdt_address!=0) {
            xsdt=1;
            root_physical=v2->xsdt_address;
        }
    }

    struct acpi_root_scan scan={0};
    if (!find_tables(root_physical,xsdt,&scan)) {
        state.error=ZEROOS_ACPI_ERROR_BAD_ROOT;
        return 0;
    }
    state.madt_physical=scan.madt_physical;
    state.fadt_physical=scan.fadt_physical;
    state.fadt_length=scan.fadt_length;
    if (!parse_madt(scan.madt_physical)) {
        state.error=ZEROOS_ACPI_ERROR_BAD_MADT;
        return 0;
    }

    state.valid=1;
    state.error=ZEROOS_ACPI_ERROR_NONE;
    return 0;
}

const struct acpi_info *acpi_info(void) {
    return &state;
}
