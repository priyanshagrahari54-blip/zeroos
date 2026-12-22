/*
 * ZEROOS standalone recovery boot core (pure, host-testable).
 *
 * Parses the Multiboot2 command line that the GRUB `ZEROOS recovery` menu
 * entry passes and turns it into a recovery request. No allocation, no kernel
 * services: the kernel glue (kernel/recovery_boot.c) decides what to do with
 * the result. See kernel/recovery_boot_core.h for the token grammar.
 */
#include "recovery_boot_core.h"

static int rb_is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static int rb_starts_with(const char *token, uint64_t token_length,
                          const char *prefix) {
    uint64_t i = 0;
    while (prefix[i]) {
        if (i >= token_length || token[i] != prefix[i])
            return 0;
        ++i;
    }
    return 1;
}

static uint64_t rb_strlen(const char *text) {
    uint64_t length = 0;
    while (text && text[length])
        ++length;
    return length;
}

/* Parse `text` as one zeroos_recovery* token. The literal length is computed
 * at run time so the constants below cannot drift from their spelling. */
static int rb_flag_value(const char *value, uint64_t length) {
    if (length == 1 && value[0] == '1')
        return 1;
    if (length == 1 && value[0] == '0')
        return 0;
    return -1;
}

void zeroos_recovery_parse(const char *cmdline, uint64_t length,
                           struct zeroos_recovery_request *request) {
    uint64_t index = 0;

    if (!request)
        return;
    request->recovery = 0;
    request->poweroff = 0;
    request->repair = 0;
    request->reserved = 0;
    if (!cmdline)
        return;

    while (index < length) {
        uint64_t start;
        uint64_t end;
        uint64_t token_length;
        int value;

        while (index < length && rb_is_space(cmdline[index]))
            ++index;
        start = index;
        while (index < length && !rb_is_space(cmdline[index]))
            ++index;
        end = index;
        if (end == start)
            break;
        token_length = end - start;

        if (rb_starts_with(cmdline + start, token_length,
                           ZEROOS_RECOVERY_POWEROFF_TOKEN)) {
            uint64_t prefix = (uint64_t)sizeof(ZEROOS_RECOVERY_POWEROFF_TOKEN) - 1ULL;
            value = rb_flag_value(cmdline + start + prefix,
                                  token_length > prefix ? token_length - prefix : 0);
            if (value >= 0)
                request->poweroff = (uint8_t)value;
        } else if (rb_starts_with(cmdline + start, token_length,
                                  ZEROOS_RECOVERY_REPAIR_TOKEN)) {
            uint64_t prefix = (uint64_t)sizeof(ZEROOS_RECOVERY_REPAIR_TOKEN) - 1ULL;
            value = rb_flag_value(cmdline + start + prefix,
                                  token_length > prefix ? token_length - prefix : 0);
            if (value >= 0)
                request->repair = (uint8_t)value;
        } else if (rb_starts_with(cmdline + start, token_length,
                                  ZEROOS_RECOVERY_TOKEN)) {
            uint64_t prefix = (uint64_t)sizeof(ZEROOS_RECOVERY_TOKEN) - 1ULL;
            value = rb_flag_value(cmdline + start + prefix,
                                  token_length > prefix ? token_length - prefix : 0);
            if (value >= 0)
                request->recovery = (uint8_t)value;
        }
    }
    /* A poweroff or repair request without `zeroos.recovery=1` is not a
     * recovery boot: fail closed to the normal desktop. */
    if (!request->recovery) {
        request->poweroff = 0;
        request->repair = 0;
    }
}

int zeroos_recovery_requested(const char *cmdline, uint64_t length) {
    struct zeroos_recovery_request request;
    zeroos_recovery_parse(cmdline, length, &request);
    return request.recovery != 0;
}

const char *zeroos_recovery_start_marker(void) {
    return "ZEROOS: recovery boot started (standalone; desktop not started).";
}

const char *zeroos_recovery_fsck_clean_marker(void) {
    return "ZEROOS: recovery fsck clean:";
}

const char *zeroos_recovery_fsck_repaired_marker(void) {
    return "ZEROOS: recovery fsck repaired:";
}

const char *zeroos_recovery_fsck_unrepairable_marker(void) {
    return "ZEROOS: recovery fsck unrepairable:";
}

const char *zeroos_recovery_no_media_marker(void) {
    return "ZEROOS: recovery: no ZJFS partition found.";
}

const char *zeroos_recovery_complete_marker(void) {
    return "ZEROOS: recovery boot complete.";
}

int zeroos_recovery_check_outcome(int check_rc,
                                  const struct zeroos_recovery_check_summary *report) {
    if (check_rc != 0 || !report)
        return ZEROOS_RECOVERY_FSCK_UNREPAIRABLE;
    if (report->fatal != 0)
        return ZEROOS_RECOVERY_FSCK_UNREPAIRABLE;
    if (report->leaked_blocks != 0 || report->leaked_inodes != 0 ||
        report->link_errors != 0 || report->counter_errors != 0 ||
        report->structure_errors != 0 || report->checksum_errors != 0) {
        /* Findings exist: only an actual repair makes the label "repaired".
         * A check-only pass (or a repair pass that fixed nothing) leaves the
         * defects in place and must never be reported as clean. */
        return report->repaired != 0 ? ZEROOS_RECOVERY_FSCK_REPAIRED
                                     : ZEROOS_RECOVERY_FSCK_UNREPAIRABLE;
    }
    if (report->repaired != 0)
        return ZEROOS_RECOVERY_FSCK_REPAIRED;
    return ZEROOS_RECOVERY_FSCK_CLEAN;
}

static int rb_parse_literal(const char *text, struct zeroos_recovery_request *request) {
    zeroos_recovery_parse(text, rb_strlen(text), request);
    return 0;
}

int zeroos_recovery_core_self_test(void) {
    struct zeroos_recovery_request request;
    struct zeroos_recovery_check_summary report;

    /* Default: no command line at all is a normal desktop boot. */
    zeroos_recovery_parse(0, 0, &request);
    if (request.recovery || request.poweroff || request.repair)
        return -1;
    (void)rb_parse_literal("", &request);
    if (request.recovery || request.poweroff || request.repair)
        return -1;
    if (zeroos_recovery_requested("", 0))
        return -1;

    /* The GRUB recovery entry token. */
    (void)rb_parse_literal(ZEROOS_RECOVERY_TOKEN "1", &request);
    if (!request.recovery || request.poweroff || request.repair)
        return -1;
    (void)rb_parse_literal("quiet " ZEROOS_RECOVERY_TOKEN "1", &request);
    if (!request.recovery)
        return -1;
    if (!zeroos_recovery_requested("quiet " ZEROOS_RECOVERY_TOKEN "1",
                                   rb_strlen("quiet " ZEROOS_RECOVERY_TOKEN "1")))
        return -1;

    /* Multiple tokens, tabs and trailing spaces. */
    (void)rb_parse_literal(" " ZEROOS_RECOVERY_TOKEN "1\t"
                           ZEROOS_RECOVERY_POWEROFF_TOKEN "1 "
                           ZEROOS_RECOVERY_REPAIR_TOKEN "0 ", &request);
    if (!request.recovery || !request.poweroff || request.repair)
        return -1;

    /* Repair is opt-in; poweroff is opt-in. */
    (void)rb_parse_literal(ZEROOS_RECOVERY_TOKEN "1 "
                           ZEROOS_RECOVERY_REPAIR_TOKEN "1", &request);
    if (!request.recovery || request.poweroff || !request.repair)
        return -1;
    (void)rb_parse_literal(ZEROOS_RECOVERY_TOKEN "1 "
                           ZEROOS_RECOVERY_POWEROFF_TOKEN "1", &request);
    if (!request.recovery || !request.poweroff || request.repair)
        return -1;

    /* Malformed values and unknown tokens are ignored. */
    (void)rb_parse_literal(ZEROOS_RECOVERY_TOKEN "2 "
                           ZEROOS_RECOVERY_POWEROFF_TOKEN "yes "
                           "zeroos.recoveryx=1 recovery=1", &request);
    if (request.recovery || request.poweroff || request.repair)
        return -1;

    /* `zeroos.recovery=0` explicitly disables recovery. */
    (void)rb_parse_literal(ZEROOS_RECOVERY_TOKEN "0 "
                           ZEROOS_RECOVERY_POWEROFF_TOKEN "1", &request);
    if (request.recovery || request.poweroff || request.repair)
        return -1;

    /* Poweroff/repair without recovery=1 fail closed to a normal boot. */
    (void)rb_parse_literal(ZEROOS_RECOVERY_POWEROFF_TOKEN "1 "
                           ZEROOS_RECOVERY_REPAIR_TOKEN "1", &request);
    if (request.recovery || request.poweroff || request.repair)
        return -1;

    /* An unterminated token at the very end is still a token. */
    (void)rb_parse_literal("x " ZEROOS_RECOVERY_TOKEN "1", &request);
    if (!request.recovery)
        return -1;

    /* Outcome table. */
    report = (struct zeroos_recovery_check_summary){0};
    if (zeroos_recovery_check_outcome(0, &report) != ZEROOS_RECOVERY_FSCK_CLEAN)
        return -1;
    if (zeroos_recovery_check_outcome(-5, &report) !=
        ZEROOS_RECOVERY_FSCK_UNREPAIRABLE)
        return -1;
    if (zeroos_recovery_check_outcome(0, 0) != ZEROOS_RECOVERY_FSCK_UNREPAIRABLE)
        return -1;
    report.repaired = 2;
    if (zeroos_recovery_check_outcome(0, &report) != ZEROOS_RECOVERY_FSCK_REPAIRED)
        return -1;
    report.repaired = 0;
    report.leaked_blocks = 1;
    /* A finding with nothing repaired (check-only) is not clean. */
    if (zeroos_recovery_check_outcome(0, &report) !=
        ZEROOS_RECOVERY_FSCK_UNREPAIRABLE)
        return -1;
    report.repaired = 1;
    if (zeroos_recovery_check_outcome(0, &report) != ZEROOS_RECOVERY_FSCK_REPAIRED)
        return -1;
    report.repaired = 0;
    report.leaked_blocks = 0;
    report.fatal = 1;
    if (zeroos_recovery_check_outcome(0, &report) !=
        ZEROOS_RECOVERY_FSCK_UNREPAIRABLE)
        return -1;

    /* Markers carry the guest-visible contract words. */
    if (!zeroos_recovery_start_marker()[0] || !zeroos_recovery_complete_marker()[0])
        return -1;
    return 0;
}
