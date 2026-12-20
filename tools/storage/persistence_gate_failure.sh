#!/usr/bin/env bash
# Preserve the failing command's status while printing storage-gate diagnostics.
# This function is installed as the ERR trap by the GitHub Actions persistence step.
storage_persistence_gate_failure() {
    local original_status="${1:-1}"
    local missing_boot1="" missing_boot2="" marker_boot1="" marker_boot2=""
    local pattern file tail_text
    case "$original_status" in
        ''|*[!0-9]*|0) original_status=1 ;;
    esac

    # Disable recursive ERR handling and let diagnostics run even when a log
    # is absent. The original failure remains authoritative.
    trap - ERR
    set +e

    echo "storage persistence gate failed (status=$original_status); missing patterns + log ends:" >&2
    for pattern in \
        "storage discovery: sata_disks=1 nvme_namespaces=1." \
        "storage driver test sata0 destructive" \
        "storage driver test nvme0n1 destructive" \
        "vfs: mounted sata0p1" \
        "storage persistence: /data boot counter" \
        "storage persistence: host file /data/hello.txt bytes=20" \
        "storage persistence check passed" \
        "storage userspace probe wrote" \
        "storage Stage 3 certification complete."; do
        grep -qE "$pattern" build/serial-disk1.log 2>/dev/null ||
            missing_boot1="${missing_boot1}[${pattern}] "
        grep -qE "$pattern" build/serial-disk2.log 2>/dev/null ||
            missing_boot2="${missing_boot2}[${pattern}] "
    done
    # The failure-marker check is inverted: a hit is the failure.
    marker_boot1=$(grep -E "ZEROOS PANIC:|FAILED" build/serial-disk1.log 2>/dev/null | head -2 | tr '\r\n' '  ')
    marker_boot2=$(grep -E "ZEROOS PANIC:|FAILED" build/serial-disk2.log 2>/dev/null | head -2 | tr '\r\n' '  ')
    if [ -n "$missing_boot1" ] || [ -n "$missing_boot2" ]; then
        echo "MISSING boot1: ${missing_boot1:-none}" >&2
        echo "MISSING boot2: ${missing_boot2:-none}" >&2
    fi
    # Keep the annotation budget small (GitHub caps error annotations per step):
    # one context annotation plus one tail per boot log.
    echo "::error title=storage persistence gate failed::cmd='${BASH_COMMAND:-unknown}' status=${original_status} boot1_missing=${missing_boot1:-none} boot2_missing=${missing_boot2:-none} boot1_marker=${marker_boot1:0:300} boot2_marker=${marker_boot2:0:300}"

    for file in build/serial-disk1.log build/serial-disk2.log; do
        if test -f "$file"; then
            echo "END of $file" >&2
            tail -c 1800 "$file" | tr "\r\n" " " >&2
            echo >&2
            # Drop periodic timer-tick heartbeat lines so the real failure tail
            # survives the annotation size limit.
            tail_text=$(grep -v "timer tick 100" "$file" | tail -c 1400 | tr "\r\n" " ")
            echo "::error title=tail of ${file}::${tail_text:-<empty after tick filter>}"
        else
            echo "log missing: $file" >&2
            echo "::error title=storage persistence log missing::${file} was not produced"
        fi
    done

    exit "$original_status"
}
