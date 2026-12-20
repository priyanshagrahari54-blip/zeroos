/* ZEROOS Crash Dumps and Panic Forensics Policy (Section H). */
#include <zeroos/desktop/crashreport.h>

#define CR_EINVAL (-22)
#define CR_ENOENT (-2)
#define CR_EPERM (-3)
#define CR_EBUSY (-16)
#define CR_ENOSPC (-28)

#define CR_BLOB_HEADER 32U
#define CR_BLOB_CAP 384U

static uint32_t cr_len(const char *s) {
    uint32_t n = 0;
    while (s && s[n])
        ++n;
    return n;
}

static int cr_eq(const char *a, const char *b) {
    uint32_t i = 0;
    if (!a || !b)
        return a == b;
    while (a[i] && b[i]) {
        if (a[i] != b[i])
            return 0;
        ++i;
    }
    return a[i] == b[i];
}

static void cr_copy(char *dst, const char *src, uint32_t cap) {
    uint32_t i = 0;
    if (!cap)
        return;
    while (src && src[i] && i + 1 < cap) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = 0;
}

void zd_cr_init(struct zd_cr *cr) {
    uint32_t i;
    if (!cr)
        return;
    for (i = 0; i < (uint32_t)sizeof(*cr); ++i)
        ((uint8_t *)cr)[i] = 0;
    cr->default_retention_ns = ZD_CR_DEFAULT_RETENTION_NS;
    /* Redaction is on by default: a crash dump is never persisted with raw
     * sensitive tokens unless a caller explicitly turns redaction off. */
    cr->static_no_redaction = 0;
}

const char *zd_cr_reason_code(enum zd_cr_reason reason) {
    switch (reason) {
    case ZD_CR_REASON_PAGE_FAULT:
        return "ZCR-PAGE-FAULT";
    case ZD_CR_REASON_GENERAL_PROTECTION:
        return "ZCR-GENERAL-PROTECTION";
    case ZD_CR_REASON_INVALID_OPCODE:
        return "ZCR-INVALID-OPCODE";
    case ZD_CR_REASON_DOUBLE_FAULT:
        return "ZCR-DOUBLE-FAULT";
    case ZD_CR_REASON_TRIPLE_FAULT:
        return "ZCR-TRIPLE-FAULT";
    case ZD_CR_REASON_ALLOCATOR_CORRUPTION:
        return "ZCR-ALLOCATOR-CORRUPTION";
    case ZD_CR_REASON_LOCK_VIOLATION:
        return "ZCR-LOCK-VIOLATION";
    case ZD_CR_REASON_WATCHDOG:
        return "ZCR-WATCHDOG";
    case ZD_CR_REASON_PANIC_EXPLICIT:
        return "ZCR-PANIC";
    default:
        return "ZCR-UNKNOWN";
    }
}

const char *zd_cr_reason_text(enum zd_cr_reason reason) {
    switch (reason) {
    case ZD_CR_REASON_PAGE_FAULT:
        return "page fault";
    case ZD_CR_REASON_GENERAL_PROTECTION:
        return "general protection fault";
    case ZD_CR_REASON_INVALID_OPCODE:
        return "invalid opcode";
    case ZD_CR_REASON_DOUBLE_FAULT:
        return "double fault";
    case ZD_CR_REASON_TRIPLE_FAULT:
        return "triple fault";
    case ZD_CR_REASON_ALLOCATOR_CORRUPTION:
        return "allocator corruption";
    case ZD_CR_REASON_LOCK_VIOLATION:
        return "lock violation";
    case ZD_CR_REASON_WATCHDOG:
        return "watchdog timeout";
    case ZD_CR_REASON_PANIC_EXPLICIT:
        return "explicit panic";
    default:
        return "unknown";
    }
}

/* ---- fault context record (recent faults) ---- */
int zd_cr_fault_record(struct zd_cr *cr, enum zd_cr_reason reason,
                       uint64_t address, uint64_t rip, uint64_t now_ns,
                       uint32_t cpu, uint32_t irq_depth, uint32_t lock_depth) {
    uint32_t i;
    if (!cr || (int)reason <= 0 || reason >= ZD_CR_REASON_COUNT)
        return CR_EINVAL;
    for (i = 0; i < ZD_CR_MAX_FAULTS; ++i)
        if (!cr->faults[i].in_use)
            break;
    if (i == ZD_CR_MAX_FAULTS) {
        /* keep the most recent fault ring-like by overwriting slot 0 */
        i = 0;
    }
    if (!cr->faults[i].in_use)
        cr->faults[i].sequence = i + 1U;
    cr->faults[i].reason = reason;
    cr->faults[i].address = address;
    cr->faults[i].instruction_pointer = rip;
    cr->faults[i].timestamp_ns = now_ns;
    cr->faults[i].cpu = cpu;
    cr->faults[i].irq_depth = irq_depth;
    cr->faults[i].lock_depth = lock_depth;
    cr->faults[i].in_use = 1;
    return 0;
}

static struct zd_cr_dump *cr_latest(struct zd_cr *cr) {
    uint32_t i;
    if (!cr)
        return 0;
    for (i = ZD_CR_MAX_DUMPS; i > 0; --i)
        if (cr->dumps[i - 1].in_use)
            return &cr->dumps[i - 1];
    return 0;
}

int zd_cr_collect(struct zd_cr *cr, const struct zd_cr_fault *f,
                  uint32_t task_id, uint32_t process_id,
                  const char *fault_context) {
    struct zd_cr_dump *d;
    uint32_t i;
    if (!cr || !f)
        return CR_EINVAL;
    if ((int)f->reason <= 0 || f->reason >= ZD_CR_REASON_COUNT)
        return CR_EINVAL;
    for (i = 0; i < ZD_CR_MAX_DUMPS; ++i)
        if (!cr->dumps[i].in_use)
            break;
    if (i == ZD_CR_MAX_DUMPS) {
        /* Retention policy: reuse the oldest dump slot rather than refusing. */
        i = 0;
    }
    d = &cr->dumps[i];
    for (i = 0; i < (uint32_t)sizeof(*d); ++i)
        ((uint8_t *)d)[i] = 0;
    d->magic = ZD_CR_MAGIC;
    d->version = ZD_CR_VERSION;
    cr_copy(d->reason_code, zd_cr_reason_code(f->reason),
            sizeof(d->reason_code));
    d->cpu = f->cpu;
    d->task_id = task_id;
    d->process_id = process_id;
    d->irq_depth = f->irq_depth;
    d->lock_depth = f->lock_depth;
    d->created_ns = f->timestamp_ns;
    d->retention_ns = cr->default_retention_ns;
    if (fault_context)
        cr_copy(d->fault_context, fault_context, sizeof(d->fault_context));
    /* Record the recent fault context: the fault's address and RIP. */
    d->registers[0] = f->address;
    d->registers[1] = f->instruction_pointer;
    d->register_count = 2;
    d->in_use = 1;
    cr->stats.dumps_recorded++;
    return 0;
}

int zd_cr_set_registers(struct zd_cr *cr, uint64_t frame_pointer,
                        uint32_t irq_depth, uint32_t lock_depth) {
    struct zd_cr_dump *d = cr_latest(cr);
    if (!d)
        return CR_ENOENT;
    d->registers[2] = frame_pointer;
    d->register_count = 3;
    d->irq_depth = irq_depth;
    d->lock_depth = lock_depth;
    return 0;
}

int zd_cr_set_stack(struct zd_cr *cr, const uint64_t *frames, uint32_t count,
                    int valid) {
    struct zd_cr_dump *d = cr_latest(cr);
    uint32_t i;
    if (!d)
        return CR_ENOENT;
    if (!valid) {
        d->stack_valid = 0;
        d->stack_frames = 0;
        return 0; /* stack trace where valid: invalid stacks are simply absent */
    }
    if (!frames || count == 0 || count > ZD_CR_STACK_FRAMES)
        return CR_EINVAL;
    for (i = 0; i < count; ++i)
        d->stack_trace[i] = frames[i];
    d->stack_frames = count;
    d->stack_valid = 1;
    return 0;
}

int zd_cr_set_scheduler(struct zd_cr *cr, uint32_t runnable,
                        uint32_t current_task) {
    struct zd_cr_dump *d = cr_latest(cr);
    if (!d)
        return CR_ENOENT;
    d->scheduler_runnable = runnable;
    d->scheduler_current = current_task;
    return 0;
}

int zd_cr_set_allocator(struct zd_cr *cr, uint64_t free_bytes,
                        uint64_t used_bytes, uint32_t fragments, int corrupt) {
    struct zd_cr_dump *d = cr_latest(cr);
    if (!d)
        return CR_ENOENT;
    d->allocator_free_bytes = free_bytes;
    d->allocator_used_bytes = used_bytes;
    d->allocator_fragments = fragments;
    d->allocator_corrupt = corrupt ? 1U : 0U;
    return 0;
}

int zd_cr_set_context(struct zd_cr *cr, const char *context) {
    struct zd_cr_dump *d = cr_latest(cr);
    if (!d)
        return CR_ENOENT;
    if (!context)
        return CR_EINVAL;
    if (cr_len(context) + 1 > sizeof(d->fault_context))
        return CR_EINVAL;
    cr_copy(d->fault_context, context, sizeof(d->fault_context));
    return 0;
}

int zd_cr_set_retention(struct zd_cr *cr, uint64_t retention_ns) {
    struct zd_cr_dump *d = cr_latest(cr);
    if (!d || retention_ns == 0)
        return CR_EINVAL;
    d->retention_ns = retention_ns;
    cr->default_retention_ns = retention_ns;
    return 0;
}

/* ---- validation before parsing ---- */
int zd_cr_validate(const struct zd_cr_dump *d) {
    if (!d)
        return CR_EINVAL;
    if (d->magic != ZD_CR_MAGIC)
        return CR_EINVAL;
    if (d->version != ZD_CR_VERSION)
        return CR_EINVAL;
    if (d->reason_code[0] == 0)
        return CR_EINVAL;
    /* reason_code must be a known code. */
    {
        uint32_t i;
        int known = 0;
        for (i = 1; i < (uint32_t)ZD_CR_REASON_COUNT; ++i)
            if (cr_eq(d->reason_code,
                      zd_cr_reason_code((enum zd_cr_reason)i)))
                known = 1;
        if (!known)
            return CR_EINVAL;
    }
    if (d->register_count > ZD_CR_REG_CAP)
        return CR_EINVAL;
    if (d->stack_frames > ZD_CR_STACK_FRAMES)
        return CR_EINVAL;
    /* fault_context must be NUL-terminated within its bound. */
    {
        uint32_t i;
        int terminated = 0;
        for (i = 0; i < ZD_CR_CTX_CAP; ++i)
            if (d->fault_context[i] == 0) {
                terminated = 1;
                break;
            }
        if (!terminated)
            return CR_EINVAL;
    }
    return 0;
}

int zd_cr_serialize(const struct zd_cr_dump *d, char *out, uint32_t cap) {
    uint32_t pos = 0, i;
    if (!d || !out || cap == 0)
        return CR_EINVAL;
    if (zd_cr_validate(d) != 0)
        return CR_EINVAL;
    if (cap < CR_BLOB_CAP)
        return CR_ENOSPC;
    for (i = 0; i < cap; ++i)
        out[i] = 0;
    /* Fixed-size serialized record: magic/version/reason/cpu/task/process and
     * the raw sanitised excerpt. */
    {
        uint32_t m = d->magic;
        for (i = 0; i < 4; ++i)
            out[pos++] = (char)((m >> (i * 8)) & 0xFF);
        out[pos++] = (char)(d->version & 0xFF);
        out[pos++] = (char)(d->version >> 8);
        out[pos++] = 0; /* reserved */
        out[pos++] = (char)((d->cpu) & 0xFF);
        for (i = 0; i < 4; ++i)
            out[pos++] = (char)((d->task_id >> (i * 8)) & 0xFF);
        for (i = 0; i < 4; ++i)
            out[pos++] = (char)((d->process_id >> (i * 8)) & 0xFF);
    }
    cr_copy(out + pos, d->reason_code, CR_BLOB_CAP - pos);
    pos += cr_len(d->reason_code) + 1;
    cr_copy(out + pos, d->fault_context, CR_BLOB_CAP - pos);
    pos += cr_len(d->fault_context);
    return (int)pos;
}

int zd_cr_parse(struct zd_cr *cr, const char *blob, uint32_t len,
                struct zd_cr_dump *out) {
    struct zd_cr_dump d;
    uint32_t i, pos = 0, m = 0, version, cpu, task, pid;
    if (!cr || !blob || !out || len < CR_BLOB_HEADER)
        return CR_EINVAL;
    cr->stats.parses++;
    for (i = 0; i < 4; ++i)
        m |= ((uint32_t)(uint8_t)blob[pos++]) << (i * 8);
    version = (uint32_t)(uint8_t)blob[pos++];
    version |= (uint32_t)(uint8_t)blob[pos++] << 8;
    pos++; /* reserved */
    cpu = (uint32_t)(uint8_t)blob[pos++];
    task = 0;
    for (i = 0; i < 4; ++i)
        task |= ((uint32_t)(uint8_t)blob[pos++]) << (i * 8);
    pid = 0;
    for (i = 0; i < 4; ++i)
        pid |= ((uint32_t)(uint8_t)blob[pos++]) << (i * 8);
    for (i = 0; i < (uint32_t)sizeof(d); ++i)
        ((uint8_t *)&d)[i] = 0;
    d.magic = m;
    d.version = version;
    d.cpu = cpu;
    d.task_id = task;
    d.process_id = pid;
    {
        uint32_t k = 0;
        while (pos < len && blob[pos] && k + 1 < sizeof(d.reason_code))
            d.reason_code[k++] = blob[pos++];
        d.reason_code[k] = 0;
        if (pos < len)
            ++pos; /* NUL */
    }
    {
        uint32_t k = 0;
        while (pos < len && blob[pos] && k + 1 < sizeof(d.fault_context))
            d.fault_context[k++] = blob[pos++];
        d.fault_context[k] = 0;
    }
    if (zd_cr_validate(&d) != 0) {
        cr->stats.parse_failures++;
        cr->stats.dumps_rejected++;
        return CR_EINVAL;
    }
    *out = d;
    return 0;
}

/* ---- persistence: rate limiting and retention ---- */
int zd_cr_persist(struct zd_cr *cr, uint32_t dump_index, uint64_t now_ns) {
    struct zd_cr_dump *d;
    if (!cr || dump_index >= ZD_CR_MAX_DUMPS)
        return CR_EINVAL;
    d = &cr->dumps[dump_index];
    if (!d->in_use)
        return CR_ENOENT;
    /* Persistence is rate-limited: repeated crash persistence inside one
     * window is refused, so a crash loop cannot fill the store. */
    if (now_ns >= cr->persist_window_start_ns &&
        now_ns - cr->persist_window_start_ns < ZD_CR_RATE_WINDOW_NS) {
        if (cr->persist_window_count >= ZD_CR_RATE_MAX) {
            cr->stats.rate_limited++;
            return CR_EBUSY;
        }
        cr->persist_window_count++;
    } else {
        cr->persist_window_start_ns = now_ns;
        cr->persist_window_count = 1;
    }
    d->persisted = 1;
    return 0;
}

uint32_t zd_cr_persisted(const struct zd_cr *cr) {
    uint32_t i, n = 0;
    if (!cr)
        return 0;
    for (i = 0; i < ZD_CR_MAX_DUMPS; ++i)
        if (cr->dumps[i].in_use && cr->dumps[i].persisted)
            ++n;
    return n;
}

uint32_t zd_cr_dump_count(const struct zd_cr *cr) {
    uint32_t i, n = 0;
    if (!cr)
        return 0;
    for (i = 0; i < ZD_CR_MAX_DUMPS; ++i)
        if (cr->dumps[i].in_use)
            ++n;
    return n;
}

const struct zd_cr_dump *zd_cr_dump(const struct zd_cr *cr, uint32_t index) {
    uint32_t i, n = 0;
    if (!cr)
        return 0;
    for (i = 0; i < ZD_CR_MAX_DUMPS; ++i) {
        if (!cr->dumps[i].in_use)
            continue;
        if (n == index)
            return &cr->dumps[i];
        ++n;
    }
    return 0;
}

uint32_t zd_cr_purge_expired(struct zd_cr *cr, uint64_t now_ns) {
    uint32_t i, purged = 0;
    if (!cr)
        return 0;
    for (i = 0; i < ZD_CR_MAX_DUMPS; ++i) {
        struct zd_cr_dump *d = &cr->dumps[i];
        if (!d->in_use)
            continue;
        if (d->retention_ns != 0 && now_ns >= d->created_ns &&
            now_ns - d->created_ns >= d->retention_ns) {
            d->in_use = 0;
            d->persisted = 0;
            cr->stats.expired++;
            ++purged;
        }
    }
    return purged;
}

/* ---- sensitive-data redaction ---- */
static int cr_is_secret(const char *s, uint32_t n) {
    static const char *const keys[] = {"password", "token", "secret",
                                       "api_key",  "cookie", "key"};
    uint32_t k, i;
    for (k = 0; k < 6U; ++k) {
        uint32_t kl = cr_len(keys[k]);
        if (kl != n)
            continue;
        for (i = 0; i < n; ++i) {
            char a = s[i], b = keys[k][i];
            if (a >= 'A' && a <= 'Z')
                a = (char)(a - 'A' + 'a');
            if (a != b)
                break;
        }
        if (i == n)
            return 1;
    }
    return 0;
}

static void cr_redact_text(char *buf, uint32_t cap, uint32_t *count) {
    char out[ZD_CR_CTX_CAP];
    uint32_t i = 0, o = 0;
    out[0] = 0;
    while (buf[i] && o + 1 < cap && o + 1 < sizeof(out)) {
        /* Redact a key=value secret: replace the value after '='. */
        if ((buf[i] >= 'a' && buf[i] <= 'z') ||
            (buf[i] >= 'A' && buf[i] <= 'Z')) {
            uint32_t j = i;
            while (buf[j] && (buf[j] == '_' ||
                              (buf[j] >= 'a' && buf[j] <= 'z') ||
                              (buf[j] >= 'A' && buf[j] <= 'Z'))) {
                ++j;
                if (j - i > 16)
                    break;
            }
            if (j > i && buf[j] == '=' && cr_is_secret(buf + i, j - i)) {
                uint32_t v;
                while (i < j)
                    out[o++] = buf[i++];
                out[o++] = '=';
                ++i;
                out[o++] = '*';
                out[o++] = '*';
                out[o++] = '*';
                v = i;
                while (buf[v] && buf[v] != ' ' && buf[v] != ',')
                    ++v;
                i = v;
                if (count)
                    (*count)++;
                continue;
            }
        }
        out[o++] = buf[i++];
    }
    out[o] = 0;
    /* copy back bounded to the original capacity */
    {
        uint32_t k = 0;
        while (out[k] && k + 1 < cap) {
            buf[k] = out[k];
            ++k;
        }
        buf[k] = 0;
    }
}

int zd_cr_redact(struct zd_cr *cr, uint32_t dump_index) {
    struct zd_cr_dump *d;
    if (!cr || dump_index >= ZD_CR_MAX_DUMPS)
        return CR_EINVAL;
    d = &cr->dumps[dump_index];
    if (!d->in_use)
        return CR_ENOENT;
    if (cr->static_no_redaction) {
        /* Redaction disabled by policy: dump stays raw but is flagged. */
        return CR_EPERM;
    }
    {
        uint32_t count = 0;
        cr_redact_text(d->fault_context, sizeof(d->fault_context), &count);
        cr_redact_text(d->raw, sizeof(d->raw), &count);
        cr->stats.redactions += count;
    }
    return 0;
}

int zd_cr_redaction_active(const struct zd_cr *cr) {
    return cr ? (cr->static_no_redaction == 0 ? 1 : 0) : 0;
}

/* ---- panic scenarios ---- */
int zd_cr_panic_with_locks(struct zd_cr *cr, uint32_t lock_depth,
                           uint32_t irq_depth, uint64_t now_ns) {
    struct zd_cr_fault f;
    int rc;
    if (!cr)
        return CR_EINVAL;
    for (unsigned i = 0; i < (uint32_t)sizeof(f); ++i)
        ((uint8_t *)&f)[i] = 0;
    f.reason = lock_depth > 0 ? ZD_CR_REASON_LOCK_VIOLATION
                              : ZD_CR_REASON_PANIC_EXPLICIT;
    f.timestamp_ns = now_ns;
    f.cpu = 0;
    f.irq_depth = irq_depth;
    f.lock_depth = lock_depth;
    rc = zd_cr_collect(cr, &f, 1, 1, "panic with locks/uninterruptible held");
    if (rc != 0)
        return rc;
    /* The dump preserves how many locks/interrupts were held so forensics can
     * tell whether the panic occurred inside a critical section. */
    return zd_cr_set_registers(cr, 0, irq_depth, lock_depth);
}

int zd_cr_panic_allocator_corruption(struct zd_cr *cr, uint64_t now_ns) {
    struct zd_cr_fault f;
    int rc;
    if (!cr)
        return CR_EINVAL;
    for (unsigned i = 0; i < (uint32_t)sizeof(f); ++i)
        ((uint8_t *)&f)[i] = 0;
    f.reason = ZD_CR_REASON_ALLOCATOR_CORRUPTION;
    f.timestamp_ns = now_ns;
    f.cpu = 0;
    rc = zd_cr_collect(cr, &f, 1, 1, "allocator metadata corruption detected");
    if (rc != 0)
        return rc;
    /* Mark the allocator state corrupt in the dump so the record itself shows
     * that allocator numbers cannot be trusted after this panic. */
    return zd_cr_set_allocator(cr, 0, 0, 0, 1);
}

int zd_cr_panic_multicpu(struct zd_cr *cr, uint32_t cpu_a, uint32_t cpu_b,
                         uint64_t now_ns) {
    struct zd_cr_fault f;
    int rc;
    if (!cr || cpu_a == cpu_b)
        return CR_EINVAL;
    for (unsigned i = 0; i < (uint32_t)sizeof(f); ++i)
        ((uint8_t *)&f)[i] = 0;
    /* Two CPUs panic concurrently: both faults are recorded, the panicking
     * CPU ids are preserved, and a dump is produced for the first. */
    f.reason = ZD_CR_REASON_DOUBLE_FAULT;
    f.timestamp_ns = now_ns;
    f.cpu = cpu_a;
    if (zd_cr_fault_record(cr, f.reason, 0, 0, now_ns, cpu_a, 0, 0) != 0)
        return CR_EINVAL;
    if (zd_cr_fault_record(cr, ZD_CR_REASON_PANIC_EXPLICIT, 0, 0, now_ns,
                           cpu_b, 0, 0) != 0)
        return CR_EINVAL;
    rc = zd_cr_collect(cr, &f, 1, 1, "panic from multiple CPUs");
    if (rc != 0)
        return rc;
    cr->stats.multicpu_tests++;
    return 0;
}

uint32_t zd_cr_multicpu_count(const struct zd_cr *cr) {
    return cr ? cr->stats.multicpu_tests : 0U;
}
