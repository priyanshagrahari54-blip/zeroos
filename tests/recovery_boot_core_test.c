/*
 * Host tests for the standalone recovery boot core
 * (kernel/recovery_boot_core.c).
 *
 * Covers the published contract: the fail-closed default (no command line ->
 * normal desktop boot), the GRUB recovery token, the optional poweroff and
 * repair tokens, malformed/unknown token rejection, unterminated final
 * tokens, the fsck outcome table, and the guest-visible milestone wording
 * that the boot gate and the stage-6 cert depend on.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "recovery_boot_core.h"

static int checks;

static void check(int condition, const char *what) {
    ++checks;
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", what);
        assert(condition);
    }
}

static struct zeroos_recovery_request parse(const char *text) {
    struct zeroos_recovery_request request;
    memset(&request, 0xaa, sizeof(request));
    zeroos_recovery_parse(text, text ? (uint64_t)strlen(text) : 0, &request);
    return request;
}

int main(void) {
    struct zeroos_recovery_request request;
    struct zeroos_recovery_check_summary report;

    check(zeroos_recovery_core_self_test() == 0, "published core self-test");

    /* NULL command line and NULL request are both fail-closed. */
    zeroos_recovery_parse(0, 0, 0);
    request = parse(0);
    check(request.recovery == 0 && request.poweroff == 0 &&
          request.repair == 0, "NULL command line is a normal boot");
    request = parse("");
    check(request.recovery == 0 && request.poweroff == 0 &&
          request.repair == 0, "empty command line is a normal boot");
    check(zeroos_recovery_requested(0, 0) == 0, "NULL command line not recovery");
    check(zeroos_recovery_requested("", 0) == 0, "empty command line not recovery");

    /* The GRUB recovery menu-entry token. */
    request = parse("zeroos.recovery=1");
    check(request.recovery == 1 && request.poweroff == 0 &&
          request.repair == 0, "zeroos.recovery=1 enters recovery");
    check(zeroos_recovery_requested("zeroos.recovery=1",
                                    (uint64_t)strlen("zeroos.recovery=1")) == 1,
          "recovery requested predicate agrees");
    request = parse("quiet\tsplash zeroos.recovery=1");
    check(request.recovery == 1, "recovery token among others");

    /* Optional tokens. */
    request = parse("zeroos.recovery=1 zeroos.recovery.poweroff=1");
    check(request.recovery == 1 && request.poweroff == 1,
          "poweroff token recognised");
    request = parse("zeroos.recovery=1 zeroos.recovery.repair=1");
    check(request.recovery == 1 && request.repair == 1,
          "repair token recognised");
    request = parse("zeroos.recovery=1 zeroos.recovery.repair=0 "
                    "zeroos.recovery.poweroff=0");
    check(request.recovery == 1 && request.repair == 0 &&
          request.poweroff == 0, "explicit zero values accepted");

    /* Explicit disable. */
    request = parse("zeroos.recovery=0 zeroos.recovery.poweroff=1");
    check(request.recovery == 0 && request.poweroff == 0 &&
          request.repair == 0, "zeroos.recovery=0 disables recovery");

    /* Length-bounded scan: the same buffer with a shorter length is inert. */
    zeroos_recovery_parse("xx zeroos.recovery=1", 2, &request);
    check(request.recovery == 0, "scan respects the supplied length");
    zeroos_recovery_parse("xx zeroos.recovery=1", 2 + 1 + 17, &request);
    check(request.recovery == 1, "unterminated final token honoured");

    /* Malformed values are ignored, never treated as truthy. */
    request = parse("zeroos.recovery=2 zeroos.recovery.poweroff=yes "
                    "zeroos.recovery.repair=true");
    check(request.recovery == 0 && request.poweroff == 0 &&
          request.repair == 0, "malformed values ignored");
    request = parse("zeroos.recovery= zeroos.recovery=1x "
                    "zeroos.recoveryx=1");
    check(request.recovery == 0, "empty/garbage token values ignored");

    /* Dependent tokens without the master flag fail closed. */
    request = parse("zeroos.recovery.poweroff=1");
    check(request.recovery == 0 && request.poweroff == 0,
          "poweroff without recovery fails closed");
    request = parse("zeroos.recovery.repair=1");
    check(request.recovery == 0 && request.repair == 0,
          "repair without recovery fails closed");

    /* Repeated tokens: the last well-formed value wins. */
    request = parse("zeroos.recovery=1 zeroos.recovery=0");
    check(request.recovery == 0, "later value wins");
    request = parse("zeroos.recovery=0 zeroos.recovery=1");
    check(request.recovery == 1, "later value wins (enabled)");

    /* Outcome table. */
    memset(&report, 0, sizeof(report));
    check(zeroos_recovery_check_outcome(0, &report) ==
          ZEROOS_RECOVERY_FSCK_CLEAN, "clean check outcome");
    check(zeroos_recovery_check_outcome(-1, &report) ==
          ZEROOS_RECOVERY_FSCK_UNREPAIRABLE, "failed check outcome");
    check(zeroos_recovery_check_outcome(0, 0) ==
          ZEROOS_RECOVERY_FSCK_UNREPAIRABLE, "NULL report outcome");
    report.fatal = 1;
    check(zeroos_recovery_check_outcome(0, &report) ==
          ZEROOS_RECOVERY_FSCK_UNREPAIRABLE, "fatal finding outcome");
    report.fatal = 0;
    report.repaired = 1;
    check(zeroos_recovery_check_outcome(0, &report) ==
          ZEROOS_RECOVERY_FSCK_REPAIRED, "repaired outcome");
    report.repaired = 0;
    report.checksum_errors = 3;
    check(zeroos_recovery_check_outcome(0, &report) ==
          ZEROOS_RECOVERY_FSCK_UNREPAIRABLE,
          "check-only findings are never labelled clean or repaired");
    report.repaired = 3;
    check(zeroos_recovery_check_outcome(0, &report) ==
          ZEROOS_RECOVERY_FSCK_REPAIRED, "repaired findings outcome");
    report.repaired = 0;
    report.checksum_errors = 0;
    report.leaked_inodes = 1;
    report.repaired = 1;
    check(zeroos_recovery_check_outcome(0, &report) ==
          ZEROOS_RECOVERY_FSCK_REPAIRED, "leaked inode repaired outcome");
    report.leaked_inodes = 0;
    report.link_errors = 2;
    report.repaired = 2;
    check(zeroos_recovery_check_outcome(0, &report) ==
          ZEROOS_RECOVERY_FSCK_REPAIRED, "link error repaired outcome");
    report.link_errors = 0;
    report.counter_errors = 1;
    report.repaired = 1;
    check(zeroos_recovery_check_outcome(0, &report) ==
          ZEROOS_RECOVERY_FSCK_REPAIRED, "counter error repaired outcome");
    report.counter_errors = 0;
    report.structure_errors = 1;
    report.repaired = 1;
    check(zeroos_recovery_check_outcome(0, &report) ==
          ZEROOS_RECOVERY_FSCK_REPAIRED, "structure error repaired outcome");
    report.structure_errors = 0;
    report.leaked_blocks = 4;
    report.repaired = 4;
    check(zeroos_recovery_check_outcome(0, &report) ==
          ZEROOS_RECOVERY_FSCK_REPAIRED, "leaked block repaired outcome");
    report.repaired = 0;
    check(zeroos_recovery_check_outcome(0, &report) ==
          ZEROOS_RECOVERY_FSCK_UNREPAIRABLE, "leaked block not repaired");

    /* The guest-visible markers are exact literals the gates depend on. */
    check(strcmp(zeroos_recovery_start_marker(),
                 "ZEROOS: recovery boot started (standalone; desktop not started).") == 0,
          "start marker wording");
    check(strcmp(zeroos_recovery_fsck_clean_marker(),
                 "ZEROOS: recovery fsck clean:") == 0, "clean marker wording");
    check(strcmp(zeroos_recovery_fsck_repaired_marker(),
                 "ZEROOS: recovery fsck repaired:") == 0, "repaired marker wording");
    check(strcmp(zeroos_recovery_fsck_unrepairable_marker(),
                 "ZEROOS: recovery fsck unrepairable:") == 0,
          "unrepairable marker wording");
    check(strcmp(zeroos_recovery_no_media_marker(),
                 "ZEROOS: recovery: no ZJFS partition found.") == 0,
          "no-media marker wording");
    check(strcmp(zeroos_recovery_complete_marker(),
                 "ZEROOS: recovery boot complete.") == 0, "complete marker wording");

    printf("recovery-boot-core-test: PASS (%d checks)\n", checks);
    return 0;
}
