#!/usr/bin/env bash
#
# ZEROOS Lenovo G560 (20042 / 29CN38WW V2.15) Live USB Builder & Safe Flasher
#
# Run on a real Linux or WSL2 machine with grub-mkrescue + xorriso installed.
# Refuses to write to internal or mounted disks (fail-closed safety guard).
#
# Usage:
#   tools/install/g560_live_usb.sh --build-only
#   tools/install/g560_live_usb.sh --flash /dev/sdX --dry-run
#   sudo tools/install/g560_live_usb.sh --flash /dev/sdX
#
set -euo pipefail

repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
iso_path="$repo_root/build/zeroos.iso"
elf_path="$repo_root/build/zeroos.elf"
sha_path="$repo_root/build/zeroos.iso.sha256"

mode=""
target_dev=""
dry_run=0

usage() {
  sed -n '2,12p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
}

while [ $# -gt 0 ]; do
  case "$1" in
    --build-only) mode="build" ;;
    --flash)
      mode="flash"
      target_dev="${2:-}"
      shift || true
      ;;
    --dry-run) dry_run=1 ;;
    -h|--help) usage; exit 0 ;;
    *) echo "error: unknown option: $1" >&2; usage >&2; exit 2 ;;
  esac
  shift
done

if [ -z "$mode" ]; then
  usage >&2
  exit 2
fi

require_iso_tools() {
  local missing=()
  for tool in grub-mkrescue xorriso mformat python3; do
    if ! command -v "$tool" >/dev/null 2>&1; then
      missing+=("$tool")
    fi
  done
  if [ "${#missing[@]}" -gt 0 ]; then
    echo "error: missing required Live-ISO tool(s): ${missing[*]}" >&2
    echo "  Debian/Ubuntu: sudo apt-get update && sudo apt-get install -y grub-pc-bin grub-common xorriso mtools" >&2
    echo "  Fedora:        sudo dnf install -y grub2-tools xorriso mtools" >&2
    exit 1
  fi
}

build_iso() {
  require_iso_tools
  echo "[1/3] Building Multiboot2 kernel + bootable El Torito ISO..."
  if [ "$dry_run" -eq 1 ]; then
    echo "  [dry-run] make -C '$repo_root' elf iso"
    return 0
  fi
  make -C "$repo_root" elf iso
  if [ ! -f "$elf_path" ] || [ ! -f "$iso_path" ]; then
    echo "error: expected build artifacts missing ($elf_path / $iso_path)" >&2
    exit 1
  fi
  echo "[2/3] Verifying Multiboot2 header & El Torito ISO structure..."
  python3 "$repo_root/tools/verify_multiboot2.py" "$elf_path" --expect-wxhxb 1024x768x32
  python3 "$repo_root/tools/verify_iso.py" "$iso_path"
  sha256sum "$iso_path" > "$sha_path"
  echo "[3/3] ISO ready:"
  echo "  $iso_path ($(stat -c%s "$iso_path") bytes)"
  echo "  SHA-256 saved: $sha_path"
  cat "$sha_path"
}

validate_usb_target() {
  local dev="$1"
  if [ -z "$dev" ]; then
    echo "error: --flash requires a whole-disk device path like /dev/sdb" >&2
    exit 2
  fi
  if [ ! -b "$dev" ]; then
    echo "error: $dev is not a block device" >&2
    exit 1
  fi
  # Refuse partition targets (e.g. /dev/sdb1, /dev/nvme0n1p1)
  if command -v lsblk >/dev/null 2>&1; then
    local dtype rm tran mounts
    dtype="$(lsblk -no TYPE "$dev" 2>/dev/null | head -n1 || true)"
    rm="$(lsblk -no RM "$dev" 2>/dev/null | head -n1 | tr -d ' ' || true)"
    tran="$(lsblk -no TRAN "$dev" 2>/dev/null | head -n1 | tr -d ' ' || true)"
    mounts="$(lsblk -no MOUNTPOINT "$dev" 2>/dev/null | grep -v '^$' || true)"
    if [ "$dtype" != "disk" ]; then
      echo "error: $dev has TYPE='$dtype' (expected whole 'disk', not partition)" >&2
      exit 1
    fi
    if [ "$rm" != "1" ] && [ "$tran" != "usb" ]; then
      echo "error: REFUSED — $dev does not look like removable USB media (RM=$rm TRAN=$tran)." >&2
      echo "       Safety lock protects your internal HDD/SSD (ST9500325AS / NVMe)." >&2
      exit 1
    fi
    if [ -n "$mounts" ]; then
      echo "error: REFUSED — $dev (or a partition on it) is currently mounted:" >&2
      echo "$mounts" >&2
      echo "       Unmount first (e.g. sudo umount ${dev}*) and re-run." >&2
      exit 1
    fi
  else
    echo "error: lsblk not available; refusing raw dd without removable-disk safety check" >&2
    exit 1
  fi
}

flash_usb() {
  local dev="$1"
  if [ ! -f "$iso_path" ]; then
    build_iso
  fi
  validate_usb_target "$dev"
  echo "Verified removable target:"
  lsblk -o NAME,SIZE,MODEL,TRAN,RM,TYPE,MOUNTPOINT "$dev"
  if [ "$dry_run" -eq 1 ]; then
    echo "  [dry-run] sudo dd if='$iso_path' of='$dev' bs=4M status=progress conv=fsync"
    echo "  [dry-run] sync"
    return 0
  fi
  if [ "$(id -u)" -ne 0 ]; then
    echo "error: flashing raw USB requires root; re-run with sudo" >&2
    exit 1
  fi
  echo "Flashing $iso_path -> $dev (all data on $dev will be overwritten)..."
  dd if="$iso_path" of="$dev" bs=4M status=progress conv=fsync
  sync
  echo "DONE! Lenovo G560 (29CN38WW) Boot Steps:"
  echo "  1. Insert USB into G560 (keep AHCI mode ON in BIOS)."
  echo "  2. Power on -> press F2 (BIOS) or F12 (Boot Menu) -> pick USB HDD."
  echo "  3. Capture serial log or photograph VGA screen."
  echo "  4. Validate captured log: python3 tools/g560_serial_verify.py /path/to/g560_boot.log"
}

case "$mode" in
  build) build_iso ;;
  flash) flash_usb "$target_dev" ;;
esac
