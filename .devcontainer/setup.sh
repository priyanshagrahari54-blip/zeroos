#!/usr/bin/env bash
# Installs the ZEROOS build and boot-test tools. Keep the package list equal to
# "Install build and QEMU tools" in .github/workflows/build.yml.
set -euo pipefail
sudo apt-get update
sudo DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
  gcc libc6-dev binutils make python3 \
  grub-pc-bin grub-common xorriso mtools qemu-system-x86
