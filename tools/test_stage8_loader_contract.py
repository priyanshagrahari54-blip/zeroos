#!/usr/bin/env python3
"""Stage 8 loader/runtime source contracts.

A grep only proves a name appears somewhere in a file; these contracts
pin the *ordering* that makes the Stage 8 safety claims true:

  * the PE mapper refuses write+execute sections BEFORE it writes the
    image, so a hostile PE can never be materialised as W+X memory;
  * the Android runtime charges the resident quota BEFORE mutating any
    heap or total, so a refused start/growth changes nothing;
  * the Win32 API boundary answers unsupported calls with
    ZCOMPAT_UNSUPPORTED and a named diagnostic, never a silent success.
"""
import os
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def read(relpath):
    with open(os.path.join(REPO, relpath), "r", encoding="utf-8") as f:
        return f.read()


def fail(msg):
    print(f"test_stage8_loader_contract: FAIL: {msg}", file=sys.stderr)
    sys.exit(1)


def function_body(src, signature):
    """Return the text of the function starting at `signature`."""
    start = src.find(signature)
    if start < 0:
        fail(f"missing function signature: {signature}")
    brace = src.find("{", start)
    if brace < 0:
        fail(f"no body for: {signature}")
    depth = 0
    for i in range(brace, len(src)):
        if src[i] == "{":
            depth += 1
        elif src[i] == "}":
            depth -= 1
            if depth == 0:
                return src[start:i + 1]
    fail(f"unterminated function: {signature}")
    return ""


def check_pe_wx_before_map():
    pe = read("userspace/compat/src/pe.c")
    body = function_body(pe, "int zpe_map_image(")
    wx = body.find("ZPE_WX_VIOLATION")
    zero = body.find("memory[i] = 0")
    if wx < 0:
        fail("zpe_map_image never returns ZPE_WX_VIOLATION")
    if zero < 0:
        fail("zpe_map_image does not materialise the image")
    if wx > zero:
        fail("W+X refusal must run before any byte of the image is written")
    # The refusal must actually be reachable: a WRITE|EXEC section test.
    if "ZPE_SEC_WRITE | ZPE_SEC_EXEC" not in body:
        fail("W+X refusal does not test both permission bits")


def check_android_quota_before_mutation():
    android = read("userspace/compat/src/android.c")
    start = function_body(android, "int zandroid_start_app(")
    charge = start.find("quota_rejects++")
    mutate = start.find("app->resident_bytes = heap")
    if charge < 0 or mutate < 0:
        fail("start_app lost its quota charge or heap assignment")
    if charge > mutate:
        fail("start_app must refuse the quota BEFORE charging the heap")
    grow = function_body(android, "int zandroid_grow_heap(")
    g_charge = grow.find("quota_rejects++")
    g_mutate = grow.find("app->resident_bytes = grown")
    if g_charge < 0 or g_mutate < 0:
        fail("grow_heap lost its quota charge or heap assignment")
    if g_charge > g_mutate:
        fail("grow_heap must refuse the quota BEFORE growing the heap")
    # Overflow guards must exist so the unsigned maths cannot wrap.
    if "delta_bytes > ZANDROID_RESIDENT_QUOTA" not in grow:
        fail("grow_heap does not guard delta_bytes against wraparound")


def check_api_boundary_fail_closed():
    compat = read("userspace/compat/src/compat.c")
    body = function_body(compat, "int zcompat_api_call(")
    # The default arm must be reached only through UNSUPPORTED.
    if "api_count_unsupported" not in body:
        fail("api_call never counts unsupported APIs")
    if "ZCOMPAT_UNSUPPORTED" not in body:
        fail("api_call never returns ZCOMPAT_UNSUPPORTED")
    # No arm may silently succeed without dispatch accounting.
    if body.count("api_stats.dispatched++") < 4:
        fail("expected four dispatching arms to account their success")
    # Unknown API ids are rejected, not dispatched.
    if "api >= ZCOMPAT_API_COUNT" not in body:
        fail("api_call does not bound-check the API id")


def main():
    check_pe_wx_before_map()
    check_android_quota_before_mutation()
    check_api_boundary_fail_closed()
    print("test_stage8_loader_contract: PASS")


if __name__ == "__main__":
    main()
