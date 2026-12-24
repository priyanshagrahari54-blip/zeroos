#!/usr/bin/env bash
# Preserve the failing QEMU gate command status while retaining serial context.
zeroos_boot_gate_failure() {
    local original_status="${1:-1}"
    local serial_log="${2:-build/serial.log}"
    case "$original_status" in
        ''|*[!0-9]*|0) original_status=1 ;;
    esac

    trap - ERR
    set +e
    # boot_test.sh keeps per-iteration logs (serial-iteration-N.log) and
    # removes build/serial.log between iterations, so the default path is
    # often absent when this trap fires. Fall back to the newest iteration
    # log so the serial-end/context annotations actually emit (previously
    # the trap silently found no file and reported no serial context).
    if [ ! -f "$serial_log" ]; then
        local latest
        latest="$(ls -t build/serial-iteration-*.log 2>/dev/null | head -1)"
        if [ -n "$latest" ]; then
            serial_log="$latest"
        fi
    fi
    echo "boot milestone failed (status=$original_status); log END follows first" >&2
    if test -f "$serial_log"; then
        serial_end="$(tail -c 1800 "$serial_log" | tr '\r\n' ' ')"
        echo "::error title=serial end::$serial_end" >&2
        # Early-boot display/panic context (head of the log), so a failure
        # annotation shows the framebuffer decision and any panic line
        # without downloading the full job log.
        fb_context="$(grep -E 'framebuffer|display primitive|PANIC|geometry invalid|session FAILED|readback mismatch' "$serial_log" | head -30 | tr '\r\n' ' ')"
        if [ -n "$fb_context" ]; then
            echo "::error title=serial fb context::$fb_context" >&2
        fi
        echo "boot milestone failed; serial tail follows" >&2
        tail -c 6000 "$serial_log" | tr '\r\n' ' ' >&2
        echo >&2
    else
        echo "serial log not produced: $serial_log" >&2
    fi
    exit "$original_status"
}
