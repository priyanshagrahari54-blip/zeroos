#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck source=cert_lib.sh
source "$repo_root/tools/cert_lib.sh"

# Build tree to certify; passed by the Makefile so BUILD= overrides are honored.
build_dir="${1:-build}"
build_root="$(cert_resolve_build "$build_dir")"
kernel_elf="$build_root/zeroos.elf"

# ---- 1. Enforcement markers in the sources --------------------------------
# Security / update / recovery entry points that must exist in the tree.
require_marker "stage6-security-cert" \
  "$repo_root/kernel" "$repo_root/userspace" -- \
  "net_fw_check_ipv6" \
  "net_fw_check_tcp" \
  "net_fw_check_icmp" \
  "net_fw_decide" \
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

# Stage 6 memory/execution hardening: address-space randomization (stack span
# placement and ET_DYN image bias) must be armed on the boot path and linked.
require_marker "stage6-security-cert" \
  "$repo_root/kernel/aslr.c" "$repo_root/kernel/aslr.h" \
  "$repo_root/kernel/aslr_core.c" "$repo_root/kernel/kernel.c" -- \
  "aslr_self_test" \
  "aslr_plan_stack" \
  "aslr_place_image" \
  "zeroos_aslr_region_place" \
  "zeroos_aslr_stack_span_plan" \
  "ZEROOS: address-space randomization self-test passed."

# Stage 6 standalone recovery boot: the GRUB recovery entry passes the
# recovery token on the Multiboot2 command line; the kernel parses it in
# recovery_boot_core.c, branches in kernel.c and runs the recovery task in
# recovery_boot.c (PCI/AHCI/NVMe probe, GPT, standalone zjfs_check, optional S5).
require_marker "stage6-security-cert" \
  "$repo_root/kernel/recovery_boot.c" "$repo_root/kernel/recovery_boot.h" \
  "$repo_root/kernel/recovery_boot_core.c" "$repo_root/kernel/recovery_boot_core.h" \
  "$repo_root/kernel/kernel.c" -- \
  "recovery_boot_request" \
  "recovery_boot_active" \
  "recovery_boot_start" \
  "zeroos_recovery_parse" \
  "zeroos_recovery_check_outcome" \
  "ZEROOS: recovery boot started (standalone; desktop not started)." \
  "ZEROOS: recovery boot complete."

require_marker "stage6-security-cert" \
  "$repo_root/grub/grub.cfg" "$repo_root/grub/grub-recovery.cfg" -- \
  "menuentry \"ZEROOS recovery\"" \
  "zeroos.recovery=1"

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
  aslr_self_test \
  aslr_plan_stack \
  aslr_place_image \
  zeroos_aslr_region_place \
  zeroos_aslr_stack_span_plan \
  recovery_boot_request \
  recovery_boot_active \
  recovery_boot_start \
  zeroos_recovery_parse \
  zeroos_recovery_check_outcome \
  zeroos_recovery_core_self_test \
  net_socket_bridge_init \
  zeroos_verify_core_self_test \
  zeroos_ed25519_verify \
  zeroos_verify_manifest \
  zeroos_verify_roots_add \
  zeroos_verify_audit_verify \
  net_fw_check_ipv6 \
  net_fw_check_tcp \
  net_fw_check_icmp \
  net_fw_decide \
  sandbox_enforce_all

# ---- 4. Real test binaries -------------------------------------------------
# verify-core-test: FIPS 180-4 SHA-2 vectors, RFC 8032 Ed25519 vectors,
# roots/state/audit/manifest unit coverage.
# desktop-tests: the full desktop suite, including the signed package/update
# trust scenarios (test_trust.c).
# crypto-core-test: RFC 8439 AEAD used by the update payload verifier.
require_symbols "stage6-security-cert" "$build_root/desktop-tests" \
  zd_update_verify_payload \
  zd_snapshots_bind_update \
  zd_recovery_run_fsck \
  zd_vault_unlock

require_binary "stage6-security-cert" "$build_dir" verify-core-test
require_binary "stage6-security-cert" "$build_dir" desktop-tests
require_binary "stage6-security-cert" "$build_dir" crypto-core-test
require_binary "stage6-security-cert" "$build_dir" random-core-test
require_binary "stage6-security-cert" "$build_dir" aslr-core-test
require_binary "stage6-security-cert" "$build_dir" recovery-boot-core-test
require_binary "stage6-security-cert" "$build_dir" net-socket-bridge-test
require_binary "stage6-security-cert" "$build_dir" access-core-test
require_binary "stage6-security-cert" "$build_dir" access-kernel-policy-test

# ---- 5. Identity, sessions and capability gating (Stage 6 access spine) ----
# Pure auth/session/shutdown core, the kernel glue, the syscall ABI and the
# Ring-3 certification must all be present and linked into the image.
require_marker "stage6-security-cert" \
  "$repo_root/kernel/access_core.c" "$repo_root/kernel/access_core.h" -- \
  "zeroos_access_authenticate" \
  "zeroos_access_password_verify" \
  "zeroos_access_check" \
  "zeroos_access_userdb_recover_password" \
  "zeroos_session_open" \
  "zeroos_session_switch_console" \
  "zeroos_session_logout" \
  "zeroos_shutdown_init"

require_marker "stage6-security-cert" \
  "$repo_root/kernel/access.c" "$repo_root/kernel/access.h" -- \
  "access_system_init" \
  "access_session_open" \
  "access_session_ctl" \
  "access_session_info" \
  "access_check_ipc_grant" \
  "access_process_release"

require_marker "stage6-security-cert" \
  "$repo_root/kernel/shutdown.c" "$repo_root/kernel/shutdown.h" -- \
  "shutdown_prepare" \
  "shutdown_status_get" \
  "ZEROOS_SHUTDOWN_FLUSH_STORAGE"

require_marker "stage6-security-cert" \
  "$repo_root/kernel/syscall.c" "$repo_root/kernel/storage/fsyscall.c" -- \
  "ZEROOS_SYS_SESSION_OPEN" \
  "ZEROOS_SYS_SESSION_CTL" \
  "ZEROOS_SYS_SESSION_INFO" \
  "access_session_cap" \
  "access_check_ipc_grant"

require_marker "stage6-security-cert" \
  "$repo_root/kernel/kernel.c" -- \
  "access_system_init" \
  "ZEROOS: access-control core self-test passed." \
  "shutdown_self_test"

require_marker "stage6-security-cert" \
  "$repo_root/userspace/session/session.c" -- \
  "zeroos_session_open" \
  "zeroos_session_ctl" \
  "zeroos_session_info" \
  "ZEROOS: session identity and capability gating passed." \
  "session locked files denied" \
  "session logged-out files denied" \
  "session revoked handle dead" \
  "ZEROOS_SESSION_ACTION_SWITCH"

require_marker "stage6-security-cert" \
  "$repo_root/kernel/power.c" -- \
  "shutdown_prepare"

require_symbols "stage6-security-cert" "$kernel_elf" \
  access_system_init \
  access_session_open \
  access_session_ctl \
  access_check_ipc_grant \
  zeroos_access_authenticate \
  zeroos_access_userdb_recover_password \
  zeroos_session_switch_console \
  zeroos_shutdown_init \
  shutdown_prepare

# Runtime evidence (audit D-04): the milestone literals must be compiled into
# the linked image and are asserted against the guest serial log by boot_test.sh.
require_compiled "stage6-security-cert" "$kernel_elf" -- \
  "ZEROOS: verification core self-test passed." \
  "ZEROOS: entropy core self-test passed" \
  "ZEROOS: address-space randomization self-test passed." \
  "ZEROOS: access-control core self-test passed."

echo "stage6-security-update-recovery-cert: PASS"
