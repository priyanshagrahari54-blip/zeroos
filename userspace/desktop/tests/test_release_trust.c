/* Release and supply-chain security policy tests (Section AD). */
#include "test_harness.h"
#include <zeroos/desktop/desktop.h>
#include <string.h>

#define REL_EINVAL (-22)
#define REL_ENOENT (-2)
#define REL_EPERM (-3)
#define REL_EBUSY (-16)
#define REL_ENOSPC (-28)

static void test_rel_signed_artifacts(void) {
    static struct zd_rel r;
    zd_test_current = "rel_signed_artifacts";
    {
        zd_rel_init(&r);
        /* Signing is isolated: configure CI signing and a CI-secret key. */
        ZD_CHECK_OK(zd_rel_ci_signing(&r, 1));
        ZD_CHECK_OK(zd_rel_key_register(&r, "release-ci", "fp-release-1",
                                        ZD_REL_KEY_CI_SECRET));
        ZD_CHECK_OK(zd_rel_sign(&r, "zeroos.iso", "sha256:abc",
                                "abcdef012345", "release-ci", 1));
        ZD_CHECK_EQ(zd_rel_verify_signature(&r, "zeroos.iso"), 1);
        ZD_CHECK_EQ(r.stats.artifacts_signed, 1U);
        /* A signed artifact with a valid signature and known signer verifies;
         * an unsigned or unknown artifact does not. */
        ZD_CHECK_EQ(zd_rel_verify_signature(&r, "unknown.iso"), 0);
        ZD_CHECK_EQ(zd_rel_sign(&r, "zeroos.iso", "", "abcdef", "release-ci",
                                1),
                    REL_EINVAL);
        ZD_CHECK_EQ(zd_rel_sign(&r, "zeroos.iso", "sha256:abc", "abcdef",
                                "release-ci", 0),
                    REL_EINVAL);
        ZD_CHECK_EQ(zd_rel_sign(&r, "x.iso", "h", "d", "unknown-key", 1),
                    REL_EPERM);
        ZD_CHECK(r.stats.signature_refusals >= 1U);
    }
}

static void test_rel_keys_not_in_repo(void) {
    static struct zd_rel r;
    zd_test_current = "rel_keys_not_in_repo";
    {
        zd_rel_init(&r);
        /* Signing keys are never stored in source control. */
        ZD_CHECK_EQ(zd_rel_key_register(&r, "committed-key", "fp",
                                        ZD_REL_KEY_IN_REPO),
                    REL_EPERM);
        ZD_CHECK_EQ(r.stats.key_policy_refusals, 1U);
        ZD_CHECK_EQ(zd_rel_repo_contains_key(&r), 0);
        ZD_CHECK_EQ(zd_rel_key_present(&r, "committed-key"), 0);
        /* Isolated CI secrets and hardware keys are accepted. */
        ZD_CHECK_OK(zd_rel_key_register(&r, "ci", "fp-ci",
                                        ZD_REL_KEY_CI_SECRET));
        ZD_CHECK_OK(zd_rel_key_register(&r, "hsm", "fp-hsm",
                                        ZD_REL_KEY_HARDWARE));
        ZD_CHECK_EQ(zd_rel_key_present(&r, "ci"), 1);
        ZD_CHECK_EQ(zd_rel_key_present(&r, "hsm"), 1);
        ZD_CHECK_EQ(zd_rel_key_present(&r, "missing"), 0);
        ZD_CHECK_EQ(zd_rel_key_register(&r, "ci", "fp2", ZD_REL_KEY_HARDWARE),
                    REL_EBUSY);
        ZD_CHECK_EQ(zd_rel_key_register(&r, "", "fp", ZD_REL_KEY_CI_SECRET),
                    REL_EINVAL);
        ZD_CHECK_EQ(zd_rel_key_register(&r, "k", "", ZD_REL_KEY_CI_SECRET),
                    REL_EINVAL);
    }
}

static void test_rel_ci_signing_isolated(void) {
    static struct zd_rel r;
    zd_test_current = "rel_ci_signing_isolated";
    {
        zd_rel_init(&r);
        ZD_CHECK_OK(zd_rel_key_register(&r, "ci", "fp-ci",
                                        ZD_REL_KEY_CI_SECRET));
        /* Without isolated CI configuration signing is refused. */
        ZD_CHECK_EQ(zd_rel_sign(&r, "a.iso", "h", "d", "ci", 1), REL_EPERM);
        ZD_CHECK_EQ(r.stats.signature_refusals, 1U);
        ZD_CHECK_EQ(zd_rel_ci_signing(&r, 1), 0);
        ZD_CHECK_OK(zd_rel_sign(&r, "a.iso", "h", "d", "ci", 1));
        ZD_CHECK_EQ(r.ci_isolated, 1U);
        /* Turning isolation off refuses further signing. */
        ZD_CHECK_OK(zd_rel_ci_signing(&r, 0));
        ZD_CHECK_EQ(zd_rel_sign(&r, "b.iso", "h", "d", "ci", 1), REL_EPERM);
        ZD_CHECK_EQ(zd_rel_ci_signing(0, 1), REL_EINVAL);
    }
}

static void test_rel_provenance_recorded(void) {
    static struct zd_rel r;
    zd_test_current = "rel_provenance_recorded";
    {
        zd_rel_init(&r);
        ZD_CHECK(zd_rel_provenance(&r) == 0);
        /* Release provenance records the build source reference. */
        ZD_CHECK_OK(zd_rel_record_provenance(&r, "commit:ad9763d"));
        ZD_CHECK(strcmp(zd_rel_provenance(&r), "commit:ad9763d") == 0);
        ZD_CHECK_EQ(zd_rel_record_provenance(&r, ""), REL_EINVAL);
        ZD_CHECK_EQ(zd_rel_record_provenance(&r, 0), REL_EINVAL);
        ZD_CHECK_EQ(zd_rel_record_provenance(0, "x"), REL_EINVAL);
        ZD_CHECK(zd_rel_provenance(0) == 0);
    }
}

static void test_rel_hashes_published(void) {
    static struct zd_rel r;
    zd_test_current = "rel_hashes_published";
    {
        zd_rel_init(&r);
        ZD_CHECK_OK(zd_rel_ci_signing(&r, 1));
        ZD_CHECK_OK(zd_rel_key_register(&r, "ci", "fp", ZD_REL_KEY_CI_SECRET));
        ZD_CHECK_EQ(zd_rel_publish_hash(&r, "missing"), REL_ENOENT);
        ZD_CHECK_OK(zd_rel_sign(&r, "zeroos.iso", "sha256:abc", "deadbeef",
                                "ci", 1));
        ZD_CHECK_EQ(zd_rel_hash_published(&r, "zeroos.iso"), 0);
        /* Publishing the artifact hashes after signing. */
        ZD_CHECK_OK(zd_rel_publish_hash(&r, "zeroos.iso"));
        ZD_CHECK_EQ(zd_rel_hash_published(&r, "zeroos.iso"), 1);
        ZD_CHECK_EQ(r.stats.hashes_published, 1U);
        ZD_CHECK_EQ(zd_rel_hash_published(&r, "missing"), 0);
    }
}

static void test_rel_build_inputs_traceable(void) {
    static struct zd_rel r;
    zd_test_current = "rel_build_inputs_traceable";
    {
        zd_rel_init(&r);
        ZD_CHECK_EQ(zd_rel_input_count(&r), 0U);
        /* With no recorded inputs nothing is traceable. */
        ZD_CHECK_EQ(zd_rel_inputs_traceable(&r), 0);
        /* Every build input is pinned to a version and digest. */
        ZD_CHECK_OK(zd_rel_input_pin(&r, "gcc", "12.2.0", "sha256:1111"));
        ZD_CHECK_OK(zd_rel_input_pin(&r, "python3", "3.11.3", "sha256:2222"));
        ZD_CHECK_EQ(zd_rel_input_count(&r), 2U);
        ZD_CHECK_EQ(zd_rel_inputs_traceable(&r), 1);
        /* Re-pinning updates, not duplicates. */
        ZD_CHECK_OK(zd_rel_input_pin(&r, "gcc", "12.2.0", "sha256:1111"));
        ZD_CHECK_EQ(zd_rel_input_count(&r), 2U);
        ZD_CHECK_EQ(zd_rel_input_pin(&r, "x", "", "d"), REL_EINVAL);
        ZD_CHECK_EQ(zd_rel_input_pin(&r, "x", "1", ""), REL_EINVAL);
        ZD_CHECK_EQ(zd_rel_input_pin(&r, "", "1", "d"), REL_EINVAL);
        ZD_CHECK_EQ(zd_rel_inputs_traceable(0), 0);
    }
}

static void test_rel_compromised_dependency_response(void) {
    static struct zd_rel r;
    zd_test_current = "rel_compromised_dependency_response";
    {
        zd_rel_init(&r);
        ZD_CHECK_OK(zd_rel_ci_signing(&r, 1));
        ZD_CHECK_OK(zd_rel_key_register(&r, "ci", "fp", ZD_REL_KEY_CI_SECRET));
        ZD_CHECK_OK(zd_rel_input_pin(&r, "openssl", "3.0.1", "sha256:aaaa"));
        ZD_CHECK_OK(zd_rel_sign(&r, "zeroos.iso", "sha256:abc", "deadbeef",
                                "ci", 1));
        ZD_CHECK_EQ(zd_rel_verify_signature(&r, "zeroos.iso"), 1);
        /* An advisory is recorded against the compromised component. */
        ZD_CHECK_OK(zd_rel_advisory(&r, "openssl", "CVE-2026-0001"));
        ZD_CHECK_EQ(zd_rel_component_revoked(&r, "openssl"), 0);
        ZD_CHECK_EQ(zd_rel_verify_signature(&r, "zeroos.iso"), 1);
        /* Revoking the component invalidates every artifact built from it. */
        ZD_CHECK_OK(zd_rel_revoke(&r, "openssl", "CVE-2026-0001"));
        ZD_CHECK_EQ(zd_rel_component_revoked(&r, "openssl"), 1);
        ZD_CHECK_EQ(zd_rel_artifact_revoked(&r, "zeroos.iso"), 1);
        ZD_CHECK_EQ(zd_rel_verify_signature(&r, "zeroos.iso"), 0);
        ZD_CHECK_EQ(r.stats.revocations, 1U);
        ZD_CHECK_EQ(zd_rel_revoke(&r, "", "x"), REL_EINVAL);
        ZD_CHECK_EQ(zd_rel_component_revoked(&r, "missing"), 0);
    }
}

static void test_rel_emergency_update_path(void) {
    static struct zd_rel r;
    zd_test_current = "rel_emergency_update_path";
    {
        zd_rel_init(&r);
        ZD_CHECK_EQ(zd_rel_security_epoch(&r), 1U);
        /* A normal update advances the security epoch and rollback floor. */
        ZD_CHECK_OK(zd_rel_accept_update(&r, 3, 0, 0));
        ZD_CHECK_EQ(zd_rel_security_epoch(&r), 3U);
        ZD_CHECK_EQ(r.rollback_floor, 3U);
        /* Rollback protection refuses a downgrade below the floor. */
        ZD_CHECK_EQ(zd_rel_accept_update(&r, 2, 0, 0), REL_EPERM);
        ZD_CHECK_EQ(zd_rel_security_epoch(&r), 3U);
        /* Rollback protection does not prevent emergency recovery: an
         * authorized emergency override is accepted and counted, and does not
         * need an upgrade. */
        ZD_CHECK_EQ(zd_rel_accept_update(&r, 2, 1, ""), REL_EPERM);
        ZD_CHECK_EQ(zd_rel_accept_update(&r, 2, 1, 0), REL_EPERM);
        ZD_CHECK_OK(zd_rel_accept_update(&r, 2, 1, "incident-42"));
        ZD_CHECK_EQ(r.stats.emergency_overrides, 1U);
        ZD_CHECK_EQ(zd_rel_security_epoch(&r), 2U);
        ZD_CHECK_EQ(r.rollback_floor, 2U);
        /* After recovery, protection resumes from the new floor. */
        ZD_CHECK_EQ(zd_rel_accept_update(&r, 1, 0, "x"), REL_EPERM);
        ZD_CHECK_EQ(zd_rel_accept_update(&r, 0, 0, 0), REL_EINVAL);
        ZD_CHECK_EQ(zd_rel_set_epoch(&r, 0), REL_EINVAL);
        ZD_CHECK_OK(zd_rel_set_epoch(&r, 5));
        ZD_CHECK_EQ(zd_rel_security_epoch(&r), 5U);
        ZD_CHECK_EQ(zd_rel_security_epoch(0), 0U);
    }
}

static void test_rel_recovery_image_independent_verify(void) {
    static struct zd_rel r;
    zd_test_current = "rel_recovery_image_independent_verify";
    {
        zd_rel_init(&r);
        ZD_CHECK_OK(zd_rel_key_register(&r, "recovery-ci", "fp-rec",
                                        ZD_REL_KEY_CI_SECRET));
        /* Recovery image must be signed by a registered key. */
        ZD_CHECK_EQ(zd_rel_recovery_register(&r, "digest-rec-1", "unknown"),
                    REL_EPERM);
        ZD_CHECK_OK(zd_rel_recovery_register(&r, "digest-rec-1",
                                             "recovery-ci"));
        /* Independent verification checks the image digest against the
         * expected digest: a mismatch is refused, a match verifies. */
        ZD_CHECK_EQ(zd_rel_recovery_verify(&r, "wrong-digest",
                                           "digest-rec-1"),
                    REL_EPERM);
        ZD_CHECK_EQ(zd_rel_recovery_verify(&r, "digest-rec-1",
                                           "expected-diff"),
                    REL_EPERM);
        ZD_CHECK_OK(zd_rel_recovery_verify(&r, "digest-rec-1",
                                           "digest-rec-1"));
        ZD_CHECK_EQ(r.stats.recovery_verifications, 1U);
        /* A revoked recovery signer invalidates the image verification. */
        ZD_CHECK_OK(zd_rel_revoke(&r, "recovery-ci", "CVE-2026-0002"));
        ZD_CHECK_EQ(zd_rel_recovery_verify(&r, "digest-rec-1",
                                           "digest-rec-1"),
                    REL_EPERM);
        ZD_CHECK_EQ(zd_rel_recovery_register(&r, "", "recovery-ci"),
                    REL_EINVAL);
        ZD_CHECK_EQ(zd_rel_recovery_verify(&r, 0, "x"), REL_EINVAL);
    }
}

static void test_rel_end_to_end_release(void) {
    static struct zd_rel r;
    zd_test_current = "rel_end_to_end_release";
    {
        zd_rel_init(&r);
        /* A complete signed release: isolated CI, pinned inputs, provenance,
         * signed artifact, published hash, verified signature. */
        ZD_CHECK_OK(zd_rel_ci_signing(&r, 1));
        ZD_CHECK_OK(zd_rel_key_register(&r, "release-ci", "fp-rel",
                                        ZD_REL_KEY_CI_SECRET));
        ZD_CHECK_OK(zd_rel_input_pin(&r, "toolchain", "gcc-12.2", "sha256:t"));
        ZD_CHECK_OK(zd_rel_record_provenance(&r, "commit:ad9763d"));
        ZD_CHECK_OK(zd_rel_sign(&r, "zeroos.iso", "sha256:release",
                                "release-digest", "release-ci", 10));
        ZD_CHECK_OK(zd_rel_publish_hash(&r, "zeroos.iso"));
        ZD_CHECK_EQ(zd_rel_verify_signature(&r, "zeroos.iso"), 1);
        ZD_CHECK_EQ(zd_rel_hash_published(&r, "zeroos.iso"), 1);
        ZD_CHECK_EQ(zd_rel_inputs_traceable(&r), 1);
        ZD_CHECK(zd_rel_provenance(&r) != 0);
        ZD_CHECK_EQ(zd_rel_repo_contains_key(&r), 0);
        ZD_CHECK_EQ(zd_rel_accept_update(&r, 10, 0, 0), 0);
        /* Any single missing property breaks the release claim. */
        ZD_CHECK_EQ(zd_rel_sign(&r, "unsigned.iso", "h", "d", "release-ci",
                                10),
                    0);
        ZD_CHECK_EQ(zd_rel_verify_signature(&r, "unsigned.iso"), 1);
        ZD_CHECK_EQ(zd_rel_hash_published(&r, "unsigned.iso"), 0);
    }
}

void zd_test_release_trust_suite(void) {
    printf(" suite: release-supply-chain-security\n");
    ZD_RUN(test_rel_signed_artifacts);
    ZD_RUN(test_rel_keys_not_in_repo);
    ZD_RUN(test_rel_ci_signing_isolated);
    ZD_RUN(test_rel_provenance_recorded);
    ZD_RUN(test_rel_hashes_published);
    ZD_RUN(test_rel_build_inputs_traceable);
    ZD_RUN(test_rel_compromised_dependency_response);
    ZD_RUN(test_rel_emergency_update_path);
    ZD_RUN(test_rel_recovery_image_independent_verify);
    ZD_RUN(test_rel_end_to_end_release);
}
