/* ZEROOS Crash Dumps and Panic Forensics Policy (Section H).
 *
 * Closes the CRASH DUMPS / PANIC FORENSICS gap: panic reason codes, CPU / task
 * / process identifiers, register state, stack trace where valid, scheduler
 * and allocator state, recent fault context, crash-data validation before
 * parsing, rate-limited crash persistence, sensitive-data redaction, crash
 * dump retention, and tests for a panic while locks/interrupts are held, a
 * panic after allocator corruption and a panic from multiple CPUs.
 * Freestanding, fixed capacity, no heap.
 * Error codes: -22 EINVAL, -2 ENOENT, -3 EPERM, -16 EBUSY, -28 ENOSPC.
 */
#ifndef ZEROOS_DESKTOP_CRASHREPORT_H
#define ZEROOS_DESKTOP_CRASHREPORT_H

#include <stdint.h>

#define ZD_CR_MAX_FAULTS 8
#define ZD_CR_MAX_DUMPS 4
#define ZD_CR_REG_CAP 18
#define ZD_CR_STACK_FRAMES 16
#define ZD_CR_TRACE_CAP 64
#define ZD_CR_STACK_CAP 96
#define ZD_CR_CTX_CAP 64
#define ZD_CR_MAGIC 0x5A435244U /* "ZCRD" */
#define ZD_CR_VERSION 1U
#define ZD_CR_RATE_WINDOW_NS 1000000000ULL
#define ZD_CR_RATE_MAX 2U
#define ZD_CR_RETENTION 4U
#define ZD_CR_DEFAULT_RETENTION_NS (30ULL * 24ULL * 3600ULL * 1000000000ULL)

enum zd_cr_reason {
    ZD_CR_REASON_UNKNOWN = 0,
    ZD_CR_REASON_PAGE_FAULT,
    ZD_CR_REASON_GENERAL_PROTECTION,
    ZD_CR_REASON_INVALID_OPCODE,
    ZD_CR_REASON_DOUBLE_FAULT,
    ZD_CR_REASON_TRIPLE_FAULT,
    ZD_CR_REASON_ALLOCATOR_CORRUPTION,
    ZD_CR_REASON_LOCK_VIOLATION,
    ZD_CR_REASON_WATCHDOG,
    ZD_CR_REASON_PANIC_EXPLICIT,
    ZD_CR_REASON_COUNT
};

struct zd_cr_fault {
    uint64_t sequence;
    enum zd_cr_reason reason;
    uint64_t address;
    uint64_t instruction_pointer;
    uint64_t timestamp_ns;
    uint32_t cpu;
    uint32_t irq_depth;
    uint32_t lock_depth;
    uint8_t in_use;
};

struct zd_cr_dump {
    uint32_t magic;
    uint32_t version;
    char reason_code[24];
    uint32_t cpu;
    uint32_t task_id;
    uint32_t process_id;
    uint32_t pid_namespace;
    uint64_t registers[ZD_CR_REG_CAP];
    uint32_t register_count;
    uint64_t stack_trace[ZD_CR_STACK_FRAMES];
    uint32_t stack_frames;
    uint8_t stack_valid;
    uint32_t scheduler_runnable;
    uint32_t scheduler_current;
    uint64_t allocator_free_bytes;
    uint64_t allocator_used_bytes;
    uint32_t allocator_fragments;
    char fault_context[ZD_CR_CTX_CAP];
    char raw[ZD_CR_STACK_CAP]; /* sanitised short stack excerpt */
    uint64_t created_ns;
    uint64_t retention_ns;
    uint32_t persisted;
    uint32_t irq_depth;
    uint32_t lock_depth;
    uint32_t allocator_corrupt;
    uint8_t in_use;
};

struct zd_cr {
    struct zd_cr_fault faults[ZD_CR_MAX_FAULTS];
    struct zd_cr_dump dumps[ZD_CR_MAX_DUMPS];
    uint32_t static_no_redaction;
    uint64_t persist_window_start_ns;
    uint32_t persist_window_count;
    uint64_t default_retention_ns;
    struct {
        uint32_t dumps_recorded;
        uint32_t dumps_rejected;
        uint32_t parses;
        uint32_t parse_failures;
        uint32_t redactions;
        uint32_t rate_limited;
        uint32_t expired;
        uint32_t multicpu_tests;
    } stats;
};

void zd_cr_init(struct zd_cr *cr);
const char *zd_cr_reason_code(enum zd_cr_reason reason);
const char *zd_cr_reason_text(enum zd_cr_reason reason);

/* ---- build a validated dump from current state ---- */
int zd_cr_fault_record(struct zd_cr *cr, enum zd_cr_reason reason,
                       uint64_t address, uint64_t rip, uint64_t now_ns,
                       uint32_t cpu, uint32_t irq_depth, uint32_t lock_depth);
int zd_cr_collect(struct zd_cr *cr, const struct zd_cr_fault *f,
                  uint32_t task_id, uint32_t process_id,
                  const char *fault_context);
int zd_cr_set_registers(struct zd_cr *cr, uint64_t frame_pointer,
                        uint32_t irq_depth, uint32_t lock_depth);
int zd_cr_set_stack(struct zd_cr *cr, const uint64_t *frames, uint32_t count,
                    int valid);
int zd_cr_set_scheduler(struct zd_cr *cr, uint32_t runnable,
                        uint32_t current_task);
int zd_cr_set_allocator(struct zd_cr *cr, uint64_t free_bytes,
                        uint64_t used_bytes, uint32_t fragments, int corrupt);
int zd_cr_set_context(struct zd_cr *cr, const char *context);
int zd_cr_set_retention(struct zd_cr *cr, uint64_t retention_ns);

/* ---- validation before parsing ---- */
/* Validates magic, version, reason code, register/stack bounds and the raw
 * excerpt length before any field is trusted. */
int zd_cr_validate(const struct zd_cr_dump *d);
/* Parses a serialized dump blob (fixed fixed-size record), validating it
 * first; malformed data is refused and counted. */
int zd_cr_parse(struct zd_cr *cr, const char *blob, uint32_t len,
                struct zd_cr_dump *out);
int zd_cr_serialize(const struct zd_cr_dump *d, char *out, uint32_t cap);

/* ---- persistence: rate limiting and retention ---- */
/* Persisting is rate-limited per window; excess requests are refused -16 and
 * counted. */
int zd_cr_persist(struct zd_cr *cr, uint32_t dump_index, uint64_t now_ns);
uint32_t zd_cr_persisted(const struct zd_cr *cr);
uint32_t zd_cr_dump_count(const struct zd_cr *cr);
const struct zd_cr_dump *zd_cr_dump(const struct zd_cr *cr, uint32_t index);
uint32_t zd_cr_purge_expired(struct zd_cr *cr, uint64_t now_ns);

/* ---- sensitive-data redaction ---- */
/* Redacts sensitive tokens in the fault context/raw excerpt: addresses,
 * path-like home prefixes and key=value secrets. */
int zd_cr_redact(struct zd_cr *cr, uint32_t dump_index);
int zd_cr_redaction_active(const struct zd_cr *cr);

/* ---- panic scenarios ---- */
int zd_cr_panic_with_locks(struct zd_cr *cr, uint32_t lock_depth,
                           uint32_t irq_depth, uint64_t now_ns);
int zd_cr_panic_allocator_corruption(struct zd_cr *cr, uint64_t now_ns);
int zd_cr_panic_multicpu(struct zd_cr *cr, uint32_t cpu_a, uint32_t cpu_b,
                         uint64_t now_ns);
uint32_t zd_cr_multicpu_count(const struct zd_cr *cr);

#endif /* ZEROOS_DESKTOP_CRASHREPORT_H */
