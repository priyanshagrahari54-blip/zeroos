/* Documentation consistency ledger tests (Section AC). */
#include "test_harness.h"
#include <zeroos/desktop/desktop.h>
#include <string.h>

#define DOC_EINVAL (-22)
#define DOC_ENOENT (-2)
#define DOC_EPERM (-3)
#define DOC_EBUSY (-16)
#define DOC_ENOSPC (-28)

static void test_doc_claim_strength(void) {
    static struct zd_docledger d;
    zd_test_current = "doc_claim_strength";
    {
        zd_doc_init(&d);
        /* A fresh claim has no backing evidence: its strength is recorded but
         * it is not supported yet. */
        ZD_CHECK_OK(zd_doc_claim(&d, "scheduler", ZD_DOC_TESTED));
        ZD_CHECK_EQ(zd_doc_claim_supported(&d, "scheduler"), 0);
        ZD_CHECK_EQ(zd_doc_overclaims(&d), 1U);
        /* Backing with tested evidence at the claimed strength supports it. */
        ZD_CHECK_OK(zd_doc_back(&d, "scheduler", ZD_DOC_TESTED,
                                "userspace/desktop/tests/test_invariants.c"));
        ZD_CHECK_EQ(zd_doc_claim_supported(&d, "scheduler"), 1);
        ZD_CHECK_EQ(zd_doc_overclaims(&d), 0U);
        ZD_CHECK_EQ(d.stats.evidence_links, 1U);
        /* Duplicate titles, invalid strengths and missing evidence fail closed. */
        ZD_CHECK_EQ(zd_doc_claim(&d, "scheduler", ZD_DOC_TESTED), DOC_EBUSY);
        ZD_CHECK_EQ(zd_doc_claim(&d, "x", (enum zd_doc_strength)9),
                    DOC_EINVAL);
        ZD_CHECK_EQ(zd_doc_back(&d, "scheduler", ZD_DOC_TESTED, ""),
                    DOC_EINVAL);
        ZD_CHECK_EQ(zd_doc_back(&d, "missing", ZD_DOC_TESTED, "ref"),
                    DOC_ENOENT);
        ZD_CHECK_EQ(zd_doc_back(&d, "scheduler", ZD_DOC_TESTED, 0),
                    DOC_EINVAL);
    }
}

static void test_doc_no_claim_stronger_than_evidence(void) {
    static struct zd_docledger d;
    zd_test_current = "doc_no_claim_stronger_than_evidence";
    {
        zd_doc_init(&d);
        ZD_CHECK_OK(zd_doc_claim(&d, "graphics", ZD_DOC_TESTED));
        /* Evidence at a weaker strength backs only that weaker strength. */
        ZD_CHECK_OK(zd_doc_back(&d, "graphics", ZD_DOC_CLAIMED, "docs/GRAPHICS.md"));
        ZD_CHECK_EQ(zd_doc_claim_supported(&d, "graphics"), 0);
        ZD_CHECK_EQ(zd_doc_overclaims(&d), 1U);
        /* Raising the claim above its backing evidence is refused and counted,
         * never silently applied. */
        ZD_CHECK_EQ(zd_doc_set_strength(&d, "graphics", ZD_DOC_CERTIFIED),
                    DOC_EPERM);
        ZD_CHECK_EQ(d.overclaim_requests, 1U);
        ZD_CHECK_EQ(d.stats.strength_refusals, 1U);
        /* Backing evidence that exceeds the declared claim is refused as an
         * over-claim attempt and clamped to the claim's strength. */
        ZD_CHECK_OK(zd_doc_claim(&d, "gaming", ZD_DOC_CLAIMED));
        ZD_CHECK_EQ(zd_doc_back(&d, "gaming", ZD_DOC_CERTIFIED, "evidence/x"),
                    DOC_EPERM);
        ZD_CHECK_EQ(d.stats.strength_refusals, 2U);
        /* Claimed-only strength is always supportable as a requirement. */
        ZD_CHECK_EQ(zd_doc_claim_supported(&d, "gaming"), 1);
        ZD_CHECK_EQ(zd_doc_overclaims(&d), 1U);
        /* Unsupported is a valid claim strength and is not an over-claim. */
        ZD_CHECK_OK(zd_doc_claim(&d, "usb4", ZD_DOC_UNSUPPORTED));
        ZD_CHECK_EQ(zd_doc_claim_supported(&d, "usb4"), 1);
        ZD_CHECK_EQ(zd_doc_overclaims(&d), 1U);
        /* Unknown titles never claim support. */
        ZD_CHECK_EQ(zd_doc_claim_supported(&d, "missing"), 0);
        ZD_CHECK_EQ(zd_doc_set_strength(&d, "missing", ZD_DOC_TESTED),
                    DOC_ENOENT);
    }
}

static void test_doc_architecture_code_agreement(void) {
    static struct zd_docledger d;
    zd_test_current = "doc_architecture_code_agreement";
    {
        zd_doc_init(&d);
        /* Roadmap stage recorded as a pair: document stage vs code stage. */
        ZD_CHECK_OK(zd_doc_roadmap(&d, 10, 10));
        ZD_CHECK_EQ(zd_doc_roadmap_agrees(&d), 1);
        ZD_CHECK_EQ(zd_doc_consistent(&d), 1);
        /* Architecture/code disagreement makes the document inconsistent. */
        ZD_CHECK_OK(zd_doc_roadmap(&d, 9, 10));
        ZD_CHECK_EQ(zd_doc_roadmap_agrees(&d), 0);
        ZD_CHECK_EQ(zd_doc_consistent(&d), 0);
        ZD_CHECK_OK(zd_doc_roadmap(&d, 10, 10));
        ZD_CHECK_EQ(zd_doc_consistent(&d), 1);
        ZD_CHECK_EQ(zd_doc_roadmap(0, 1, 1), DOC_EINVAL);
        ZD_CHECK_EQ(zd_doc_roadmap_agrees(0), 0);
        ZD_CHECK_EQ(zd_doc_consistent(0), 0);
    }
}

static void test_doc_hardware_tested_devices(void) {
    static struct zd_docledger d;
    zd_test_current = "doc_hardware_tested_devices";
    {
        zd_doc_init(&d);
        ZD_CHECK_EQ(zd_doc_tested_devices(&d), 0U);
        /* The hardware document lists tested devices with what tested them,
         * and untested devices are tracked separately (not counted tested). */
        ZD_CHECK_OK(zd_doc_device(&d, "virtio-net", "qemu q35", 1));
        ZD_CHECK_OK(zd_doc_device(&d, "ahci", "qemu q35", 1));
        ZD_CHECK_OK(zd_doc_device(&d, "nvme", "not on test bench", 0));
        ZD_CHECK_EQ(zd_doc_tested_devices(&d), 2U);
        /* Re-registering a device updates its tested state, no duplicate. */
        ZD_CHECK_OK(zd_doc_device(&d, "nvme", "qemu q35", 1));
        ZD_CHECK_EQ(zd_doc_tested_devices(&d), 3U);
        ZD_CHECK_EQ(zd_doc_device(&d, "", "qemu", 1), DOC_EINVAL);
        ZD_CHECK_EQ(zd_doc_device(&d, "usb", "", 1), DOC_EINVAL);
    }
}

static void test_doc_requirements_vs_certification(void) {
    static struct zd_docledger d;
    zd_test_current = "doc_requirements_vs_certification";
    {
        zd_doc_init(&d);
        /* A requirement is not certification evidence, and a certification
         * item is not a bare requirement: they are separate classes. */
        ZD_CHECK_OK(zd_doc_claim(&d, "req.boot", ZD_DOC_CLAIMED));
        ZD_CHECK_OK(zd_doc_mark_requirement(&d, "req.boot"));
        ZD_CHECK_OK(zd_doc_claim(&d, "cert.boot", ZD_DOC_CERTIFIED));
        ZD_CHECK_OK(zd_doc_mark_certification(&d, "cert.boot"));
        ZD_CHECK_EQ(zd_doc_requirement_items(&d), 1U);
        ZD_CHECK_EQ(zd_doc_certification_items(&d), 1U);
        ZD_CHECK_EQ(zd_doc_mark_certification(&d, "req.boot"), DOC_EBUSY);
        ZD_CHECK_EQ(zd_doc_mark_requirement(&d, "cert.boot"), DOC_EBUSY);
        /* A requirement never counts as a linked certification item. */
        ZD_CHECK_EQ(zd_doc_certification_linked(&d, "req.boot"), 0);
        /* A certification item needs its linked evidence at certified
         * strength and a non-empty evidence reference. */
        ZD_CHECK_EQ(zd_doc_certification_linked(&d, "cert.boot"), 0);
        ZD_CHECK_OK(zd_doc_back(&d, "cert.boot", ZD_DOC_TESTED, "run/50595736989"));
        ZD_CHECK_EQ(zd_doc_certification_linked(&d, "cert.boot"), 0);
        ZD_CHECK_OK(zd_doc_back(&d, "cert.boot", ZD_DOC_CERTIFIED,
                                "run/50595736989"));
        ZD_CHECK_EQ(zd_doc_certification_linked(&d, "cert.boot"), 1);
        ZD_CHECK_EQ(zd_doc_mark_requirement(&d, "missing"), DOC_ENOENT);
        ZD_CHECK_EQ(zd_doc_mark_certification(&d, "missing"), DOC_ENOENT);
        ZD_CHECK_EQ(zd_doc_requirement_items(0), 0U);
        ZD_CHECK_EQ(zd_doc_certification_items(0), 0U);
    }
}

static void test_doc_perf_numbers_have_context(void) {
    static struct zd_docledger d;
    zd_test_current = "doc_perf_numbers_have_context";
    {
        zd_doc_init(&d);
        /* A performance number without workload/hardware/configuration is
         * refused rather than recorded bare. */
        ZD_CHECK_EQ(zd_doc_perf(&d, "fps", 60, "", "qemu", "1024x768"),
                    DOC_EINVAL);
        ZD_CHECK_EQ(zd_doc_perf(&d, "fps", 60, "desktop idle", "", "1024x768"),
                    DOC_EINVAL);
        ZD_CHECK_EQ(zd_doc_perf(&d, "fps", 60, "desktop idle", "qemu", ""),
                    DOC_EINVAL);
        ZD_CHECK_EQ(zd_doc_perf(&d, "fps", 60, 0, "qemu", "1024x768"),
                    DOC_EINVAL);
        ZD_CHECK_EQ(zd_doc_perf(&d, "", 60, "w", "h", "c"), DOC_EINVAL);
        ZD_CHECK_EQ(zd_doc_perf_complete(&d), 0U);
        ZD_CHECK_OK(zd_doc_perf(&d, "fps", 60, "desktop idle", "qemu q35",
                                "1024x768, 60 Hz"));
        ZD_CHECK_OK(zd_doc_perf(&d, "boot_ms", 1800, "cold boot", "qemu q35",
                                "4 GiB, iso"));
        ZD_CHECK_EQ(zd_doc_perf_complete(&d), 2U);
        ZD_CHECK_EQ(zd_doc_consistent(&d), 1);
        ZD_CHECK_EQ(zd_doc_perf_complete(0), 0U);
    }
}

static void test_doc_compat_versioned_matrix(void) {
    static struct zd_docledger d;
    zd_test_current = "doc_compat_versioned_matrix";
    {
        zd_doc_init(&d);
        /* Compatibility claims carry a versioned matrix reference. */
        ZD_CHECK_OK(zd_doc_compat_register(&d, "win32", "nt6.1+, win10",
                                           "RUNTIME_COMPAT_POLICY.md"));
        ZD_CHECK_EQ(zd_doc_compat_versioned(&d, "win32"), 1);
        ZD_CHECK_EQ(zd_doc_compat_versioned(&d, "missing"), 0);
        /* A compatibility claim without any version marker is not versioned
         * and makes the document inconsistent. */
        ZD_CHECK_OK(zd_doc_compat_register(&d, "android", "all apps",
                                           "RUNTIME_COMPAT_POLICY.md"));
        ZD_CHECK_EQ(zd_doc_compat_versioned(&d, "android"), 0);
        ZD_CHECK_EQ(zd_doc_consistent(&d), 0);
        ZD_CHECK_OK(zd_doc_compat_register(&d, "posix", "2017", "POSIX.md"));
        ZD_CHECK_EQ(zd_doc_compat_versioned(&d, "posix"), 1);
        ZD_CHECK_EQ(zd_doc_compat_register(&d, "posix", "2017", ""),
                    DOC_EINVAL);
        ZD_CHECK_EQ(zd_doc_compat_register(&d, "win32", "x", "y"), DOC_EBUSY);
        ZD_CHECK_EQ(zd_doc_compat_register(&d, "", "1", "y"), DOC_EINVAL);
    }
}

static void test_doc_security_limitations_explicit(void) {
    static struct zd_docledger d;
    zd_test_current = "doc_security_limitations_explicit";
    {
        zd_doc_init(&d);
        ZD_CHECK_EQ(zd_doc_security_limitations(&d), 0U);
        /* Security limitations are explicit, enumerated entries. */
        ZD_CHECK_OK(zd_doc_security_limitation(&d));
        ZD_CHECK_OK(zd_doc_security_limitation(&d));
        ZD_CHECK_EQ(zd_doc_security_limitations(&d), 2U);
        ZD_CHECK_EQ(zd_doc_security_limitation(0), DOC_EINVAL);
        ZD_CHECK_EQ(zd_doc_security_limitations(0), 0U);
    }
}

static void test_doc_unsupported_features_listed(void) {
    static struct zd_docledger d;
    zd_test_current = "doc_unsupported_features_listed";
    {
        zd_doc_init(&d);
        /* Unsupported features are explicitly listed as unsupported. */
        ZD_CHECK_OK(zd_doc_unsupported(&d, "usb-passthrough"));
        ZD_CHECK_OK(zd_doc_unsupported(&d, "gpu-compute"));
        ZD_CHECK_EQ(d.unsupported_listed, 2U);
        ZD_CHECK_EQ(d.unsupported_strength_violations, 0U);
        /* A feature listed as unsupported cannot also be claimed stronger:
         * the contradiction is a violation and is refused. */
        ZD_CHECK_OK(zd_doc_claim(&d, "nvidia-driver", ZD_DOC_TESTED));
        ZD_CHECK_EQ(zd_doc_unsupported(&d, "nvidia-driver"), DOC_EPERM);
        ZD_CHECK_EQ(d.unsupported_strength_violations, 1U);
        ZD_CHECK_EQ(zd_doc_unsupported(&d, ""), DOC_EINVAL);
        /* Re-listing an already-unsupported feature is idempotent. */
        ZD_CHECK_OK(zd_doc_unsupported(&d, "gpu-compute"));
        ZD_CHECK_EQ(d.unsupported_listed, 3U);
    }
}

static void test_doc_retired_designs_historical(void) {
    static struct zd_docledger d;
    zd_test_current = "doc_retired_designs_historical";
    {
        zd_doc_init(&d);
        /* Retired designs are marked historical with their replacement named,
         * never silently rewritten away. */
        ZD_CHECK_OK(zd_doc_retire(&d, "monolithic-ui", "compositor"));
        ZD_CHECK_EQ(zd_doc_retired_is_historical(&d, "monolithic-ui"), 1);
        ZD_CHECK_EQ(d.stats.retired_marked, 1U);
        ZD_CHECK_EQ(zd_doc_retire(&d, "monolithic-ui", "compositor"),
                    DOC_EBUSY);
        ZD_CHECK_EQ(zd_doc_retire(&d, "x", ""), DOC_EINVAL);
        ZD_CHECK_EQ(zd_doc_retire(&d, "", "y"), DOC_EINVAL);
        ZD_CHECK_EQ(zd_doc_retired_is_historical(&d, "missing"), 0);
        ZD_CHECK_EQ(zd_doc_retired_is_historical(0, "x"), 0);
    }
}

static void test_doc_whole_consistency(void) {
    static struct zd_docledger d;
    zd_test_current = "doc_whole_consistency";
    {
        zd_doc_init(&d);
        /* A fully consistent document: agreeing stage, supported claims,
         * linked certification, complete perf, versioned compat. */
        ZD_CHECK_OK(zd_doc_roadmap(&d, 10, 10));
        ZD_CHECK_OK(zd_doc_claim(&d, "scheduler", ZD_DOC_TESTED));
        ZD_CHECK_OK(zd_doc_back(&d, "scheduler", ZD_DOC_TESTED,
                                "test_invariants.c"));
        ZD_CHECK_OK(zd_doc_claim(&d, "boot", ZD_DOC_CERTIFIED));
        ZD_CHECK_OK(zd_doc_mark_certification(&d, "boot"));
        ZD_CHECK_OK(zd_doc_back(&d, "boot", ZD_DOC_CERTIFIED,
                                "run/50595736989"));
        ZD_CHECK_OK(zd_doc_perf(&d, "fps", 60, "idle", "qemu", "1024x768"));
        ZD_CHECK_OK(zd_doc_compat_register(&d, "win32", "nt6.1", "doc.md"));
        ZD_CHECK_OK(zd_doc_device(&d, "virtio-net", "qemu", 1));
        ZD_CHECK_EQ(zd_doc_consistent(&d), 1);
        ZD_CHECK_EQ(zd_doc_overclaims(&d), 0U);
        /* Any over-claim, missing evidence link, incomplete perf or
         * unversioned compatibility entry makes the whole document fail. */
        ZD_CHECK_OK(zd_doc_claim(&d, "unbacked", ZD_DOC_TESTED));
        ZD_CHECK_EQ(zd_doc_consistent(&d), 0);
        ZD_CHECK_OK(zd_doc_back(&d, "unbacked", ZD_DOC_TESTED, "evidence"));
        ZD_CHECK_EQ(zd_doc_consistent(&d), 1);
        ZD_CHECK_OK(zd_doc_compat_register(&d, "loose", "none", "doc.md"));
        ZD_CHECK_EQ(zd_doc_consistent(&d), 0);
    }
}

void zd_test_docledger_suite(void) {
    printf(" suite: documentation-consistency\n");
    ZD_RUN(test_doc_claim_strength);
    ZD_RUN(test_doc_no_claim_stronger_than_evidence);
    ZD_RUN(test_doc_architecture_code_agreement);
    ZD_RUN(test_doc_hardware_tested_devices);
    ZD_RUN(test_doc_requirements_vs_certification);
    ZD_RUN(test_doc_perf_numbers_have_context);
    ZD_RUN(test_doc_compat_versioned_matrix);
    ZD_RUN(test_doc_security_limitations_explicit);
    ZD_RUN(test_doc_unsupported_features_listed);
    ZD_RUN(test_doc_retired_designs_historical);
    ZD_RUN(test_doc_whole_consistency);
}
