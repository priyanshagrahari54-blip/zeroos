/* ZEROOS Crash Dumps and Panic Forensics Policy tests (Section H). */
#include <zeroos/desktop/crashreport.h>
#include "test_harness.h"

#define CR_EINVAL (-22)
#define CR_ENOENT (-2)
#define CR_EPERM (-3)
#define CR_EBUSY (-16)
#define CR_ENOSPC (-28)
#define CR_BLOB_CAP 384U

static void cr_make_fault(struct zd_cr_fault *f, enum zd_cr_reason reason,
                          uint64_t now_ns) {
    for (unsigned i = 0; i < (uint32_t)sizeof(*f); ++i)
        ((uint8_t *)f)[i] = 0;
    f->reason = reason;
    f->address = 0xdead0000ULL;
    f->instruction_pointer = 0x401000ULL;
    f->timestamp_ns = now_ns;
    f->cpu = 2;
    f->irq_depth = 1;
    f->lock_depth = 2;
}

static void cr_make_dump(struct zd_cr *cr, enum zd_cr_reason reason,
                         uint64_t now_ns) {
    struct zd_cr_fault f;
    cr_make_fault(&f, reason, now_ns);
    (void)zd_cr_collect(cr, &f, 7, 42, "test fault");
}

static void test_cr_panic_reason_codes(void) {
    int i;
    for (i = 1; i < (int)ZD_CR_REASON_COUNT; ++i) {
        const char *code = zd_cr_reason_code((enum zd_cr_reason)i);
        const char *text = zd_cr_reason_text((enum zd_cr_reason)i);
        ZD_CHECK(code != 0 && code[0] != 0);
        ZD_CHECK(text != 0 && text[0] != 0);
        ZD_CHECK(code[0] == 'Z' && code[1] == 'C' && code[2] == 'R');
    }
    ZD_CHECK_EQ((int)ZD_CR_REASON_COUNT, 10);
}

static void test_cr_cpu_task_process_ids(void) {
    struct zd_cr cr;
    struct zd_cr_fault f;
    const struct zd_cr_dump *d;
    zd_cr_init(&cr);
    cr_make_fault(&f, ZD_CR_REASON_PAGE_FAULT, 1000);
    ZD_CHECK_OK(zd_cr_collect(&cr, &f, 7, 42, "page fault"));
    d = zd_cr_dump(&cr, 0);
    ZD_CHECK(d != 0);
    ZD_CHECK_EQ(d->cpu, 2U);
    ZD_CHECK_EQ(d->task_id, 7U);
    ZD_CHECK_EQ(d->process_id, 42U);
    ZD_CHECK(d->irq_depth == 1U && d->lock_depth == 2U);
}

static void test_cr_register_state(void) {
    struct zd_cr cr;
    const struct zd_cr_dump *d;
    zd_cr_init(&cr);
    cr_make_dump(&cr, ZD_CR_REASON_GENERAL_PROTECTION, 1000);
    ZD_CHECK_OK(zd_cr_set_registers(&cr, 0x7ffe0000ULL, 1, 3));
    d = zd_cr_dump(&cr, 0);
    ZD_CHECK(d != 0);
    ZD_CHECK(d->register_count >= 3U);
    ZD_CHECK_EQ(d->registers[0], 0xdead0000ULL);
    ZD_CHECK_EQ(d->registers[1], 0x401000ULL);
    ZD_CHECK_EQ(d->registers[2], 0x7ffe0000ULL);
    ZD_CHECK_EQ(d->irq_depth, 1U);
    ZD_CHECK_EQ(d->lock_depth, 3U);
}

static void test_cr_stack_trace_where_valid(void) {
    struct zd_cr cr;
    const struct zd_cr_dump *d;
    uint64_t frames[3] = {0x401000ULL, 0x402000ULL, 0x403000ULL};
    zd_cr_init(&cr);
    cr_make_dump(&cr, ZD_CR_REASON_PAGE_FAULT, 1000);
    /* A valid stack trace is recorded. */
    ZD_CHECK_OK(zd_cr_set_stack(&cr, frames, 3, 1));
    d = zd_cr_dump(&cr, 0);
    ZD_CHECK(d != 0);
    ZD_CHECK_EQ(d->stack_valid, 1U);
    ZD_CHECK_EQ(d->stack_frames, 3U);
    ZD_CHECK_EQ(d->stack_trace[2], 0x403000ULL);
    /* Where the stack is not valid, the trace is simply absent (no fault). */
    ZD_CHECK_OK(zd_cr_set_stack(&cr, 0, 0, 0));
    d = zd_cr_dump(&cr, 0);
    ZD_CHECK(d != 0);
    ZD_CHECK_EQ(d->stack_valid, 0U);
    ZD_CHECK_EQ(d->stack_frames, 0U);
}

static void test_cr_scheduler_state(void) {
    struct zd_cr cr;
    const struct zd_cr_dump *d;
    zd_cr_init(&cr);
    cr_make_dump(&cr, ZD_CR_REASON_WATCHDOG, 1000);
    ZD_CHECK_OK(zd_cr_set_scheduler(&cr, 5, 9));
    d = zd_cr_dump(&cr, 0);
    ZD_CHECK(d != 0);
    ZD_CHECK_EQ(d->scheduler_runnable, 5U);
    ZD_CHECK_EQ(d->scheduler_current, 9U);
}

static void test_cr_allocator_state(void) {
    struct zd_cr cr;
    const struct zd_cr_dump *d;
    zd_cr_init(&cr);
    cr_make_dump(&cr, ZD_CR_REASON_PANIC_EXPLICIT, 1000);
    ZD_CHECK_OK(zd_cr_set_allocator(&cr, 4096, 8192, 3, 0));
    d = zd_cr_dump(&cr, 0);
    ZD_CHECK(d != 0);
    ZD_CHECK_EQ(d->allocator_free_bytes, 4096ULL);
    ZD_CHECK_EQ(d->allocator_used_bytes, 8192ULL);
    ZD_CHECK_EQ(d->allocator_fragments, 3U);
    ZD_CHECK_EQ(d->allocator_corrupt, 0U);
    /* Corrupt allocator metadata is flagged in the dump. */
    ZD_CHECK_OK(zd_cr_panic_allocator_corruption(&cr, 2000));
    d = zd_cr_dump(&cr, 1);
    ZD_CHECK(d != 0);
    ZD_CHECK_EQ(d->allocator_corrupt, 1U);
    ZD_CHECK_EQ(d->registers[0] == d->registers[1] ? 1U : 0U, 1U);
}

static void test_cr_recent_fault_context(void) {
    struct zd_cr cr;
    const struct zd_cr_dump *d;
    zd_cr_init(&cr);
    ZD_CHECK_OK(zd_cr_fault_record(&cr, ZD_CR_REASON_PAGE_FAULT, 0x1000, 0x401000,
                                   100, 0, 0, 0));
    ZD_CHECK_OK(zd_cr_fault_record(&cr, ZD_CR_REASON_DOUBLE_FAULT, 0x2000,
                                   0x402000, 200, 1, 1, 0));
    ZD_CHECK_EQ(cr.faults[0].in_use, 1U);
    ZD_CHECK_EQ(cr.faults[1].in_use, 1U);
    ZD_CHECK_EQ(cr.faults[1].sequence, 2ULL);
    ZD_CHECK_EQ(cr.faults[1].address, 0x2000ULL);
    ZD_CHECK_EQ(zd_cr_fault_record(&cr, ZD_CR_REASON_UNKNOWN, 0, 0, 0, 0, 0, 0),
                CR_EINVAL);
    ZD_CHECK_EQ(zd_cr_collect(&cr, 0, 1, 1, "none"), CR_EINVAL);
    d = zd_cr_dump(&cr, 0);
    ZD_CHECK(d == 0); /* the invalid collects were refused, no dump created */
}

static void test_cr_validate_before_parse(void) {
    struct zd_cr cr;
    struct zd_cr_dump d, parsed;
    char blob[CR_BLOB_CAP];
    int len;
    zd_cr_init(&cr);
    cr_make_dump(&cr, ZD_CR_REASON_PAGE_FAULT, 1000);
    d = *zd_cr_dump(&cr, 0);
    ZD_CHECK_OK(zd_cr_validate(&d));
    len = zd_cr_serialize(&d, blob, sizeof(blob));
    ZD_CHECK(len > 0);
    ZD_CHECK_OK(zd_cr_parse(&cr, blob, (uint32_t)len, &parsed));
    ZD_CHECK_EQ(parsed.magic, ZD_CR_MAGIC);
    ZD_CHECK_EQ(parsed.cpu, 2U);
    ZD_CHECK_EQ(parsed.task_id, 7U);
    ZD_CHECK_EQ(parsed.process_id, 42U);
    /* Malformed data is refused and counted; no field is trusted. */
    ZD_CHECK_EQ(parsed.register_count, 0U);
    blob[0] = (char)0;
    ZD_CHECK_EQ(zd_cr_parse(&cr, blob, (uint32_t)len, &parsed), CR_EINVAL);
    ZD_CHECK_EQ(cr.stats.parse_failures, 1U);
    /* Direct validation fails on bad magic, bad version, bad reason, bounds. */
    ZD_CHECK_EQ(zd_cr_validate(0), CR_EINVAL);
    d.magic = 1;
    ZD_CHECK_EQ(zd_cr_validate(&d), CR_EINVAL);
    d = *zd_cr_dump(&cr, 0);
    d.version = 99;
    ZD_CHECK_EQ(zd_cr_validate(&d), CR_EINVAL);
    d = *zd_cr_dump(&cr, 0);
    d.reason_code[0] = 'X';
    d.reason_code[1] = 'X';
    ZD_CHECK_EQ(zd_cr_validate(&d), CR_EINVAL);
    d = *zd_cr_dump(&cr, 0);
    d.register_count = ZD_CR_REG_CAP + 1U;
    ZD_CHECK_EQ(zd_cr_validate(&d), CR_EINVAL);
    d = *zd_cr_dump(&cr, 0);
    d.stack_frames = ZD_CR_STACK_FRAMES + 1U;
    ZD_CHECK_EQ(zd_cr_validate(&d), CR_EINVAL);
    /* Truncated parse data is refused. */
    ZD_CHECK_EQ(zd_cr_parse(&cr, blob, 4, &parsed), CR_EINVAL);
}

static void test_cr_rate_limited_persistence(void) {
    struct zd_cr cr;
    zd_cr_init(&cr);
    cr_make_dump(&cr, ZD_CR_REASON_PAGE_FAULT, 1000);
    ZD_CHECK_OK(zd_cr_persist(&cr, 0, 1000));
    ZD_CHECK_EQ(zd_cr_persisted(&cr), 1U);
    /* Inside the same window, the second crash persists but the third is
     * rate-limited so a crash loop cannot fill the store. */
    cr_make_dump(&cr, ZD_CR_REASON_PAGE_FAULT, 2000);
    ZD_CHECK_OK(zd_cr_persist(&cr, 1, 2000));
    cr_make_dump(&cr, ZD_CR_REASON_PAGE_FAULT, 3000);
    ZD_CHECK_EQ(zd_cr_persist(&cr, 2, 3000), CR_EBUSY);
    ZD_CHECK_EQ(cr.stats.rate_limited, 1U);
    ZD_CHECK_EQ(zd_cr_persisted(&cr), 2U);
    /* After the window elapses, persistence is allowed again. */
    ZD_CHECK_OK(zd_cr_persist(&cr, 2, 3000 + ZD_CR_RATE_WINDOW_NS));
    ZD_CHECK_EQ(zd_cr_persisted(&cr), 3U);
    /* Persisting a non-existent dump is refused. */
    ZD_CHECK_EQ(zd_cr_persist(&cr, ZD_CR_MAX_DUMPS, 0), CR_EINVAL);
    ZD_CHECK_EQ(zd_cr_persist(&cr, 3, 0), CR_ENOENT);
}

static void test_cr_sensitive_data_redaction(void) {
    struct zd_cr cr;
    const struct zd_cr_dump *d;
    zd_cr_init(&cr);
    ZD_CHECK_EQ(zd_cr_redaction_active(&cr), 1);
    cr_make_dump(&cr, ZD_CR_REASON_PANIC_EXPLICIT, 1000);
    ZD_CHECK_OK(zd_cr_set_context(&cr, "login password=hunter2 token=abc123"));
    ZD_CHECK_OK(zd_cr_redact(&cr, 0));
    d = zd_cr_dump(&cr, 0);
    ZD_CHECK(d != 0);
    ZD_CHECK(cr.stats.redactions >= 2U);
    {
        const char *ctx = d->fault_context;
        int i, saw_star = 0, saw_secret = 0;
        for (i = 0; ctx[i]; ++i) {
            if (ctx[i] == '*')
                saw_star = 1;
            if (ctx[i] == 'h' && ctx[i + 1] == 'u' && ctx[i + 2] == 'n')
                saw_secret = 1;
            if (ctx[i] == 'a' && ctx[i + 1] == 'b' && ctx[i + 2] == 'c')
                saw_secret = 1;
        }
        ZD_CHECK_EQ(saw_star, 1);
        ZD_CHECK_EQ(saw_secret, 0);
        ZD_CHECK(ctx[0] == 'l'); /* the surrounding context is preserved */
    }
    /* A dump that ignores redaction policy is refused. */
    cr.static_no_redaction = 1;
    ZD_CHECK_EQ(zd_cr_redaction_active(&cr), 0);
    ZD_CHECK_EQ(zd_cr_redact(&cr, 0), CR_EPERM);
    ZD_CHECK_EQ(zd_cr_redact(&cr, 7), CR_EINVAL);
    ZD_CHECK_EQ(zd_cr_redact(&cr, 1), CR_ENOENT);
}

static void test_cr_dump_retention(void) {
    struct zd_cr cr;
    zd_cr_init(&cr);
    cr_make_dump(&cr, ZD_CR_REASON_PAGE_FAULT, 1000);
    ZD_CHECK_OK(zd_cr_set_retention(&cr, 5000));
    cr_make_dump(&cr, ZD_CR_REASON_PAGE_FAULT, 2000);
    ZD_CHECK_OK(zd_cr_set_retention(&cr, 5000));
    cr_make_dump(&cr, ZD_CR_REASON_PAGE_FAULT, 3000);
    ZD_CHECK_OK(zd_cr_set_retention(&cr, 5000));
    ZD_CHECK_EQ(zd_cr_dump_count(&cr), 3U);
    /* Nothing expires before its retention window. */
    ZD_CHECK_EQ(zd_cr_purge_expired(&cr, 5999), 0U);
    /* The oldest dump expires once its window elapses. */
    ZD_CHECK_EQ(zd_cr_purge_expired(&cr, 6000), 1U);
    ZD_CHECK_EQ(zd_cr_dump_count(&cr), 2U);
    ZD_CHECK_EQ(cr.stats.expired, 1U);
    /* Purging everything leaves no dumps. */
    ZD_CHECK_EQ(zd_cr_purge_expired(&cr, 100000), 2U);
    ZD_CHECK_EQ(zd_cr_dump_count(&cr), 0U);
    ZD_CHECK_EQ(zd_cr_set_retention(&cr, 0), CR_EINVAL);
}

static void test_cr_panic_with_locks_held(void) {
    struct zd_cr cr;
    const struct zd_cr_dump *d;
    zd_cr_init(&cr);
    ZD_CHECK_OK(zd_cr_panic_with_locks(&cr, 3, 1, 5000));
    d = zd_cr_dump(&cr, 0);
    ZD_CHECK(d != 0);
    ZD_CHECK_EQ(d->lock_depth, 3U);
    ZD_CHECK_EQ(d->irq_depth, 1U);
    ZD_CHECK(zd_cr_validate(d) == 0);
    /* A panic with interrupts disabled and no locks is still recorded. */
    ZD_CHECK_OK(zd_cr_panic_with_locks(&cr, 0, 2, 6000));
    d = zd_cr_dump(&cr, 1);
    ZD_CHECK(d != 0);
    ZD_CHECK_EQ(d->irq_depth, 2U);
    ZD_CHECK_EQ(d->lock_depth, 0U);
}

static void test_cr_panic_from_multiple_cpus(void) {
    struct zd_cr cr;
    const struct zd_cr_dump *d;
    zd_cr_init(&cr);
    ZD_CHECK_OK(zd_cr_panic_multicpu(&cr, 0, 1, 7000));
    d = zd_cr_dump(&cr, 0);
    ZD_CHECK(d != 0);
    ZD_CHECK_EQ(d->cpu, 0U);
    ZD_CHECK_EQ(zd_cr_multicpu_count(&cr), 1U);
    /* Both panicking CPUs left their fault records. */
    ZD_CHECK_EQ(cr.faults[0].in_use, 1U);
    ZD_CHECK_EQ(cr.faults[0].cpu, 0U);
    ZD_CHECK_EQ(cr.faults[1].in_use, 1U);
    ZD_CHECK_EQ(cr.faults[1].cpu, 1U);
    /* Two CPUs cannot be the same CPU panicking twice. */
    ZD_CHECK_EQ(zd_cr_panic_multicpu(&cr, 2, 2, 8000), CR_EINVAL);
    ZD_CHECK_EQ(zd_cr_multicpu_count(&cr), 1U);
}

void zd_test_crashreport_suite(void) {
    ZD_RUN(test_cr_panic_reason_codes);
    ZD_RUN(test_cr_cpu_task_process_ids);
    ZD_RUN(test_cr_register_state);
    ZD_RUN(test_cr_stack_trace_where_valid);
    ZD_RUN(test_cr_scheduler_state);
    ZD_RUN(test_cr_allocator_state);
    ZD_RUN(test_cr_recent_fault_context);
    ZD_RUN(test_cr_validate_before_parse);
    ZD_RUN(test_cr_rate_limited_persistence);
    ZD_RUN(test_cr_sensitive_data_redaction);
    ZD_RUN(test_cr_dump_retention);
    ZD_RUN(test_cr_panic_with_locks_held);
    ZD_RUN(test_cr_panic_from_multiple_cpus);
}
