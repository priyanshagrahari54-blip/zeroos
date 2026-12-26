#!/usr/bin/env bash
# Run the display-related project stages and host suites in one invocation.
# Optionally build a bootable ISO, QEMU-boot it, and copy results to a mounted USB.
set -Eeuo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="build-display-validation"
USB_DIR=""
REQUIRE_ISO=0

usage() {
    cat <<'EOF'
Usage: tools/run_display_validation.sh [options]

Options:
  --build-dir PATH   Build directory (default: build-display-validation)
  --usb-dir PATH     Mounted, writable USB directory for log/ISO copies
  --require-iso      Fail if GRUB/xorriso/mtools are unavailable or ISO build fails
  -h, --help         Show this help

The script runs all host tests and Stage 1-10 certificates. When the bootable
ISO toolchain is installed, it also builds/verifies the ISO and runs QEMU boot
certification when QEMU is available. It does not write a disk or USB device
image; --usb-dir only copies files into an already-mounted directory.
EOF
}

while (($#)); do
    case "$1" in
        --build-dir)
            (($# >= 2)) || { echo "missing path for --build-dir" >&2; exit 2; }
            BUILD_DIR="$2"; shift 2 ;;
        --usb-dir)
            (($# >= 2)) || { echo "missing path for --usb-dir" >&2; exit 2; }
            USB_DIR="$2"; shift 2 ;;
        --require-iso)
            REQUIRE_ISO=1; shift ;;
        -h|--help)
            usage; exit 0 ;;
        *)
            echo "unknown option: $1" >&2; usage >&2; exit 2 ;;
    esac
done

cd "$ROOT"
mkdir -p "$BUILD_DIR"
LOG="$BUILD_DIR/all-stages.log"
: > "$LOG"

TARGETS=(
    completion-matrix kstring-test userspace-abi-check userspace-runtime-check
    userspace-abi-consistency hardware-core-test block-op-stats-test
    desktop-check session-font-check compat-check storage-tools-check
    stage1-scheduler-cert stage2-userspace-cert stage3-storage-cert
    stage4-hardware-cert stage5-desktop-cert stage6-security-cert
    stage7-gpu-media-cert stage8-compat-cert stage9-ai-perf-cert
    stage10-certification-release
)

printf 'Running host tests and Stage 1-10; build dir: %s\n' "$BUILD_DIR" | tee -a "$LOG"
make -j2 BUILD="$BUILD_DIR" "${TARGETS[@]}" 2>&1 | tee -a "$LOG"

ISO_OK=0
if command -v grub-mkrescue >/dev/null 2>&1 &&
   command -v xorriso >/dev/null 2>&1 &&
   command -v mformat >/dev/null 2>&1; then
    printf '\nBuilding and verifying bootable ISO...\n' | tee -a "$LOG"
    if make BUILD="$BUILD_DIR" iso 2>&1 | tee -a "$LOG"; then
        ISO_OK=1
    else
        echo 'ISO_BUILD_FAILED' | tee -a "$LOG"
    fi
else
    echo 'ISO_SKIPPED: need grub-pc-bin, grub-common, xorriso, and mtools.' | tee -a "$LOG"
fi

if ((ISO_OK)); then
    if command -v qemu-system-x86_64 >/dev/null 2>&1; then
        printf '\nRunning QEMU boot certification...\n' | tee -a "$LOG"
        make BUILD="$BUILD_DIR" boot-test 2>&1 | tee -a "$LOG"
    else
        echo 'QEMU_BOOT_SKIPPED: qemu-system-x86_64 is not installed.' | tee -a "$LOG"
    fi
fi

REQUIRE_FAILED=0
if ((REQUIRE_ISO && !ISO_OK)); then
    echo 'ERROR: requested a bootable ISO, but one was not produced.' | tee -a "$LOG"
    REQUIRE_FAILED=1
fi

if ((ISO_OK)); then
    RESULT="Validation complete. ISO: $BUILD_DIR/zeroos.iso; log: $LOG"
else
    RESULT="Host tests/stages complete. Bootable ISO unavailable; log: $LOG"
fi
printf '%s\n' "$RESULT" | tee -a "$LOG"

if [[ -n "$USB_DIR" ]]; then
    if [[ ! -d "$USB_DIR" || ! -w "$USB_DIR" ]]; then
        echo "ERROR: USB destination is not a writable directory: $USB_DIR" | tee -a "$LOG"
        exit 1
    fi
    if command -v mountpoint >/dev/null 2>&1 && ! mountpoint -q "$USB_DIR"; then
        echo "ERROR: --usb-dir is not a mount point; refusing to copy to the system disk: $USB_DIR" | tee -a "$LOG"
        exit 1
    fi
    cp "$LOG" "$USB_DIR/zeroos-all-stages.log"
    if ((ISO_OK)); then
        cp "$BUILD_DIR/zeroos.iso" "$USB_DIR/zeroos.iso"
    fi
    if ((ISO_OK)); then
        echo "Copied validation log and ISO to mounted USB: $USB_DIR"
    else
        echo "Copied validation log to mounted USB: $USB_DIR"
    fi
fi

if ((REQUIRE_FAILED)); then
    exit 1
fi
