#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck source=cert_lib.sh
source "$repo_root/tools/cert_lib.sh"

# Build tree to certify; the Makefile passes $(BUILD) so BUILD= overrides work.
build_dir="${1:-build}"
kernel_elf="$(cert_resolve_build "$build_dir")/zeroos.elf"

require_marker "stage3-storage-cert" \
  "$repo_root/kernel/storage/storage.c" "$repo_root/kernel/kernel.c" \
  "$repo_root/kernel/storage/test_block.c" "$repo_root/kernel/storage/test_fs.c" \
  "$repo_root/kernel/storage/test_fs_malicious.c" -- \
  "ZEROOS: storage block layer scheduler/fault/timeout self-test passed." \
  "ZEROOS: storage GPT validation/recovery self-test passed." \
  "ZEROOS: storage VFS/ZJFS/page-cache self-test passed." \
  "ZEROOS: storage malicious-image metadata self-test passed." \
  "ZEROOS: storage crash-consistency (power-cut/replay/fsck) self-test passed." \
  "ZEROOS: storage stack certification passed" \
  "ZEROOS: storage Stage 3 certification complete." \
  "ZEROOS: storage block reliability health/degraded/flush-ordering passed." \
  "ZEROOS: storage directory scale:" \
  "ZEROOS: storage metadata exhaustion:" \
  "ZEROOS: storage fragmentation workload:" \
  "ZEROOS: storage sparse file:" \
  "ZEROOS: storage device health:" \
  "ZEROOS: storage transaction credits:"

require_symbols "stage3-storage-cert" "$kernel_elf" \
  block_device_alloc block_add_partition block_complete \
  block_device_health storage_selftest_malicious

# Host reliability suite: data / metadata exhaustion, fragmentation, many
# directory entries, large and sparse files, all with a full fsck.
python3 "$repo_root/tools/storage/reliability_test.py" >/dev/null

# Host malicious-image suite: forged superblocks/dinodes/directory records,
# metadata-aimed block pointers, crafted journal transactions and byte fuzz.
python3 "$repo_root/tools/storage/malicious_images.py" --fuzz 50 >/dev/null

# Real executable check: build a GPT/ZJFS image on the host, write and read
# data back, corrupt the primary superblock and confirm fsck recovers it.
bash "$repo_root/tools/storage/host_selftest.sh" >/dev/null

# Runtime evidence (audit D-04): the milestone literals must be compiled into
# the linked image and are asserted against the guest serial log by boot_test.sh.
require_compiled "stage3-storage-cert" "$kernel_elf" -- \
  "ZEROOS: storage Stage 3 certification complete." \
  "ZEROOS: storage crash-consistency (power-cut/replay/fsck) self-test passed."

echo "stage3-storage-cert: PASS"
