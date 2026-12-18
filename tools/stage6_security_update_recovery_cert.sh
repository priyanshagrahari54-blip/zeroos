#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"

# Build tree to certify; passed by the Makefile so BUILD= overrides are honored.
build_dir="${1:-build}"

# Verify kernel and userspace security / update / recovery enforcement markers
required_patterns=(
  "net_fw_check_ipv6"
  "net_fw_check_tcp"
  "net_fw_check_icmp"
  "sandbox_enforce_all"
  "zd_update_verify_payload"
  "zd_update_verify_signed_payload"
  "ZD_UPD_EV_VERIFY_OK"
  "zd_update_signed_message_encode"
  "zd_update_journal_encode"
  "zd_update_journal_recover"
  "ZD_UPDATE_JOURNAL_SIZE"
  "sn_upd_finalize"
  "zd_pkg_manifest_encode"
  "zd_pkg_trust_add_key"
  "zeroos_ed25519_verify"
  "zeroos_ed25519_public_key_valid"
  "zd_snapshots_bind_update"
  "zd_vault_unlock"
  "zd_pkg_install"
  "zd_pkg_resolve_deps"
  "zd_recovery_run_fsck"
  "zd_recovery_trigger_rollback"
  "zd_backup_create_job"
)

for pattern in "${required_patterns[@]}"; do
  if ! grep -rnF "$pattern" "$repo_root/kernel" "$repo_root/userspace" >/dev/null; then
    echo "stage6-security-cert: missing required marker: $pattern" >&2
    exit 1
  fi
done

# Run source, security, crypto, firewall, update, and recovery contracts.
python3 "$repo_root/tools/test_stage6_signature_contract.py"
python3 "$repo_root/tools/test_stage6_kernel_sandbox.py"
"$repo_root/$build_dir/crypto-core-test" >/dev/null
"$repo_root/$build_dir/net-stack-test" >/dev/null
"$repo_root/$build_dir/net-stack-tx-test" >/dev/null
"$repo_root/$build_dir/desktop-tests" >/dev/null

echo "stage6-security-update-recovery-cert: PASS"
