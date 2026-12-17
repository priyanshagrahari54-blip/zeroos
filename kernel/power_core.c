#include "power_core.h"
#include "kstring.h"

/*
 * ACPI power core implementation. See power_core.h for the contract.
 *
 * ACPI table fields and AML operands are little-endian; accesses go through
 * explicit byte assembly so the code is alignment- and endianness-clean.
 * All offsets below were cross-checked against ACPI 6.1 struct
 * acpi_table_fadt (Linux include/acpi/actbl.h).
 */

/* FADT offsets (ACPI 6.1). */
#define FADT_DSDT 0x28U
#define FADT_PREFERRED_PROFILE 0x2DU
#define FADT_PM1A_CONTROL 0x40U
#define FADT_PM1B_CONTROL 0x44U
#define FADT_PM1_CONTROL_LENGTH 0x59U
#define FADT_FLAGS 0x70U
#define FADT_RESET_REGISTER 0x74U
#define FADT_RESET_VALUE 0x80U
#define FADT_XDSDT 0x8CU
#define FADT_XPM1A_CONTROL 0xACU
#define FADT_XPM1B_CONTROL 0xB8U

static uint16_t pc_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t pc_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t pc_le64(const uint8_t *p) {
    return (uint64_t)pc_le32(p) | ((uint64_t)pc_le32(p + 4) << 32);
}

static int pc_sig(const uint8_t *p, const char *s) {
    for (uint32_t i = 0; i < 4; ++i)
        if (p[i] != (uint8_t)s[i])
            return 0;
    return 1;
}

static uint8_t pc_checksum(const uint8_t *p, uint64_t length) {
    uint8_t sum = 0;
    for (uint64_t i = 0; i < length; ++i)
        sum = (uint8_t)(sum + p[i]);
    return sum;
}

/*
 * A FADT Generic Address Structure is usable for a port-I/O register only
 * when it describes the system I/O space within the 16-bit port range, has a
 * byte width of 1/2/4 and no bit offset. ACPI 6.1 section 5.2.3.1: for a
 * "register" GAS (bit_offset 0, bit_width a power of two of at least 8) the
 * bit_width field is authoritative and access_width is ignored.
 */
static int pc_gas_io_usable(const uint8_t *gas, uint64_t *address_out,
                            uint8_t *width_out) {
    uint8_t space = gas[0];
    uint8_t bit_width = gas[1];
    uint8_t bit_offset = gas[2];
    uint64_t address = pc_le64(gas + 4);
    uint8_t bytes;

    if (space != ZEROOS_POWER_SPACE_IO)
        return 0;
    if (address == 0 || address > 0xFFFFULL)
        return 0;
    if (bit_offset != 0)
        return 0;
    if (bit_width != 8 && bit_width != 16 && bit_width != 32)
        return 0;
    bytes = (uint8_t)(bit_width / 8U);
    *address_out = address;
    *width_out = bytes;
    return 1;
}

int zeroos_power_parse_fadt(const uint8_t *table, uint64_t available,
                            struct zeroos_power_fadt *out) {
    uint32_t length;
    uint64_t pm1a = 0, pm1b = 0;
    uint8_t width_a = 0, width_b = 0;
    uint32_t legacy_a, legacy_b;
    uint8_t declared_length;

    if (!out)
        return -1;
    memset(out, 0, sizeof(*out));
    if (!table || available < ZEROOS_POWER_ACPI_HEADER_SIZE)
        return -1;
    if (!pc_sig(table, "FACP"))
        return -1;
    length = pc_le32(table + 4);
    if (length < ZEROOS_POWER_FADT_MIN_LENGTH || length > available)
        return -1;
    if (pc_checksum(table, length) != 0)
        return -1;

    out->revision = table[8];
    out->preferred_profile = table[FADT_PREFERRED_PROFILE];
    out->dsdt_physical = pc_le32(table + FADT_DSDT);
    if (length >= FADT_XDSDT + 8U) {
        uint64_t xdsdt = pc_le64(table + FADT_XDSDT);
        if (xdsdt != 0)
            out->dsdt_physical = xdsdt;
    }
    if (length >= FADT_FLAGS + 4U) {
        out->flags = pc_le32(table + FADT_FLAGS);
        out->flags_valid = 1;
        out->hw_reduced = (out->flags & ZEROOS_POWER_ACPI_HW_REDUCED) != 0;
    }

    /*
     * PM1 control blocks: a valid 64-bit GAS supersedes the 32-bit legacy
     * field (ACPI 6.1 5.2.9); the legacy field is the fallback. The block
     * length byte is authoritative for the register width (2 or 4).
     */
    declared_length = table[FADT_PM1_CONTROL_LENGTH];
    if (declared_length == 0)
        declared_length = 2;
    if (length >= FADT_XPM1B_CONTROL + 12U) {
        (void)pc_gas_io_usable(table + FADT_XPM1A_CONTROL, &pm1a, &width_a);
        (void)pc_gas_io_usable(table + FADT_XPM1B_CONTROL, &pm1b, &width_b);
    }
    legacy_a = pc_le32(table + FADT_PM1A_CONTROL);
    legacy_b = pc_le32(table + FADT_PM1B_CONTROL);
    if (pm1a == 0 && legacy_a != 0 && legacy_a <= 0xFFFFU) {
        pm1a = legacy_a;
        width_a = 2;
    }
    if (pm1b == 0 && legacy_b != 0 && legacy_b <= 0xFFFFU) {
        pm1b = legacy_b;
        width_b = 2;
    }
    if (pm1a == 0 || pm1a > 0xFFFFU)
        return -1;
    if (pm1b > 0xFFFFU)
        pm1b = 0;
    if (declared_length != 2 && declared_length != 4)
        return -1;
    /* SLP_TYP/SLP_EN live in the low 16 bits of PM1_CNT and ACPICA always
     * accesses the register with a 16-bit I/O operation (ACPI_PM1_REGISTER_
     * WIDTH in actypes.h), regardless of the declared block length. The
     * FADT's PM1_CNT_BLK length is only validated as 2 or 4 bytes above;
     * the plan always emits width 2 so the two never disagree. */
    (void)width_a;
    (void)width_b;
    out->pm1a_control = (uint16_t)pm1a;
    out->pm1b_control = (uint16_t)pm1b;
    out->pm1b_present = pm1b != 0;
    out->pm1_control_width = 2;

    if (length >= FADT_RESET_REGISTER + 12U) {
        uint64_t reset_address = 0;
        uint8_t reset_width = 0;
        if ((out->flags & ZEROOS_POWER_RESET_REG_SUP) &&
            pc_gas_io_usable(table + FADT_RESET_REGISTER, &reset_address,
                             &reset_width)) {
            out->reset_address = reset_address;
            out->reset_value = table[FADT_RESET_VALUE];
            out->reset_width = reset_width;
            out->reset_valid = 1;
        }
    }

    out->valid = 1;
    return 0;
}

/*
 * AML integer operand decoder (AML 6.1 section 20.2.3 Data Objects).
 * IntegerOpcode covers ZeroOp/OneOp and the Byte/Word/DWord/QWord prefixes.
 */
static int pc_aml_integer(const uint8_t *aml, uint64_t end, uint64_t *cursor,
                          uint64_t *value_out) {
    uint64_t at = *cursor;
    if (at >= end)
        return 0;
    switch (aml[at]) {
    case 0x00U: /* ZeroOp */
        *value_out = 0;
        *cursor = at + 1U;
        return 1;
    case 0x01U: /* OneOp */
        *value_out = 1;
        *cursor = at + 1U;
        return 1;
    case 0x0AU: /* BytePrefix */
        if (end - at < 2U)
            return 0;
        *value_out = aml[at + 1U];
        *cursor = at + 2U;
        return 1;
    case 0x0BU: /* WordPrefix */
        if (end - at < 3U)
            return 0;
        *value_out = pc_le16(aml + at + 1U);
        *cursor = at + 3U;
        return 1;
    case 0x0CU: /* DWordPrefix */
        if (end - at < 5U)
            return 0;
        *value_out = pc_le32(aml + at + 1U);
        *cursor = at + 5U;
        return 1;
    case 0x0EU: /* QWordPrefix */
        if (end - at < 9U)
            return 0;
        *value_out = pc_le64(aml + at + 1U);
        *cursor = at + 9U;
        return 1;
    default:
        return 0;
    }
}

/*
 * Decode an AML PkgLength (ACPI 6.1 20.2.4) at `at`, advancing `next_out` to
 * the first byte after the encoding. Returns 0 on truncation or overflow.
 */
static int pc_aml_pkg_length(const uint8_t *aml, uint64_t end, uint64_t at,
                             uint64_t *next_out, uint64_t *length_out) {
    uint8_t lead;
    uint32_t follow, length;

    if (at >= end)
        return 0;
    lead = aml[at];
    follow = lead >> 6;
    if (follow == 0 && at + 1U > end)
        return 0;
    if (follow > 0 && end - at < (uint64_t)follow + 1U)
        return 0;
    if (follow == 0) {
        length = lead & 0x3FU;
        *next_out = at + 1U;
    } else if (follow == 1) {
        length = ((uint32_t)(lead & 0x0FU) << 0) |
                 ((uint32_t)aml[at + 1U] << 4);
        *next_out = at + 2U;
    } else if (follow == 2) {
        length = ((uint32_t)(lead & 0x0FU)) |
                 ((uint32_t)aml[at + 1U] << 4) |
                 ((uint32_t)aml[at + 2U] << 12);
        *next_out = at + 3U;
    } else {
        length = ((uint32_t)(lead & 0x0FU)) |
                 ((uint32_t)aml[at + 1U] << 4) |
                 ((uint32_t)aml[at + 2U] << 12) |
                 ((uint32_t)aml[at + 3U] << 20);
        *next_out = at + 4U;
    }
    *length_out = length;
    return 1;
}

/*
 * Scan the DSDT AML stream for a `_S5` name declaration:
 *   0x08 NameOp, "_S5_" NameSeg, 0x12 PackageOp, PkgLength, NumElements, ...
 *
 * The NameSeg search is a conservative superset; each candidate is accepted
 * only when NameOp + PackageOp + PkgLength + NumElements all line up and the
 * package stays within the table. First valid object wins (ACPI scoping puts
 * the top-level \_S5 first; nested copies are ignored once resolved).
 */
int zeroos_power_resolve_s5(struct zeroos_power_fadt *fadt,
                            const uint8_t *dsdt, uint64_t length) {
    uint32_t table_length;
    uint64_t end;

    if (!fadt)
        return -1;
    fadt->s5_valid = 0;
    fadt->s5_typ_a = 0;
    fadt->s5_typ_b = 0;
    if (!dsdt || length < ZEROOS_POWER_ACPI_HEADER_SIZE)
        return -1;
    if (!pc_sig(dsdt, "DSDT"))
        return -1;
    table_length = pc_le32(dsdt + 4);
    if (table_length < ZEROOS_POWER_ACPI_HEADER_SIZE || table_length > length)
        return -1;
    if (pc_checksum(dsdt, table_length) != 0)
        return -1;
    end = table_length;

    for (uint64_t i = ZEROOS_POWER_ACPI_HEADER_SIZE; i + 4U <= end; ++i) {
        if (dsdt[i] != '_' || dsdt[i + 1] != 'S' || dsdt[i + 2] != '5' ||
            dsdt[i + 3] != '_')
            continue;
        /* Require NameOp immediately before and PackageOp immediately after
         * the NameSeg; this rejects ASCII lookalikes in strings and buffers. */
        if (i < ZEROOS_POWER_ACPI_HEADER_SIZE + 1U || dsdt[i - 1U] != 0x08U)
            continue;
        if (i + 4U >= end || dsdt[i + 4U] != 0x12U)
            continue;
        uint64_t pkg_start = i + 5U; /* after PackageOp */
        uint64_t body_start = 0, pkg_length = 0;
        if (!pc_aml_pkg_length(dsdt, end, pkg_start, &body_start, &pkg_length))
            continue;
        if (pkg_length < 2U)
            continue;
        uint64_t pkg_end = pkg_start + pkg_length;
        if (pkg_end > end || pkg_end <= body_start)
            continue;
        if (body_start >= pkg_end)
            continue;
        uint8_t num_elements = dsdt[body_start];
        if (num_elements == 0)
            continue;
        uint64_t cursor = body_start + 1U;
        uint64_t typ_a = 0, typ_b = 0;
        if (!pc_aml_integer(dsdt, pkg_end, &cursor, &typ_a))
            continue;
        if (num_elements >= 2U) {
            if (!pc_aml_integer(dsdt, pkg_end, &cursor, &typ_b))
                continue;
        } else {
            /* Single-integer form: byte 0 = PM1a SLP_TYP, byte 1 = PM1b. */
            typ_b = (typ_a >> 8) & 0xFFU;
            typ_a &= 0xFFU;
        }
        if (typ_a > ZEROOS_POWER_SLP_TYP_MAX || typ_b > ZEROOS_POWER_SLP_TYP_MAX)
            continue;
        fadt->s5_typ_a = (uint8_t)typ_a;
        fadt->s5_typ_b = (uint8_t)typ_b;
        fadt->s5_valid = 1;
        return 0;
    }
    return -1;
}

/*
 * Build the PM1 control plan. ACPICA splits the write into two phases so a
 * chipset can settle SLP_TYP before SLP_EN is asserted:
 *   phase 1: SLP_TYP only   (SLP_EN clear)
 *   phase 2: SLP_TYP | SLP_EN
 * PM1a precedes PM1b within each phase. The SLP_TYP field is bits 10..12 of
 * the 16-bit control word regardless of the block accounting width.
 */
static uint32_t pc_plan_pm1(uint16_t port_a, uint16_t port_b, uint8_t type_a,
                            uint8_t type_b, struct zeroos_power_write *out,
                            uint32_t capacity) {
    uint32_t count = 0;
    uint32_t field_a = (uint32_t)type_a << ZEROOS_POWER_SLP_TYP_SHIFT;
    uint32_t field_b = (uint32_t)type_b << ZEROOS_POWER_SLP_TYP_SHIFT;

    if (capacity < 1U)
        return 0;
    out[count++] = (struct zeroos_power_write){
        .port = port_a, .width = 2, .value = field_a
    };
    if (port_b != 0) {
        if (capacity < 2U)
            return 0;
        out[count++] = (struct zeroos_power_write){
            .port = port_b, .width = 2, .value = field_b
        };
    }
    if (capacity < count + 1U)
        return 0;
    out[count++] = (struct zeroos_power_write){
        .port = port_a, .width = 2, .value = field_a | ZEROOS_POWER_SLP_EN
    };
    if (port_b != 0) {
        if (capacity < count + 1U)
            return 0;
        out[count++] = (struct zeroos_power_write){
            .port = port_b, .width = 2, .value = field_b | ZEROOS_POWER_SLP_EN
        };
    }
    return count;
}

uint32_t zeroos_power_plan_s5(const struct zeroos_power_fadt *fadt,
                              struct zeroos_power_write *out, uint32_t capacity) {
    if (!fadt || !out || capacity == 0)
        return 0;
    if (!fadt->valid || !fadt->s5_valid || fadt->pm1a_control == 0)
        return 0;
    if (fadt->hw_reduced)
        return 0; /* hardware-reduced ACPI has no PM1 control block */
    if (fadt->s5_typ_a > ZEROOS_POWER_SLP_TYP_MAX ||
        fadt->s5_typ_b > ZEROOS_POWER_SLP_TYP_MAX)
        return 0;
    if (fadt->pm1b_present && fadt->pm1b_control == 0)
        return 0;
    return pc_plan_pm1(fadt->pm1a_control,
                       fadt->pm1b_present ? fadt->pm1b_control : 0,
                       fadt->s5_typ_a,
                       fadt->pm1b_present ? fadt->s5_typ_b : 0,
                       out, capacity);
}

uint32_t zeroos_power_plan_reset(const struct zeroos_power_fadt *fadt,
                                 struct zeroos_power_write *out,
                                 uint32_t capacity) {
    if (!out || capacity == 0)
        return 0;
    if (fadt && fadt->valid && fadt->reset_valid && fadt->reset_width != 0) {
        out[0] = (struct zeroos_power_write){
            .port = (uint16_t)fadt->reset_address,
            .width = fadt->reset_width,
            .value = fadt->reset_value
        };
        return 1;
    }
    /* Legacy fallback: pulse the 8042 reset line. Best-effort; a platform
     * with no 8042 simply ignores the write. */
    out[0] = (struct zeroos_power_write){
        .port = ZEROOS_POWER_PORT_8042_COMMAND, .width = 1,
        .value = ZEROOS_POWER_8042_RESET
    };
    return 1;
}

int zeroos_power_execute(const struct zeroos_power_write *plan, uint32_t count,
                         const struct zeroos_power_io *io) {
    if (!plan || !io || !io->write)
        return -1;
    for (uint32_t i = 0; i < count; ++i) {
        if (io->write(io->context, plan[i].port, plan[i].value,
                      plan[i].width) != 0)
            return -(int)(i + 1U);
    }
    return 0;
}

uint32_t zeroos_power_plan_split_s5(const struct zeroos_power_write *plan,
                                    uint32_t count) {
    if (!plan || count == 0)
        return 0;
    for (uint32_t i = 0; i < count; ++i)
        if ((plan[i].value & ZEROOS_POWER_SLP_EN) != 0)
            return i == 0 ? 0 : i;
    /* No SLP_EN anywhere: the whole plan is safe to issue before any marker,
     * but that is not a valid S5 plan. Treat it as unsplittable. */
    return count;
}

int zeroos_power_execute_split_s5(const struct zeroos_power_write *plan,
                                  uint32_t count,
                                  const struct zeroos_power_io *io,
                                  void (*before_enable)(void *context),
                                  void *context) {
    uint32_t split = zeroos_power_plan_split_s5(plan, count);
    if (!plan || !io || !io->write || split == 0)
        return -1;
    int rc = zeroos_power_execute(plan, split, io);
    if (rc != 0)
        return rc;
    if (before_enable)
        before_enable(context);
    if (split >= count)
        return 0;
    rc = zeroos_power_execute(plan + split, count - split, io);
    if (rc != 0)
        return rc - (int)split;   /* whole-plan negative write index */
    return 0;
}

/* ---- Deterministic self-test ------------------------------------------- */

struct pc_test_log {
    uint32_t count;
    uint16_t port[8];
    uint32_t value[8];
    uint8_t width[8];
    int fail_at;
};

static uint32_t pc_test_marker_after;

static void pc_test_marker(void *context) {
    struct pc_test_log *log = (struct pc_test_log *)context;
    if (log)
        pc_test_marker_after = log->count;
}

static int pc_test_write(void *context, uint16_t port, uint32_t value,
                         uint8_t width) {
    struct pc_test_log *log = (struct pc_test_log *)context;
    if (log->fail_at > 0 && (int)log->count == log->fail_at - 1)
        return -1;
    if (log->count < 8U) {
        log->port[log->count] = port;
        log->value[log->count] = value;
        log->width[log->count] = width;
    }
    log->count++;
    return 0;
}

static void pc_put_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static void pc_finalize_checksum(uint8_t *table, uint32_t length) {
    table[9] = 0;
    table[9] = (uint8_t)(0x100U - pc_checksum(table, length));
}

#define PC_TEST_FADT_LEN 0xF4U

static void pc_build_fadt(uint8_t *fadt, uint32_t pm1a, uint32_t pm1b,
                          uint32_t dsdt, uint8_t revision) {
    memset(fadt, 0, PC_TEST_FADT_LEN);
    memcpy(fadt, "FACP", 4);
    pc_put_le32(fadt + 4, PC_TEST_FADT_LEN);
    fadt[8] = revision;
    fadt[FADT_PREFERRED_PROFILE] = 2;
    pc_put_le32(fadt + FADT_DSDT, dsdt);
    pc_put_le32(fadt + FADT_PM1A_CONTROL, pm1a);
    pc_put_le32(fadt + FADT_PM1B_CONTROL, pm1b);
    fadt[FADT_PM1_CONTROL_LENGTH] = 2;
    pc_finalize_checksum(fadt, PC_TEST_FADT_LEN);
}

static uint32_t pc_build_dsdt_s5(uint8_t *dsdt, uint32_t cap, uint8_t typ_a,
                                 uint8_t typ_b) {
    /* Package: NumElements=4, two BytePrefix integers plus two ZeroOps. */
    /* PkgLength 0x08 = itself (1) + NumElements (1) + two BytePrefix
     * integers (4) + two ZeroOps (2), matching aml_package(4) in ACPICA. */
    uint8_t body[] = {
        0x12, 0x08, 0x04,
        0x0A, 0x00, 0x0A, 0x00,
        0x00, 0x00
    };
    uint32_t total = ZEROOS_POWER_ACPI_HEADER_SIZE +
                     (uint32_t)(1U + 4U + sizeof(body));
    if (cap < total)
        return 0;
    memset(dsdt, 0, total);
    memcpy(dsdt, "DSDT", 4);
    pc_put_le32(dsdt + 4, total);
    dsdt[8] = 2;
    uint64_t at = ZEROOS_POWER_ACPI_HEADER_SIZE;
    dsdt[at++] = 0x08U; /* NameOp */
    dsdt[at++] = '_'; dsdt[at++] = 'S'; dsdt[at++] = '5'; dsdt[at++] = '_';
    body[4] = typ_a;
    body[6] = typ_b;
    memcpy(dsdt + at, body, sizeof(body));
    pc_finalize_checksum(dsdt, total);
    return total;
}

int zeroos_power_core_self_test(void) {
    uint8_t fadt[PC_TEST_FADT_LEN];
    uint8_t dsdt[128];
    struct zeroos_power_fadt info;
    struct zeroos_power_write plan[ZEROOS_POWER_MAX_PLAN_WRITES];

    /* 1. Legacy revision 1 FADT: 16-bit PM1a control, no PM1b. */
    pc_build_fadt(fadt, 0x604, 0, 0x1000, 1);
    if (zeroos_power_parse_fadt(fadt, PC_TEST_FADT_LEN, &info) != 0 ||
        !info.valid || !info.flags_valid || info.revision != 1 ||
        info.pm1a_control != 0x604 || info.pm1b_present ||
        info.pm1_control_width != 2 || info.hw_reduced || info.pm1b_control != 0)
        return -1;

    /* 2. PM1b present. */
    pc_build_fadt(fadt, 0x604, 0x624, 0x1000, 3);
    if (zeroos_power_parse_fadt(fadt, PC_TEST_FADT_LEN, &info) != 0 ||
        !info.valid || info.pm1a_control != 0x604 || !info.pm1b_present ||
        info.pm1b_control != 0x624)
        return -1;

    /* 3. Signature, length and checksum failures fail closed. */
    fadt[0] = 'X';
    if (zeroos_power_parse_fadt(fadt, PC_TEST_FADT_LEN, &info) == 0)
        return -1;
    pc_build_fadt(fadt, 0x604, 0, 0x1000, 3);
    fadt[9] ^= 0x55;
    if (zeroos_power_parse_fadt(fadt, PC_TEST_FADT_LEN, &info) == 0)
        return -1;
    pc_build_fadt(fadt, 0x604, 0, 0x1000, 3);
    if (zeroos_power_parse_fadt(fadt, ZEROOS_POWER_FADT_MIN_LENGTH - 1U, &info) == 0)
        return -1;
    pc_build_fadt(fadt, 0, 0, 0x1000, 3); /* no PM1 control block */
    if (zeroos_power_parse_fadt(fadt, PC_TEST_FADT_LEN, &info) == 0)
        return -1;
    if (zeroos_power_parse_fadt(0, PC_TEST_FADT_LEN, &info) == 0 ||
        zeroos_power_parse_fadt(fadt, PC_TEST_FADT_LEN, 0) == 0)
        return -1;

    /* 4. DSDT _S5 scan: typ_a=1, typ_b=1 (QEMU's package is 0/0; 1/1 is a
     * valid hardware value and catches a swapped-field bug). */
    uint32_t dsdt_length = pc_build_dsdt_s5(dsdt, sizeof(dsdt), 1, 1);
    if (dsdt_length == 0)
        return -1;
    pc_build_fadt(fadt, 0x604, 0, 0x1000, 3);
    if (zeroos_power_parse_fadt(fadt, PC_TEST_FADT_LEN, &info) != 0)
        return -1;
    if (zeroos_power_resolve_s5(&info, dsdt, dsdt_length) != 0 ||
        !info.s5_valid || info.s5_typ_a != 1 || info.s5_typ_b != 1)
        return -1;

    /* 5. Plan has ACPICA two-phase ordering: SLP_TYP, then SLP_EN. */
    uint32_t count = zeroos_power_plan_s5(&info, plan, ZEROOS_POWER_MAX_PLAN_WRITES);
    if (count != 2U)
        return -1;
    if (plan[0].port != 0x604 || plan[0].width != 2 ||
        plan[0].value != (1U << ZEROOS_POWER_SLP_TYP_SHIFT) ||
        (plan[0].value & ZEROOS_POWER_SLP_EN))
        return -1;
    if (plan[1].port != 0x604 || plan[1].width != 2 ||
        plan[1].value != ((1U << ZEROOS_POWER_SLP_TYP_SHIFT) | ZEROOS_POWER_SLP_EN))
        return -1;

    /* 6. PM1b extends the plan to four writes in phase order. */
    pc_build_fadt(fadt, 0x604, 0x624, 0x1000, 3);
    if (zeroos_power_parse_fadt(fadt, PC_TEST_FADT_LEN, &info) != 0)
        return -1;
    if (zeroos_power_resolve_s5(&info, dsdt, dsdt_length) != 0)
        return -1;
    count = zeroos_power_plan_s5(&info, plan, ZEROOS_POWER_MAX_PLAN_WRITES);
    if (count != 4U)
        return -1;
    if (plan[0].port != 0x604 || plan[1].port != 0x624 ||
        plan[2].port != 0x604 || plan[3].port != 0x624)
        return -1;
    if ((plan[1].value & ZEROOS_POWER_SLP_EN) ||
        !(plan[2].value & ZEROOS_POWER_SLP_EN) ||
        !(plan[3].value & ZEROOS_POWER_SLP_EN))
        return -1;

    /* 7. Out-of-range sleep type, missing _S5 and hardware-reduced ACPI
     * refuse to plan. */
    info.s5_typ_a = 8;
    if (zeroos_power_plan_s5(&info, plan, ZEROOS_POWER_MAX_PLAN_WRITES) != 0)
        return -1;
    info.s5_valid = 0;
    if (zeroos_power_plan_s5(&info, plan, ZEROOS_POWER_MAX_PLAN_WRITES) != 0)
        return -1;
    info.s5_valid = 1;
    info.s5_typ_a = 1;
    info.hw_reduced = 1;
    if (zeroos_power_plan_s5(&info, plan, ZEROOS_POWER_MAX_PLAN_WRITES) != 0)
        return -1;
    info.hw_reduced = 0;
    /* Too-small capacity returns 0 rather than a partial plan. */
    if (zeroos_power_plan_s5(&info, plan, 1U) != 0)
        return -1;

    /* 8. Truncated AML package, missing PackageOp and checksum error are
     * rejected rather than partially decoded. */
    if (zeroos_power_resolve_s5(&info, dsdt, ZEROOS_POWER_ACPI_HEADER_SIZE + 6U) != -1 ||
        info.s5_valid)
        return -1;
    {
        uint8_t bad[64];
        uint32_t total = ZEROOS_POWER_ACPI_HEADER_SIZE + 4U;
        memset(bad, 0, total);
        memcpy(bad, "DSDT", 4);
        pc_put_le32(bad + 4, total);
        bad[8] = 2;
        memcpy(bad + ZEROOS_POWER_ACPI_HEADER_SIZE, "_S5_", 4);
        pc_finalize_checksum(bad, total);
        if (zeroos_power_resolve_s5(&info, bad, total) != -1 || info.s5_valid)
            return -1;
        dsdt[9] ^= 0x55;
        if (zeroos_power_resolve_s5(&info, dsdt, dsdt_length) != -1 ||
            info.s5_valid)
            return -1;
    }

    /* 9. Reset plan: FADT reset register when declared, 8042 otherwise. */
    pc_build_fadt(fadt, 0x604, 0, 0x1000, 3);
    if (zeroos_power_parse_fadt(fadt, PC_TEST_FADT_LEN, &info) != 0)
        return -1;
    count = zeroos_power_plan_reset(&info, plan, ZEROOS_POWER_MAX_PLAN_WRITES);
    if (count != 1U || plan[0].port != ZEROOS_POWER_PORT_8042_COMMAND ||
        plan[0].value != ZEROOS_POWER_8042_RESET || plan[0].width != 1)
        return -1;
    {
        uint8_t *gas = fadt + FADT_RESET_REGISTER;
        gas[0] = ZEROOS_POWER_SPACE_IO;
        gas[1] = 8;
        gas[2] = 0;
        gas[3] = 8;
        gas[4] = 0xF9;
        gas[5] = 0x0C;
        fadt[FADT_RESET_VALUE] = 0x06;
        pc_put_le32(fadt + FADT_FLAGS,
                    info.flags | ZEROOS_POWER_RESET_REG_SUP);
        pc_finalize_checksum(fadt, PC_TEST_FADT_LEN);
        if (zeroos_power_parse_fadt(fadt, PC_TEST_FADT_LEN, &info) != 0)
            return -1;
        if (!info.reset_valid || info.reset_address != 0xCF9 ||
            info.reset_value != 0x06 || info.reset_width != 1)
            return -1;
        count = zeroos_power_plan_reset(&info, plan, ZEROOS_POWER_MAX_PLAN_WRITES);
        if (count != 1U || plan[0].port != 0xCF9 || plan[0].value != 0x06 ||
            plan[0].width != 1)
            return -1;
        /* A memory-space reset GAS is rejected, leaving the 8042 fallback. */
        gas[0] = ZEROOS_POWER_SPACE_MEMORY;
        pc_finalize_checksum(fadt, PC_TEST_FADT_LEN);
        if (zeroos_power_parse_fadt(fadt, PC_TEST_FADT_LEN, &info) != 0)
            return -1;
        if (info.reset_valid)
            return -1;
        count = zeroos_power_plan_reset(&info, plan, ZEROOS_POWER_MAX_PLAN_WRITES);
        if (count != 1U || plan[0].port != ZEROOS_POWER_PORT_8042_COMMAND)
            return -1;
    }

    /* 10. Executor: records writes in order and reports the failed index. */
    {
        struct pc_test_log log;
        struct zeroos_power_io io = { &log, pc_test_write };
        struct zeroos_power_write two[2];
        two[0] = (struct zeroos_power_write){ .port = 0x604, .width = 2, .value = 0x400 };
        two[1] = (struct zeroos_power_write){ .port = 0x604, .width = 2, .value = 0x2400 };
        memset(&log, 0, sizeof(log));
        if (zeroos_power_execute(two, 2, &io) != 0 ||
            log.count != 2 || log.port[1] != 0x604 || log.value[1] != 0x2400)
            return -1;
        memset(&log, 0, sizeof(log));
        log.fail_at = 2;
        if (zeroos_power_execute(two, 2, &io) != -2 || log.count != 1)
            return -1;
        if (zeroos_power_execute(two, 2, 0) == 0 ||
            zeroos_power_execute(0, 2, &io) == 0)
            return -1;
        /* Empty plan is a no-op success. */
        if (zeroos_power_execute(two, 0, &io) != 0)
            return -1;

        /* Split execution: the marker runs after the type-only prefix and
         * strictly before the SLP_EN write, because the write ends the CPU. */
        struct zeroos_power_write s5[2];
        s5[0] = (struct zeroos_power_write){ .port = 0x604, .width = 2,
                                             .value = 0x400 };
        s5[1] = (struct zeroos_power_write){ .port = 0x604, .width = 2,
                                             .value = 0x2400 };
        if (zeroos_power_plan_split_s5(s5, 2) != 1)
            return -1;
        memset(&log, 0, sizeof(log));
        pc_test_marker_after = 0;
        if (zeroos_power_execute_split_s5(s5, 2, &io, pc_test_marker, &log) != 0 ||
            log.count != 2 || pc_test_marker_after != 1 ||
            log.value[0] != 0x400 || log.value[1] != 0x2400)
            return -1;
        /* Fail on the tail's first write: log already holds the prefix
         * write, so fail_at=2 lands on the SLP_EN write and the tail's
         * failure index is reported relative to the whole plan. */
        memset(&log, 0, sizeof(log));
        log.fail_at = 2;
        if (zeroos_power_execute_split_s5(s5, 2, &io, pc_test_marker, &log) != -2 ||
            pc_test_marker_after != 1)
            return -1;
        /* SLP_EN first means the plan cannot be split around a marker. */
        s5[0].value |= ZEROOS_POWER_SLP_EN;
        if (zeroos_power_plan_split_s5(s5, 2) != 0 ||
            zeroos_power_execute_split_s5(s5, 2, &io, pc_test_marker, 0) == 0)
            return -1;
    }

    return 0;
}
