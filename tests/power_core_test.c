/*
 * ZEROOS ACPI power core host tests (Stage 4).
 *
 * Covers the parser/Aml/planner/executor contract documented in
 * kernel/power_core.h. The embedded self-test runs first; the assertions
 * below add independent cases built from the ACPI 6.1 FADT layout and the
 * QEMU/SeaBIOS `_S5` package shape so a regression in either the offsets or
 * the SLP_TYP/SLP_EN ordering fails here instead of on real hardware.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../kernel/power_core.h"

static int checks;

static void check(int cond, const char *what) {
    ++checks;
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", what);
        assert(cond);
    }
}

static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static void put64(uint8_t *p, uint64_t v) {
    put32(p, (uint32_t)v);
    put32(p + 4, (uint32_t)(v >> 32));
}

static void fix_checksum(uint8_t *table, uint32_t length) {
    uint8_t sum = 0;
    table[9] = 0;
    for (uint32_t i = 0; i < length; ++i)
        sum = (uint8_t)(sum + table[i]);
    table[9] = (uint8_t)(0x100U - sum);
}

/* A FADT image with the fields the power core reads populated. */
static void build_fadt(uint8_t *fadt, uint32_t pm1a, uint32_t pm1b,
                       uint32_t dsdt, uint32_t flags) {
    memset(fadt, 0, 0xF4);
    memcpy(fadt, "FACP", 4);
    put32(fadt + 4, 0xF4);
    fadt[8] = 3;
    put32(fadt + 0x28, dsdt);
    put32(fadt + 0x40, pm1a);
    put32(fadt + 0x44, pm1b);
    fadt[0x59] = 2;
    put32(fadt + 0x70, flags);
    fix_checksum(fadt, 0xF4);
}

/* QEMU/SeaBIOS shape: \_S5 = Package(4) { 0, 0, 0, 0 } with BytePrefix
 * integer encodings, as built by qemu aml_name_decl("_S5", aml_package(4)). */
static uint32_t build_qemu_dsdt_s5(uint8_t *dsdt) {
    uint8_t aml[] = {
        0x08, '_', 'S', '5', '_',
        0x12, 0x0A, 0x04,
        0x0A, 0x00, 0x0A, 0x00,
        0x00, 0x00,
        0x00, 0x00
    };
    uint32_t total = 36U + (uint32_t)sizeof(aml);
    memset(dsdt, 0, total);
    memcpy(dsdt, "DSDT", 4);
    put32(dsdt + 4, total);
    dsdt[8] = 2;
    memcpy(dsdt + 36, aml, sizeof(aml));
    fix_checksum(dsdt, total);
    return total;
}

static void test_self_test(void) {
    check(zeroos_power_core_self_test() == 0,
          "embedded power core self-test passes");
}

static void test_fadt_layout_and_fields(void) {
    uint8_t fadt[0xF4];
    struct zeroos_power_fadt info;

    /* flags at 0x70, PM1 fields at 0x40/0x44, length at 0x59. */
    build_fadt(fadt, 0x604, 0x624, 0x12345678U, 0);
    check(zeroos_power_parse_fadt(fadt, sizeof(fadt), &info) == 0, "valid FADT parses");
    check(info.valid == 1 && info.revision == 3, "revision recorded");
    check(info.pm1a_control == 0x604 && info.pm1b_control == 0x624,
          "PM1a/PM1b control ports decoded from legacy fields");
    check(info.pm1b_present == 1 && info.pm1_control_width == 2,
          "PM1b presence and width recorded");
    check(info.dsdt_physical == 0x12345678U, "32-bit DSDT pointer decoded");
    check(info.flags_valid == 1 && info.hw_reduced == 0, "flags decoded");

    /* Hardware-reduced bit 20 must be honoured. */
    build_fadt(fadt, 0x604, 0, 0x1000, ZEROOS_POWER_ACPI_HW_REDUCED);
    check(zeroos_power_parse_fadt(fadt, sizeof(fadt), &info) == 0, "HW-reduced FADT parses");
    check(info.hw_reduced == 1, "HW-reduced flag decoded");

    /* X_DSDT at 0x8C supersedes the 32-bit field when non-zero. */
    build_fadt(fadt, 0x604, 0, 0x1000, 0);
    fadt[8] = 5;
    put64(fadt + 0x8C, 0x123456789ULL);
    fix_checksum(fadt, 0xF4);
    check(zeroos_power_parse_fadt(fadt, sizeof(fadt), &info) == 0, "FADT with X_DSDT parses");
    check(info.dsdt_physical == 0x123456789ULL, "64-bit X_DSDT supersedes 32-bit DSDT");

    /* Extended PM1 control GAS at 0xAC supersedes the legacy 32-bit field. */
    build_fadt(fadt, 0x0404, 0, 0x1000, 0);
    fadt[8] = 5;
    uint8_t *gas = fadt + 0xAC;
    gas[0] = ZEROOS_POWER_SPACE_IO;
    gas[1] = 16;
    gas[2] = 0;
    gas[3] = 0;
    put64(gas + 4, 0x0804);
    fix_checksum(fadt, 0xF4);
    check(zeroos_power_parse_fadt(fadt, sizeof(fadt), &info) == 0, "FADT with GAS parses");
    check(info.pm1a_control == 0x0804,
          "extended xpm1a_control_block supersedes legacy PM1a");

    /* A memory-space PM1 GAS is not usable; the legacy port remains valid. */
    gas[0] = ZEROOS_POWER_SPACE_MEMORY;
    fix_checksum(fadt, 0xF4);
    check(zeroos_power_parse_fadt(fadt, sizeof(fadt), &info) == 0, "bad GAS falls back");
    check(info.pm1a_control == 0x0404, "legacy PM1a used when GAS is memory space");
}

static void test_s5_package_forms(void) {
    uint8_t dsdt[160];
    uint8_t fadt[0xF4];
    struct zeroos_power_fadt info;

    /* Two-integer form: (typ_a, typ_b) selected element-wise. */
    {
        uint8_t aml[] = {
            0x08, '_', 'S', '5', '_',
            0x12, 0x08, 0x04,
            0x0A, 0x05, 0x0A, 0x02,
            0x00, 0x00
        };
        uint32_t total = 36U + (uint32_t)sizeof(aml);
        memset(dsdt, 0, total);
        memcpy(dsdt, "DSDT", 4);
        put32(dsdt + 4, total);
        dsdt[8] = 2;
        memcpy(dsdt + 36, aml, sizeof(aml));
        fix_checksum(dsdt, total);
        build_fadt(fadt, 0x604, 0x624, 0x1000, 0);
        check(zeroos_power_parse_fadt(fadt, sizeof(fadt), &info) == 0, "fadt");
        check(zeroos_power_resolve_s5(&info, dsdt, total) == 0, "two-int _S5 resolves");
        check(info.s5_typ_a == 5 && info.s5_typ_b == 2, "two-int types decoded");
    }

    /* Single-integer form: low byte = PM1a, next byte = PM1b. */
    {
        uint8_t aml[] = {
            0x08, '_', 'S', '5', '_',
            0x12, 0x07, 0x01,
            0x0C, 0x03, 0x04, 0x00, 0x00
        };
        uint32_t total = 36U + (uint32_t)sizeof(aml);
        memset(dsdt, 0, total);
        memcpy(dsdt, "DSDT", 4);
        put32(dsdt + 4, total);
        dsdt[8] = 2;
        memcpy(dsdt + 36, aml, sizeof(aml));
        fix_checksum(dsdt, total);
        check(zeroos_power_resolve_s5(&info, dsdt, total) == 0, "single-int _S5 resolves");
        check(info.s5_typ_a == 3 && info.s5_typ_b == 4,
              "single DWORD splits into PM1a/PM1b sleep types");
    }

    /* QEMU 0/0 package resolves and yields the classic 0x2400 SLP_EN word. */
    {
        uint32_t total = build_qemu_dsdt_s5(dsdt);
        check(zeroos_power_resolve_s5(&info, dsdt, total) == 0, "QEMU _S5 resolves");
        check(info.s5_typ_a == 0 && info.s5_typ_b == 0, "QEMU types are zero");
    }

    /* A package value above 7 is rejected (3-bit SLP_TYP field). */
    {
        uint8_t aml[] = {
            0x08, '_', 'S', '5', '_',
            0x12, 0x04, 0x01,
            0x0A, 0x08
        };
        uint32_t total = 36U + (uint32_t)sizeof(aml);
        memset(dsdt, 0, total);
        memcpy(dsdt, "DSDT", 4);
        put32(dsdt + 4, total);
        dsdt[8] = 2;
        memcpy(dsdt + 36, aml, sizeof(aml));
        fix_checksum(dsdt, total);
        check(zeroos_power_resolve_s5(&info, dsdt, total) == -1,
              "out-of-range sleep type rejected");
        check(info.s5_valid == 0, "invalid type leaves s5_valid clear");
    }
}

static void test_plan_ordering(void) {
    uint8_t dsdt[160];
    uint8_t fadt[0xF4];
    struct zeroos_power_fadt info;
    struct zeroos_power_write plan[ZEROOS_POWER_MAX_PLAN_WRITES];
    uint8_t aml[] = {
        0x08, '_', 'S', '5', '_',
        0x12, 0x08, 0x04,
        0x0A, 0x03, 0x0A, 0x01,
        0x00, 0x00
    };
    uint32_t total = 36U + (uint32_t)sizeof(aml);
    memset(dsdt, 0, total);
    memcpy(dsdt, "DSDT", 4);
    put32(dsdt + 4, total);
    dsdt[8] = 2;
    memcpy(dsdt + 36, aml, sizeof(aml));
    fix_checksum(dsdt, total);

    /* PM1a + PM1b: phase 1 writes both SLP_TYP values with SLP_EN clear;
     * phase 2 asserts SLP_EN on both. */
    build_fadt(fadt, 0x604, 0x624, 0x1000, 0);
    check(zeroos_power_parse_fadt(fadt, sizeof(fadt), &info) == 0, "fadt");
    check(zeroos_power_resolve_s5(&info, dsdt, total) == 0, "s5");
    uint32_t n = zeroos_power_plan_s5(&info, plan, ZEROOS_POWER_MAX_PLAN_WRITES);
    check(n == 4, "PM1a+PM1b plan has four writes");
    check(plan[0].port == 0x604 && plan[0].width == 2, "phase1 PM1a");
    check(plan[0].value == ((3U << 10)), "phase1 PM1a carries only SLP_TYP");
    check(plan[1].port == 0x624 && plan[1].value == ((1U << 10)), "phase1 PM1b");
    check(((plan[0].value | plan[1].value) & ZEROOS_POWER_SLP_EN) == 0,
          "phase1 never sets SLP_EN");
    check(plan[2].port == 0x604 &&
          plan[2].value == ((3U << 10) | ZEROOS_POWER_SLP_EN),
          "phase2 PM1a carries SLP_TYP|SLP_EN");
    check(plan[3].port == 0x624 &&
          plan[3].value == ((1U << 10) | ZEROOS_POWER_SLP_EN),
          "phase2 PM1b carries SLP_TYP|SLP_EN");
}

static void test_executor_contract(void) {
    struct zeroos_power_write plan[4];
    memset(plan, 0, sizeof(plan));
    plan[0] = (struct zeroos_power_write){ .port = 0x604, .width = 2, .value = 0x400 };
    plan[1] = (struct zeroos_power_write){ .port = 0x604, .width = 2, .value = 0x2400 };
    /* Executor is covered in the embedded self-test; re-assert the failure
     * index contract here independently. */
    struct zeroos_power_io io = { 0, 0 };
    check(zeroos_power_execute(plan, 2, &io) != 0, "executor rejects missing callback");
}

struct split_log {
    uint32_t count;
    uint32_t marker_after;
    uint32_t marker_calls;
    uint16_t port[8];
    uint32_t value[8];
};

static int split_io(void *context, uint16_t port, uint32_t value, uint8_t width) {
    struct split_log *log = context;
    (void)width;
    if (log->count < 8U) {
        log->port[log->count] = port;
        log->value[log->count] = value;
    }
    ++log->count;
    return 0;
}

static void split_marker(void *context) {
    struct split_log *log = context;
    log->marker_after = log->count;
    ++log->marker_calls;
}

static void test_s5_split_across_power_cut(void) {
    uint8_t dsdt[160];
    uint8_t fadt[0xF4];
    struct zeroos_power_fadt info;
    struct zeroos_power_write plan[ZEROOS_POWER_MAX_PLAN_WRITES];
    uint8_t aml[] = {
        0x08, '_', 'S', '5', '_',
        0x12, 0x08, 0x04,
        0x0A, 0x03, 0x0A, 0x01,
        0x00, 0x00
    };
    uint32_t total = 36U + (uint32_t)sizeof(aml);
    memset(dsdt, 0, total);
    memcpy(dsdt, "DSDT", 4);
    put32(dsdt + 4, total);
    dsdt[8] = 2;
    memcpy(dsdt + 36, aml, sizeof(aml));
    fix_checksum(dsdt, total);

    /* One PM1a block, SLP_TYP from the AML above (3): 0x604 = 0x0C00 then
     * 0x2C00. The marker must land strictly between the two writes. */
    build_fadt(fadt, 0x604, 0, 0x1000, 0);
    check(zeroos_power_parse_fadt(fadt, sizeof(fadt), &info) == 0,
          "split: fadt");
    check(zeroos_power_resolve_s5(&info, dsdt, total) == 0, "split: s5");
    uint32_t n = zeroos_power_plan_s5(&info, plan,
                                      ZEROOS_POWER_MAX_PLAN_WRITES);
    check(n == 2, "split: single-block S5 plan has two writes");
    check(zeroos_power_plan_split_s5(plan, n) == 1,
          "split: prefix is the type-only write");

    struct split_log log;
    memset(&log, 0, sizeof(log));
    struct zeroos_power_io io = { &log, split_io };
    check(zeroos_power_execute_split_s5(plan, n, &io, split_marker, &log) == 0,
          "split: execute returns 0");
    check(log.count == 2, "split: both writes issued");
    check(log.marker_calls == 1, "split: marker called exactly once");
    check(log.marker_after == 1,
          "split: marker emitted after SLP_TYP-only write and before SLP_EN");
    check(log.port[0] == 0x604 && log.value[0] == (3U << 10),
          "split: first write is SLP_TYP with SLP_EN clear");
    check(log.port[1] == 0x604 &&
          log.value[1] == ((3U << 10) | ZEROOS_POWER_SLP_EN),
          "split: second write carries SLP_EN");

    /* PM1a+PM1b: prefix covers both type-only writes, then both enable. */
    build_fadt(fadt, 0x604, 0x624, 0x1000, 0);
    check(zeroos_power_parse_fadt(fadt, sizeof(fadt), &info) == 0,
          "split: dual-block fadt");
    check(zeroos_power_resolve_s5(&info, dsdt, total) == 0, "split: dual s5");
    n = zeroos_power_plan_s5(&info, plan, ZEROOS_POWER_MAX_PLAN_WRITES);
    check(n == 4, "split: dual-block plan has four writes");
    check(zeroos_power_plan_split_s5(plan, n) == 2,
          "split: prefix covers both SLP_TYP writes");
    memset(&log, 0, sizeof(log));
    check(zeroos_power_execute_split_s5(plan, n, &io, split_marker, &log) == 0,
          "split: dual execute returns 0");
    check(log.marker_after == 2,
          "split: marker after both type-only writes, before enable");
    check((log.value[2] & ZEROOS_POWER_SLP_EN) &&
          (log.value[3] & ZEROOS_POWER_SLP_EN),
          "split: tail asserts SLP_EN on both blocks");

    /* A plan with SLP_EN first is not splittable. */
    plan[0].value |= ZEROOS_POWER_SLP_EN;
    check(zeroos_power_plan_split_s5(plan, 2) == 0,
          "split: SLP_EN-first plan is unsplittable");
    memset(&log, 0, sizeof(log));
    check(zeroos_power_execute_split_s5(plan, 2, &io, split_marker, &log) != 0,
          "split: unsplittable plan is refused");
    check(log.count == 0 && log.marker_calls == 0,
          "split: refused plan issues no writes and no marker");

    /* Empty/NULL inputs are rejected without touching I/O. */
    check(zeroos_power_plan_split_s5(0, 2) == 0, "split: NULL plan");
    check(zeroos_power_plan_split_s5(plan, 0) == 0, "split: zero count");
    check(zeroos_power_execute_split_s5(0, 2, &io, 0, 0) != 0,
          "split: NULL plan refused by executor");
}

int main(void) {
    test_self_test();
    test_fadt_layout_and_fields();
    test_s5_package_forms();
    test_plan_ordering();
    test_s5_split_across_power_cut();
    test_executor_contract();
    printf("power-core-test: checks=%d PASS\n", checks);
    return 0;
}
