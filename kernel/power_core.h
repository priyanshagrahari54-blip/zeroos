#ifndef ZEROOS_POWER_CORE_H
#define ZEROOS_POWER_CORE_H

#include "types.h"

/*
 * ZEROOS ACPI power core (Stage 4: FADT/S5 shutdown, reset).
 *
 * Pure, freestanding logic factored out of the kernel so it can be exercised
 * by host tests:
 *   - decode the ACPI FADT fields needed for shutdown/reset (PM1 control
 *     block ports/width, FADT reset register, DSDT pointer);
 *   - locate the DSDT `_S5` object sleep types in the AML byte stream;
 *   - turn those facts into an ordered list of port writes (the "plan");
 *   - execute a plan through a caller-supplied I/O callback.
 *
 * No part of this file performs port I/O or dereferences physical addresses
 * on its own; kernel/power.c owns the real port I/O instructions and tests
 * substitute a recording callback. Every parser is bounds-checked against
 * the buffer length passed in and fails closed.
 *
 * Field offsets follow ACPI 6.1 (struct acpi_table_fadt): flags at 0x70,
 * reset_register at 0x74, Xdsdt at 0x8C, xpm1a_control_block at 0xAC,
 * xpm1b_control_block at 0xB8. PM1 control block write semantics and the
 * two-phase SLP_TYP -> SLP_TYP|SLP_EN ordering mirror ACPICA
 * (acpi_hw_write_pm1_control / acpi_hw_enter_sleep), since some chipsets
 * require the SLP_TYP field to settle before SLP_EN is asserted.
 * The `_S5` package encoding matches acpi_get_sleep_type_data: one integer
 * selects both PM1a (byte 0) and PM1b (byte 1) sleep types, two or more
 * integers select them element-wise.
 */

#define ZEROOS_POWER_FADT_MIN_LENGTH 0x74U
#define ZEROOS_POWER_ACPI_HEADER_SIZE 36U

#define ZEROOS_POWER_RESET_REG_SUP (1U << 10)

#define ZEROOS_POWER_ACPI_HW_REDUCED (1U << 20)

#define ZEROOS_POWER_SPACE_MEMORY 0U
#define ZEROOS_POWER_SPACE_IO 1U

#define ZEROOS_POWER_PORT_8042_COMMAND 0x64U
#define ZEROOS_POWER_8042_RESET 0xFEU

#define ZEROOS_POWER_SLP_TYP_SHIFT 10U
#define ZEROOS_POWER_SLP_EN (1U << 13)
#define ZEROOS_POWER_SLP_TYP_MAX 7U

#define ZEROOS_POWER_MAX_PLAN_WRITES 4U

/* Parsed FADT facts. `valid` = PM1a control block usable for shutdown;
 * `s5_valid` = DSDT sleep types resolved and encodable; `reset_valid` =
 * FADT reset register usable for reboot. */
struct zeroos_power_fadt {
    uint8_t valid;
    uint8_t revision;
    uint8_t preferred_profile;
    uint8_t hw_reduced;
    uint8_t pm1_control_width;  /* always 2: 16-bit PM1_CNT register access */
    uint8_t pm1b_present;
    uint8_t s5_valid;
    uint8_t s5_typ_a;
    uint8_t s5_typ_b;
    uint8_t reset_valid;
    uint8_t reset_value;
    uint8_t reset_width;        /* 1, 2 or 4 bytes */
    uint8_t flags_valid;
    uint8_t reserved;
    uint16_t pm1a_control;      /* I/O port */
    uint16_t pm1b_control;      /* I/O port, 0 when absent */
    uint32_t flags;
    uint64_t dsdt_physical;
    uint64_t reset_address;     /* I/O port when reset_valid */
};

/* One port write in a power plan. `width` is 1, 2 or 4 bytes. */
struct zeroos_power_write {
    uint16_t port;
    uint8_t width;
    uint8_t reserved;
    uint32_t value;
};

/* I/O backend. Returns 0 on success. */
struct zeroos_power_io {
    void *context;
    int (*write)(void *context, uint16_t port, uint32_t value, uint8_t width);
};

/*
 * Parse a validated ACPI FADT image (`table` points at the table header;
 * `available` is the number of readable bytes). Signature, table length,
 * checksum and field ranges are enforced here. Returns 0 when the PM1a
 * control block yields usable shutdown facts, -1 otherwise (out is cleared).
 */
int zeroos_power_parse_fadt(const uint8_t *table, uint64_t available,
                            struct zeroos_power_fadt *out);

/*
 * Locate `_S5` in a DSDT AML byte stream (starting after the 36-byte table
 * header) and resolve the PM1a/PM1b sleep types. Updates `fadt->s5_*` on
 * success. Returns 0 when resolved, -1 when the object is absent or
 * malformed (fadt->s5_valid stays 0). A NULL `dsdt` clears the S5 state.
 */
int zeroos_power_resolve_s5(struct zeroos_power_fadt *fadt,
                            const uint8_t *dsdt, uint64_t length);

/*
 * Build the S5 shutdown write plan: SLP_TYP written first with SLP_EN clear,
 * then SLP_TYP|SLP_EN, PM1a before PM1b in each phase. Returns the number of
 * writes placed in `out` (0 when S5 is unavailable or capacity is too small).
 */
uint32_t zeroos_power_plan_s5(const struct zeroos_power_fadt *fadt,
                              struct zeroos_power_write *out, uint32_t capacity);

/*
 * Build the reset write plan: the FADT reset register when declared,
 * otherwise the 8042 keyboard-controller pulse (port 0x64, value 0xFE).
 */
uint32_t zeroos_power_plan_reset(const struct zeroos_power_fadt *fadt,
                                 struct zeroos_power_write *out, uint32_t capacity);

/* Execute plan writes in order through `io`. Returns 0 when every write was
 * issued, or the negative index of the first failed write. */
int zeroos_power_execute(const struct zeroos_power_write *plan, uint32_t count,
                         const struct zeroos_power_io *io);

/*
 * Execute an S5 plan across the power-cut boundary.
 *
 * The write that carries SLP_EN ends the CPU's execution: real firmware and
 * QEMU both leave the guest loop at that port write, so nothing after it is
 * guaranteed to run. Callers that must emit a final log line before the
 * machine stops therefore split the plan:
 *
 *   prefix: every write up to (but excluding) the first SLP_EN write;
 *   trail : the first SLP_EN write and everything after it.
 *
 * `zeroos_power_plan_split_s5` returns the prefix length (0 when a plan
 * capacity was too small to produce a complete type-only phase). The prefix
 * is always at least one write for a valid S5 plan, because the two-phase
 * contract puts SLP_TYP first with SLP_EN clear.
 *
 * `zeroos_power_execute_split_s5` issues the prefix through `io`, calls
 * `before_enable` (when non-NULL) only if the prefix succeeded, then issues
 * the remainder. Returns 0 when every write was issued, or the negative
 * index of the first failed write.
 */
uint32_t zeroos_power_plan_split_s5(const struct zeroos_power_write *plan,
                                    uint32_t count);

int zeroos_power_execute_split_s5(const struct zeroos_power_write *plan,
                                  uint32_t count,
                                  const struct zeroos_power_io *io,
                                  void (*before_enable)(void *context),
                                  void *context);

/*
 * Deterministic self-test of the parser, AML scanner, planner and executor
 * against synthetic FADT/DSDT images (no real I/O, safe on any hardware).
 * Returns 0 on success.
 */
int zeroos_power_core_self_test(void);

#endif /* ZEROOS_POWER_CORE_H */
