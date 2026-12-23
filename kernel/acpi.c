#include "acpi.h"

#define MULTIBOOT_TAG_TYPE_END 0U
#define MULTIBOOT_TAG_TYPE_ACPI_OLD 14U
#define MULTIBOOT_TAG_TYPE_ACPI_NEW 15U

#define BOOT_IDENTITY_LIMIT (1ULL << 30)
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

static int parse_aml_int_byte(const uint8_t *b, uint64_t len, uint64_t *pos,
                              uint16_t *out) {
    if (*pos >= len)
        return 0;
    uint8_t op = b[*pos];
    if (op == 0x00U) { /* ZeroOp */
        *out = 0U;
        (*pos)++;
        return 1;
    }
    if (op == 0x01U) { /* OneOp */
        *out = 1U;
        (*pos)++;
        return 1;
    }
    if (op == 0x0AU && len - *pos >= 2U) { /* BytePrefix */
        *out = (uint16_t)b[*pos + 1U];
        *pos += 2U;
        return 1;
    }
    return 0;
}

static void parse_dsdt_s5(uint64_t dsdt_physical) {
    const struct acpi_sdt_header *header;
    if (!table_valid(dsdt_physical, "DSDT", &header) ||
        header->length <= ACPI_HEADER_SIZE + 8U)
        return;
    const uint8_t *b = (const uint8_t *)(uint64_t)dsdt_physical;
    uint64_t len = header->length;
    /* Scan bounded AML payload for `_S5_` NameObject PackageOp pattern. */
    for (uint64_t i = ACPI_HEADER_SIZE; i + 8U < len; ++i) {
        if (b[i] == '_' && b[i + 1U] == 'S' &&
            b[i + 2U] == '5' && b[i + 3U] == '_' &&
            b[i + 4U] == 0x12U) {
            uint64_t pos = i + 5U;
            if (pos >= len)
                return;
            uint8_t lead = b[pos++];
            uint64_t extra = (uint64_t)(lead >> 6);
            if (extra > 3U || extra > len - pos)
                continue;
            pos += extra;
            if (pos >= len || b[pos++] < 2U) /* NumElements >= 2 */
                continue;
            uint16_t typ_a = 0U, typ_b = 0U;
            if (parse_aml_int_byte(b, len, &pos, &typ_a) &&
                parse_aml_int_byte(b, len, &pos, &typ_b)) {
                state.fadt.s5_typa = typ_a;
                state.fadt.s5_typb = typ_b;
                state.fadt.s5_valid = 1U;
                return;
            }
        }
    }
}

static void parse_fadt(uint64_t physical) {
    const struct acpi_sdt_header *header;
    if (!table_valid(physical,"FACP",&header) || header->length<116U)
        return;
    const uint8_t *b=(const uint8_t *)(uint64_t)physical;
    state.fadt.dsdt_physical=*(const uint32_t *)(b+40U);
    state.fadt.sci_interrupt=*(const uint16_t *)(b+46U);
    state.fadt.pm1a_cnt_blk=*(const uint32_t *)(b+64U);
    state.fadt.pm1b_cnt_blk=*(const uint32_t *)(b+68U);
    state.fadt.pm_tmr_blk=*(const uint32_t *)(b+76U);
    state.fadt.flags=*(const uint32_t *)(b+112U);
    if (header->length>=148U) {
        uint64_t x_dsdt=*(const uint64_t *)(b+140U);
        if (x_dsdt!=0ULL)
            state.fadt.dsdt_physical=x_dsdt;
    }
    if (header->length>=129U) {
        /* ACPI Generic Address Structure (RESET_REG) starts at offset 116. */
        state.fadt.reset_space_id=b[116U];
        state.fadt.reset_address=*(const uint64_t *)(b+120U);
        state.fadt.reset_value=b[128U];
    }
    state.fadt.valid=1U;
    if (state.fadt.dsdt_physical!=0ULL)
        parse_dsdt_s5(state.fadt.dsdt_physical);
}

static void parse_mcfg(uint64_t physical) {
    const struct acpi_sdt_header *header;
    if (!table_valid(physical,"MCFG",&header) ||
        header->length<ACPI_HEADER_SIZE+8U)
        return;
    const uint8_t *b=(const uint8_t *)(uint64_t)physical;
    uint64_t cursor=ACPI_HEADER_SIZE+8U;
    while (header->length-cursor>=16U &&
           state.mcfg_count<ZEROOS_ACPI_MAX_MCFG) {
        struct acpi_mcfg_entry *e=&state.mcfg[state.mcfg_count++];
        e->base_address=*(const uint64_t *)(b+cursor);
        e->segment_group=*(const uint16_t *)(b+cursor+8U);
        e->start_bus=b[cursor+10U];
        e->end_bus=b[cursor+11U];
        cursor+=16U;
    }
}

static void parse_hpet(uint64_t physical) {
    const struct acpi_sdt_header *header;
    if (!table_valid(physical,"HPET",&header) || header->length<56U)
        return;
    const uint8_t *b=(const uint8_t *)(uint64_t)physical;
    uint32_t event_timer_block=*(const uint32_t *)(b+36U);
    state.hpet.comparator_count=(uint8_t)(((event_timer_block>>8)&0x1fU)+1U);
    state.hpet.counter_64bit=(uint8_t)((event_timer_block>>13)&1U);
    state.hpet.space_id=b[40U];
    state.hpet.base_address=*(const uint64_t *)(b+44U);
    state.hpet.min_tick=*(const uint16_t *)(b+53U);
    state.hpet.valid=1U;
}

static int scan_root_tables(uint64_t root_physical, uint8_t xsdt,
                            uint64_t *madt_out) {
    const struct acpi_sdt_header *root;
    if (!table_valid(root_physical,xsdt ? "XSDT" : "RSDT",&root))
        return 0;

    uint64_t entry_bytes=xsdt ? 8ULL : 4ULL;
    uint64_t payload=root->length-ACPI_HEADER_SIZE;
    if (payload%entry_bytes!=0)
        return 0;

    const uint8_t *entries=(const uint8_t *)root+ACPI_HEADER_SIZE;
    uint64_t count=payload/entry_bytes;
    int found_madt=0;
    for (uint64_t i=0; i<count; ++i) {
        uint64_t table_physical;
        if (xsdt)
            table_physical=*(const uint64_t *)(entries+i*8ULL);
        else
            table_physical=*(const uint32_t *)(entries+i*4ULL);

        const struct acpi_sdt_header *header;
        if (!table_valid(table_physical,0,&header))
            return 0;
        if (signature_is(header->signature,"APIC") && !found_madt) {
            *madt_out=table_physical;
            found_madt=1;
        } else if (signature_is(header->signature,"FACP")) {
            parse_fadt(table_physical);
        } else if (signature_is(header->signature,"MCFG")) {
            parse_mcfg(table_physical);
        } else if (signature_is(header->signature,"HPET")) {
            parse_hpet(table_physical);
        }
    }
    return found_madt;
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
        case 0: /* Processor Local APIC. */
            if (length<8U || state.processor_count>=ZEROOS_ACPI_MAX_PROCESSORS)
                return 0;
            if (*(const uint32_t *)(bytes+cursor+4U)&1U) {
                state.processors[state.processor_count].processor_uid=bytes[cursor+2U];
                state.processors[state.processor_count].apic_id=bytes[cursor+3U];
                state.processors[state.processor_count].flags=
                    *(const uint32_t *)(bytes+cursor+4U);
                ++state.processor_count;
            }
            break;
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

    uint64_t madt_physical=0;
    if (!scan_root_tables(root_physical,xsdt,&madt_physical)) {
        state.error=ZEROOS_ACPI_ERROR_BAD_ROOT;
        return 0;
    }
    state.madt_physical=madt_physical;
    if (!parse_madt(madt_physical)) {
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

static inline void acpi_outw(uint16_t port, uint16_t value) {
    __asm__ volatile ("outw %0, %1" : : "a"(value), "Nd"(port));
}

static inline void acpi_outb(uint16_t port, uint8_t value) {
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

int acpi_power_off_s5(uint16_t slp_typa, uint16_t slp_typb) {
    if (!state.fadt.valid || state.fadt.pm1a_cnt_blk == 0U ||
        state.fadt.pm1a_cnt_blk > 0xFFFFU)
        return -1;
    uint16_t cmd_a = (uint16_t)(((slp_typa & 0x7U) << 10) | (1U << 13));
    acpi_outw((uint16_t)state.fadt.pm1a_cnt_blk, cmd_a);
    if (state.fadt.pm1b_cnt_blk != 0U && state.fadt.pm1b_cnt_blk <= 0xFFFFU) {
        uint16_t cmd_b = (uint16_t)(((slp_typb & 0x7U) << 10) | (1U << 13));
        acpi_outw((uint16_t)state.fadt.pm1b_cnt_blk, cmd_b);
    }
    return 0;
}

int acpi_shutdown_s5(void) {
    if (!state.fadt.valid || !state.fadt.s5_valid)
        return -1;
    return acpi_power_off_s5(state.fadt.s5_typa, state.fadt.s5_typb);
}

void acpi_reset_system(void) {
    if (state.fadt.valid && state.fadt.reset_address != 0ULL) {
        if (state.fadt.reset_space_id == 1U &&
            state.fadt.reset_address <= 0xFFFFULL) {
            acpi_outb((uint16_t)state.fadt.reset_address, state.fadt.reset_value);
        } else if (state.fadt.reset_space_id == 0U &&
                   physical_range_valid(state.fadt.reset_address, 1U)) {
            *(volatile uint8_t *)(uint64_t)state.fadt.reset_address =
                state.fadt.reset_value;
        }
    }
    /* Safe fallback: legacy i8042 keyboard-controller CPU reset pulse. */
    acpi_outb(0x64U, 0xFEU);
    for (;;)
        __asm__ volatile ("cli; hlt");
}
