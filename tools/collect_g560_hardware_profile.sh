#!/usr/bin/env bash
# Read-only Lenovo G560/Linux hardware inventory collector.
# Writes one sanitized text report; does not probe/write disks or alter devices.
set -uo pipefail

script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
repo_root="$(cd -- "$script_dir/.." && pwd)"
stamp="$(date -u +%Y%m%dT%H%M%SZ)"
out_dir="${1:-$repo_root/artifacts/hardware-profile/G560-$stamp}"
mkdir -p -- "$out_dir" || { echo "Cannot create output directory: $out_dir" >&2; exit 1; }
chmod 700 "$out_dir" 2>/dev/null || true
report="$out_dir/hardware-inventory.txt"

section() { printf '\n\n===== %s =====\n' "$1"; }
run() {
    local title="$1"; shift
    section "$title"
    if command -v "$1" >/dev/null 2>&1; then
        "$@" 2>&1 || printf '[command returned non-zero: %s]\n' "$*"
    else
        printf '[not installed: %s]\n' "$1"
    fi
}
redact() {
    # Avoid exporting machine-unique identifiers or network addresses.
    sed -E \
      -e 's/^([[:space:]]*.*(Serial Number|Product Serial Number|System UUID|UUID|Asset Tag)[[:space:]]*:[[:space:]]*).*/\1[REDACTED]/I' \
      -e 's/([[:space:]]|^)([[:xdigit:]]{2}:){5}[[:xdigit:]]{2}([[:space:]]|$)/\1[MAC-REDACTED]\3/g' \
      -e 's/([0-9]{1,3}\.){3}[0-9]{1,3}/[IP-REDACTED]/g'
}

{
    printf 'ZEROOS / Lenovo G560 hardware inventory\nUTC capture: %s\n' "$stamp"
    printf 'Collector: %s\n' "$(basename -- "$0")"
    printf 'Output: %s\n' "$report"
    printf 'Safety: read-only inventory; no disk writes, benchmarks, firmware changes, or device resets.\n'
    printf 'Privacy: DMI serial/UUID/asset tag and MAC addresses are redacted. Review before sharing.\n'

    section 'Host identity and virtualization'
    uname -a 2>&1 || true
    if command -v systemd-detect-virt >/dev/null 2>&1; then systemd-detect-virt 2>&1 || true; fi
    printf '\nDMI product/vendor (serial fields intentionally omitted):\n'
    for f in sys_vendor product_name product_version board_vendor board_name board_version bios_vendor bios_version bios_date; do
        p="/sys/class/dmi/id/$f"
        [ ! -r "$p" ] || printf '%s: %s\n' "$f" "$(cat "$p" 2>/dev/null)"
    done
    section 'SMBIOS selected tables (serial/UUID fields redacted)'
    if command -v dmidecode >/dev/null 2>&1; then
        dmidecode -t 0,1,2,4,16,17,22,27,39 2>&1 | redact || true
    else
        echo '[dmidecode not installed]'
    fi

    run 'CPU topology/features' lscpu
    run 'Memory summary' free -h
    section 'Memory map summary'
    if [ -r /proc/iomem ]; then cat /proc/iomem 2>/dev/null | redact; else echo '[unavailable]'; fi
    if [ -r /proc/meminfo ]; then grep -E '^(MemTotal|MemFree|MemAvailable|HugePages|Hugepagesize):' /proc/meminfo; fi

    run 'PCI devices, IDs, drivers, capabilities and assigned resources' lspci -Dnnk -vv
    section 'PCI sysfs resource ranges (read-only)'
    for f in /sys/bus/pci/devices/*/resource; do
        [ -r "$f" ] || continue
        printf '\n%s\n' "${f%/resource}"
        cat "$f" 2>/dev/null || true
    done

    run 'USB device IDs (no USB serial numbers)' lsusb
    run 'USB topology' lsusb -t
    section 'USB sysfs inventory (vendor/product/class only)'
    for d in /sys/bus/usb/devices/*; do
        [ -d "$d" ] || continue
        printf '%s vendor=%s product=%s class=%s speed=%s\n' \
          "$(basename "$d")" "$(cat "$d/idVendor" 2>/dev/null || echo '?')" \
          "$(cat "$d/idProduct" 2>/dev/null || echo '?')" \
          "$(cat "$d/bDeviceClass" 2>/dev/null || echo '?')" \
          "$(cat "$d/speed" 2>/dev/null || echo '?')"
    done

    section 'Graphics connectors and modes'
    if [ -d /sys/class/drm ]; then
        for c in /sys/class/drm/card*-*; do
            [ -e "$c" ] || continue
            printf '\n%s status=%s enabled=%s\n' "$c" \
              "$(cat "$c/status" 2>/dev/null || echo '?')" \
              "$(cat "$c/enabled" 2>/dev/null || echo '?')"
            [ ! -r "$c/modes" ] || { echo 'modes:'; cat "$c/modes"; }
            edid="$c/edid"
            if [ -r "$edid" ] && [ -s "$edid" ]; then
                printf 'EDID bytes=%s; raw EDID saved separately with serial bytes redacted.\n' "$(wc -c < "$edid")"
                safe_name="$(basename "$c" | tr -c '[:alnum:]_.-' '_')"
                if command -v edid-decode >/dev/null 2>&1; then
                    edid-decode "$edid" 2>&1 | redact > "$out_dir/edid-$safe_name.txt" || true
                else
                    echo '[edid-decode not installed; decoded EDID skipped]' >> "$out_dir/edid-$safe_name.txt"
                fi
                # EDID base block bytes 12..15 hold a monitor serial value; redact those bytes.
                if command -v od >/dev/null 2>&1; then
                    od -An -v -tx1 "$edid" | awk '{for(i=1;i<=NF;i++){n++; if(n>=13&&n<=16) printf "XX "; else printf "%s ",$i} } END{print ""}' > "$out_dir/edid-$safe_name-redacted.hex"
                fi
            fi
        done
    else
        echo '[DRM sysfs not available]'
    fi
    run 'Display/GPU driver modules' lsmod

    run 'Block devices (model/transport/size only; no serials)' lsblk -e7 -o NAME,TYPE,TRAN,SIZE,ROTA,MODEL,FSTYPE,MOUNTPOINTS
    section 'Storage controller identities'
    if command -v lspci >/dev/null 2>&1; then lspci -Dnnk | grep -Ei -A3 'SATA|AHCI|Non-Volatile|NVMe|IDE|RAID|Mass storage' || true; fi
    run 'SMART capability/identity (read-only; serials redacted)' smartctl --scan-open

    section 'Network adapter identity/state (no addresses or MACs)'
    if [ -d /sys/class/net ]; then
        for n in /sys/class/net/*; do
            [ -e "$n" ] || continue
            name="$(basename "$n")"
            [ "$name" = lo ] && continue
            printf '%s type=%s state=%s driver=%s\n' "$name" \
              "$(cat "$n/type" 2>/dev/null || echo '?')" \
              "$(cat "$n/operstate" 2>/dev/null || echo '?')" \
              "$(basename "$(readlink -f "$n/device/driver" 2>/dev/null || echo unknown)")"
        done
    fi
    if command -v lspci >/dev/null 2>&1; then lspci -Dnnk | grep -Ei -A3 'Ethernet|Network controller|Wireless' || true; fi
    run 'Wireless radio state (if available)' rfkill list

    section 'Audio controller identity and loaded modules'
    if command -v lspci >/dev/null 2>&1; then lspci -Dnnk | grep -Ei -A3 'Audio device|Multimedia audio' || true; fi
    if command -v aplay >/dev/null 2>&1; then aplay -l 2>&1 || true; else echo '[aplay not installed]'; fi
    if command -v arecord >/dev/null 2>&1; then arecord -l 2>&1 || true; fi

    section 'Battery and power/thermal sensor inventory'
    for d in /sys/class/power_supply/*; do
        [ -d "$d" ] || continue
        printf '\n%s\n' "$(basename "$d")"
        for k in type status capacity technology model_name; do
            [ ! -r "$d/$k" ] || printf '%s=%s\n' "$k" "$(cat "$d/$k" 2>/dev/null)"
        done
    done
    for z in /sys/class/thermal/thermal_zone*; do
        [ -d "$z" ] || continue
        printf 'thermal_zone=%s type=%s temp_mC=%s\n' "$(basename "$z")" \
          "$(cat "$z/type" 2>/dev/null || echo '?')" "$(cat "$z/temp" 2>/dev/null || echo '?')"
    done
    for h in /sys/class/hwmon/hwmon*; do
        [ -d "$h" ] || continue
        printf 'hwmon=%s name=%s\n' "$(basename "$h")" "$(cat "$h/name" 2>/dev/null || echo '?')"
        for x in "$h"/temp*_label "$h"/temp*_input "$h"/fan*_input; do
            [ ! -r "$x" ] || printf '  %s=%s\n' "$(basename "$x")" "$(cat "$x" 2>/dev/null)"
        done
    done
    section 'ACPI table inventory and hashes'
    if [ -d /sys/firmware/acpi/tables ]; then
        for f in /sys/firmware/acpi/tables/*; do
            [ -f "$f" ] || continue
            printf '%s bytes=%s sha256=%s\n' "$(basename "$f")" \
              "$(wc -c < "$f")" "$(sha256sum "$f" 2>/dev/null | awk '{print $1}')"
        done
    else
        echo '[ACPI table sysfs not exposed]'
    fi
    section 'ACPI/firmware tooling availability'
    for c in acpidump acpi; do command -v "$c" 2>/dev/null || echo "$c: not installed"; done

    run 'Kernel command line' cat /proc/cmdline
    run 'Loaded modules (driver names)' lsmod
    section 'Relevant kernel messages (best effort; identifiers redacted)'
    if command -v dmesg >/dev/null 2>&1; then dmesg --color=never 2>&1 | grep -Ei 'ACPI|PCI|DRM|i915|EDID|framebuffer|fb0|SATA|AHCI|NVMe|USB|HID|input|network|Ethernet|wireless|audio|thermal|battery|IOMMU|DMA' | redact | tail -n 1200 || true; fi

    section 'Optional tool availability'
    for c in dmidecode lshw lspci lsusb edid-decode smartctl acpidump acpi sensors iw rfkill; do
        if command -v "$c" >/dev/null 2>&1; then printf '%s: %s\n' "$c" "$(command -v "$c")"; else printf '%s: MISSING\n' "$c"; fi
    done

    section 'Capture limitations'
    cat <<'EOF'
This report is read-only and reflects only devices exposed by the running OS/firmware.
Missing tools, hidden firmware tables, disabled devices, proprietary sensor interfaces,
and device-specific diagnostics can leave fields absent. It does not test hardware,
write to disks, validate ZEROOS drivers, or prove a feature works. Run on the physical
Lenovo G560, not inside Codespaces or a virtual machine. Review privacy before sharing.
EOF
} > "$report" 2>&1

chmod 600 "$report" 2>/dev/null || true
printf 'Inventory saved to: %s\n' "$report"
printf 'Optional decoded EDID files: %s/edid-*\n' "$out_dir"
