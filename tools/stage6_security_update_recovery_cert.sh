#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck source=cert_lib.sh
source "$repo_root/tools/cert_lib.sh"

# Build tree to certify; passed by the Makefile so BUILD= overrides are honored.
build_dir="${1:-build}"
kernel_elf="$(cert_resolve_build "$build_dir")/zeroos.elf"

# ---- 1. Enforcement markers in the sources --------------------------------
# Security / update / recovery entry points that must exist in the tree.
require_marker "stage6-security-cert" \
  "$repo_root/kernel" "$repo_root/userspace" -- \
  "net_fw_check_ipv6" \
  "net_fw_check_tcp" \
  "net_fw_check_icmp" \
  "sandbox_enforce_all" \
  "zd_update_verify_payload" \
  "zd_snapshots_bind_update" \
  "zd_vault_unlock" \
  "zd_pkg_install" \
  "zd_pkg_stage" \
  "zd_pkg_commit" \
  "zd_pkg_abort" \
  "zd_pkg_rollback" \
  "zd_pkg_quarantine_lift" \
  "zd_pkg_resolve_deps" \
  "zd_recovery_run_fsck" \
  "zd_recovery_trigger_rollback" \
  "zd_backup_create_job"

# ---- 2. Stage 6 signed-trust surface ---------------------------------------
# Keyed verification, trusted-root provisioning, anti-rollback and the audit
# chain must be present in the verification core and the desktop trust layer.
require_marker "stage6-security-cert" \
  "$repo_root/kernel/verify_core.c" \
  "$repo_root/kernel/verify_core.h" -- \
  "zeroos_ed25519_verify" \
  "zeroos_sha256" \
  "zeroos_sha512" \
  "zeroos_verify_roots_add" \
  "zeroos_verify_roots_revoke" \
  "zeroos_verify_manifest" \
  "zeroos_verify_manifest_digest" \
  "zeroos_verify_state_verify" \
  "zeroos_verify_audit_append" \
  "zeroos_verify_audit_verify" \
  "ZEROOS-MANIFEST-v1" \
  "ZEROOS-STATE-v1"

require_marker "stage6-security-cert" \
  "$repo_root/userspace/desktop/src/trust.c" \
  "$repo_root/userspace/desktop/include/zeroos/desktop/trust.h" -- \
  "zd_trust_provision_root" \
  "zd_trust_revoke_root" \
  "zd_trust_rotate_root" \
  "zd_trust_verify_package_ref" \
  "zd_trust_verify_update_ref" \
  "zd_trust_adopt_state_anchor" \
  "zd_trust_audit_verify" \
  "zd_trust_accepted_sequence"

# Signed enforcement must be wired into the package manager and the update
# pipeline, not merely available as library functions.
require_marker "stage6-security-cert" \
  "$repo_root/userspace/desktop/src/package.c" -- \
  "zd_pkg_install_signed" \
  "zd_pkg_upgrade_signed" \
  "zd_pkg_stage_signed" \
  "zd_trust_verify_package_ref"

require_marker "stage6-security-cert" \
  "$repo_root/userspace/desktop/src/update.c" -- \
  "zd_update_authorize" \
  "zd_trust_verify_update_ref" \
  "signature_rejections"

# The boot path must run the verification core self-test (published-vector
# SHA-2 and Ed25519), so an image that cannot verify updates refuses to boot.
require_marker "stage6-security-cert" \
  "$repo_root/kernel/kernel.c" -- \
  "zeroos_verify_core_self_test" \
  "Stage 6 verification core self-test failed"

# ---- 3. Linked-image evidence ----------------------------------------------
# The verification core is linked into the actual kernel image and its
# exported entry points resolve there (proves it is not dead source).
require_marker "stage6-security-cert" \
  "$repo_root/kernel/random.c" "$repo_root/kernel/random_core.c" \
  "$repo_root/kernel/kernel.c" -- \
  "random_init" \
  "random_self_test" \
  "ZEROOS: entropy core self-test passed" \
  "zeroos_random_generate"

require_symbols "stage6-security-cert" "$kernel_elf" \
  random_init \
  zeroos_random_generate \
  net_socket_bridge_init \
  zeroos_verify_core_self_test \
  zeroos_ed25519_verify \
  zeroos_verify_manifest \
  zeroos_verify_roots_add \
  zeroos_verify_audit_verify

# ---- 4. Real test binaries -------------------------------------------------
# verify-core-test: FIPS 180-4 SHA-2 vectors, RFC 8032 Ed25519 vectors,
# roots/state/audit/manifest unit coverage.
# desktop-tests: the full desktop suite, including the signed package/update
# trust scenarios (test_trust.c).
# crypto-core-test: RFC 8439 AEAD used by the update payload verifier.
require_binary "stage6-security-cert" "$build_dir" verify-core-test
require_binary "stage6-security-cert" "$build_dir" desktop-tests
require_binary "stage6-security-cert" "$build_dir" crypto-core-test
require_binary "stage6-security-cert" "$build_dir" random-core-test
require_binary "stage6-security-cert" "$build_dir" net-socket-bridge-test

echo "stage6-security-update-recovery-cert: PASS"
