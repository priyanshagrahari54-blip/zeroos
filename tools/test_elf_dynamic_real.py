#!/usr/bin/env python3
"""Run the ZEROOS dynamic-linking core against real toolchain images.

tests/elf_dynamic_test.c covers the parser/resolver/planner with synthetic
fixtures that need no toolchain. This harness closes the other half of the
gap: it asks gcc/ld to build a real PIE executable linked against a real
shared object (gcc -fPIC + ld -shared + gcc -pie --dynamic-linker), then
drives kernel/elf_dynamic.c against those exact bytes through a tiny C
harness. A parser offset or hash-table decode bug that only shows up on
linker output (rather than the fixture layout) fails here.

The harness is skipped, with a clear message, when the host has no x86-64
gcc/ld; the synthetic suite remains the required gate in that case.
"""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
KERNEL = ROOT / "kernel"

PROBE_C = r"""
#include <stdio.h>
#include <string.h>
#include "elf_dynamic.h"

static uint8_t buffer[1 << 20];

static uint8_t *slurp(const char *path, uint64_t *size_out) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t n = fread(buffer, 1, sizeof(buffer), f);
    fclose(f);
    *size_out = (uint64_t)n;
    return buffer;
}

static int export_lookup(void *context, const char *name, uint64_t *value_out) {
    (void)context;
    if (strcmp(name, "zlib_answer") == 0) {
        *value_out = 0x4000;
        return 0;
    }
    return -ZEROOS_DYN_ENOSYM;
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    struct zeroos_dyn_info info;
    struct zeroos_dyn_segment segs[ZEROOS_DYN_MAX_OBJECTS];
    uint32_t seg_count = 0;
    uint64_t size = 0;
    uint8_t *bytes = slurp(argv[1], &size);
    if (!bytes) return 3;
    int rc = zeroos_dyn_parse(bytes, size, &info, segs,
                              ZEROOS_DYN_MAX_OBJECTS, &seg_count);
    if (rc != 0) { printf("parse main failed: %d\n", rc); return 4; }
    if (!info.valid || !info.is_dyn || !info.interp_ok) {
        printf("main facts wrong: valid=%d dyn=%d interp=%d\n",
               info.valid, info.is_dyn, info.interp_ok);
        return 5;
    }
    if (info.needed_count < 1 || strcmp(info.needed[0].name, "libz.so.1") != 0) {
        printf("needed wrong: count=%u name=%s\n", info.needed_count,
               info.needed_count ? info.needed[0].name : "(none)");
        return 6;
    }
    if (info.load_max <= info.load_min || seg_count == 0) {
        printf("load range wrong\n");
        return 7;
    }
    /* The PIE's only relocation is the JUMP_SLOT for zlib_answer. */
    struct zeroos_dyn_reloc relocs[64];
    uint32_t reloc_count = 0;
    struct zeroos_dyn_resolver resolver = { 0, export_lookup };
    const uint64_t bias = ZEROOS_DYN_LOAD_BASE;
    int n = zeroos_dyn_plan_relocs(bytes, &info, bias, &resolver, relocs, 64,
                                   &reloc_count);
    if (n <= 0) { printf("plan main relocs failed: %d\n", n); return 8; }
    int found = 0;
    for (uint32_t i = 0; i < reloc_count; ++i) {
        if (relocs[i].type == ZEROOS_R_X86_64_JUMP_SLOT &&
            relocs[i].value == 0x4000) {
            found = 1;
        }
    }
    if (!found) {
        printf("JUMP_SLOT -> zlib_answer not planned (count=%u)\n", reloc_count);
        return 9;
    }

    /* Shared object: parse, find the export through the hash table. */
    bytes = slurp(argv[2], &size);
    if (!bytes) return 10;
    rc = zeroos_dyn_parse(bytes, size, &info, segs,
                          ZEROOS_DYN_MAX_OBJECTS, &seg_count);
    if (rc != 0) { printf("parse library failed: %d\n", rc); return 11; }
    if (!info.valid || !info.is_dyn) { printf("library facts wrong\n"); return 12; }
    uint64_t value = 0;
    if (zeroos_dyn_lookup_symbol(bytes, &info, "zlib_answer", &value) != 0) {
        printf("library lookup failed\n");
        return 13;
    }
    if (value == 0) { printf("library symbol value zero\n"); return 14; }
    if (zeroos_dyn_lookup_symbol(bytes, &info, "no_such_symbol", &value) == 0) {
        printf("library lookup accepted a missing symbol\n");
        return 15;
    }
    printf("real-elf-dynamic: PASS (needed=%s entry=0x%llx relocs=%u "
           "export=0x%llx)\n", info.needed_count ? "(main)" : "(lib)",
           (unsigned long long)0, reloc_count, (unsigned long long)value);
    return 0;
}
"""


def have_toolchain():
    for tool in ("gcc", "ld"):
        path = shutil.which(tool)
        if not path:
            return False
    try:
        out = subprocess.run(["gcc", "-dumpmachine"], capture_output=True,
                             text=True, check=False)
    except OSError:
        return False
    return "x86_64" in out.stdout


@unittest.skipUnless(have_toolchain(), "host has no x86-64 gcc/ld")
class RealToolchainTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="zeroos-elfdyn-")
        self.addCleanup(self.temp.cleanup)
        self.work = Path(self.temp.name)

    def build(self):
        (self.work / "lib.c").write_text("int zlib_answer(void) { return 42; }\n")
        (self.work / "main.c").write_text(
            "extern int zlib_answer(void);\n"
            "void _start(void) { (void)zlib_answer(); }\n")
        (self.work / "probe.c").write_text(PROBE_C)
        run = lambda argv: subprocess.run(argv, cwd=self.work, check=True,
                                           capture_output=True, text=True)
        run(["gcc", "-fPIC", "-c", "lib.c", "-o", "lib.o",
             "-ffreestanding", "-fno-builtin"])
        run(["ld", "-shared", "-soname", "libz.so.1", "-o", "libz.so.1",
             "lib.o"])
        run(["gcc", "-fPIE", "-c", "main.c", "-o", "main.o",
             "-ffreestanding", "-fno-builtin", "-mcmodel=large"])
        run(["ld", "-pie", "--dynamic-linker", "/zeroos/loader", "-o",
             "main.elf", "main.o", "libz.so.1"])
        run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror",
             "-I", str(KERNEL), "-o", "probe", "probe.c",
             str(KERNEL / "elf_dynamic.c")])
        return run(["./probe", "main.elf", "libz.so.1"])

    def test_real_pie_and_shared_object(self):
        result = self.build()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("real-elf-dynamic: PASS", result.stdout)

    def test_wrong_interpreter_is_flagged(self):
        (self.work / "lib.c").write_text("int zlib_answer(void) { return 1; }\n")
        (self.work / "main.c").write_text(
            "extern int zlib_answer(void);\n"
            "void _start(void) { (void)zlib_answer(); }\n")
        run = lambda argv: subprocess.run(argv, cwd=self.work, check=True,
                                           capture_output=True, text=True)
        run(["gcc", "-fPIC", "-c", "lib.c", "-o", "lib.o"])
        run(["ld", "-shared", "-soname", "libz.so.1", "-o", "libz.so.1", "lib.o"])
        run(["gcc", "-fPIE", "-c", "main.c", "-o", "main.o", "-mcmodel=large"])
        run(["ld", "-pie", "--dynamic-linker", "/lib64/ld-linux-x86-64.so.2",
             "-o", "main.elf", "main.o", "libz.so.1"])
        (self.work / "check.c").write_text(
            '#include <stdio.h>\n#include "elf_dynamic.h"\n'
            "int main(int argc, char **argv) {\n"
            "  (void)argc; FILE *f = fopen(argv[1], \"rb\");\n"
            "  static unsigned char b[1 << 20];\n"
            "  size_t n = fread(b, 1, sizeof(b), f); fclose(f);\n"
            "  struct zeroos_dyn_info info;\n"
            "  if (zeroos_dyn_parse(b, n, &info, 0, 0, 0) != 0) return 2;\n"
            "  if (!info.has_interp || info.interp_ok) return 3;\n"
            "  printf(\"interp=%s ok=%d\\n\", info.interp, info.interp_ok);\n"
            "  return 0;\n}\n")
        run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror",
             "-I", str(KERNEL), "-o", "check", "check.c",
             str(KERNEL / "elf_dynamic.c")])
        out = run(["./check", "main.elf"])
        self.assertIn("ok=0", out.stdout)


PROBE_IMAGE_CHECK_C = r"""
#include <stdio.h>
#include <string.h>
#include "elf_dynamic.h"

static uint8_t mainbuf[1 << 20];
static uint8_t libbuf[1 << 20];

static uint8_t *slurp(const char *path, uint8_t *buf, uint64_t *size_out) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t n = fread(buf, 1, 1 << 20, f);
    fclose(f);
    *size_out = (uint64_t)n;
    return buf;
}

/* The loader's resolver order is library-then-main; model it here so the
 * planned JUMP_SLOT carries the library-relative export address plus the
 * library's computed bias. */
struct resolve_ctx {
    uint8_t *lib;
    struct zeroos_dyn_info *linfo;
    uint64_t lib_bias;
};

static int resolve_probe(void *context, const char *name, uint64_t *value_out) {
    struct resolve_ctx *ctx = context;
    uint64_t value = 0;
    if (zeroos_dyn_lookup_symbol(ctx->lib, ctx->linfo, name, &value) != 0)
        return -ZEROOS_DYN_ENOSYM;
    *value_out = value + ctx->lib_bias;
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    uint64_t msize = 0, lsize = 0;
    uint8_t *mi = slurp(argv[1], mainbuf, &msize);
    uint8_t *li = slurp(argv[2], libbuf, &lsize);
    if (!mi || !li) return 3;
    struct zeroos_dyn_info minfo, linfo;
    struct zeroos_dyn_segment segs[ZEROOS_DYN_MAX_OBJECTS];
    uint32_t segcount = 0;
    if (zeroos_dyn_parse(mi, msize, &minfo, segs, ZEROOS_DYN_MAX_OBJECTS,
                         &segcount) != 0)
        return 4;
    if (!minfo.is_dyn || !minfo.has_interp || !minfo.interp_ok) return 5;
    if (minfo.needed_count != 1 ||
        strcmp(minfo.needed[0].name, "libzero.so.1") != 0)
        return 6;
    if (zeroos_dyn_parse(li, lsize, &linfo, 0, 0, 0) != 0) return 7;
    if (!linfo.is_dyn) return 8;

    uint64_t spans[2] = { minfo.load_max - minfo.load_min,
                          linfo.load_max - linfo.load_min };
    uint64_t mins[2] = { minfo.load_min, linfo.load_min };
    uint64_t biases[2];
    int err = 0;
    if (zeroos_dyn_plan_layout(spans, mins, 2, biases, &err) != 0) return 9;
    if (biases[0] != ZEROOS_DYN_LOAD_BASE) return 10;
    if (biases[1] != ZEROOS_DYN_LOAD_BASE + spans[0]) return 11;

    uint64_t lib_value = 0;
    if (zeroos_dyn_lookup_symbol(li, &linfo, "zeroos_dyn_probe_helper",
                                 &lib_value) != 0)
        return 12;
    if (zeroos_dyn_lookup_symbol(mi, &minfo, "zeroos_dyn_probe_helper",
                                 &lib_value) == 0)
        return 13;

    struct resolve_ctx ctx = { li, &linfo, biases[1] };
    struct zeroos_dyn_resolver resolver = { &ctx, resolve_probe };
    struct zeroos_dyn_reloc relocs[32];
    uint32_t reloc_count = 0;
    int n = zeroos_dyn_plan_relocs(mi, &minfo, biases[0], &resolver, relocs, 32,
                                   &reloc_count);
    if (n <= 0) return 14;
    uint64_t expected = lib_value + biases[1];
    int found = 0;
    for (uint32_t i = 0; i < reloc_count; ++i) {
        if (relocs[i].type == ZEROOS_R_X86_64_JUMP_SLOT &&
            relocs[i].value == expected)
            found = 1;
    }
    if (!found) return 15;
    printf("probe-image-contract: PASS (entry=0x%llx lib_bias=0x%llx aux=0x%llx)\n",
           (unsigned long long)minfo.entry,
           (unsigned long long)biases[1],
           (unsigned long long)expected);
    return 0;
}
"""


@unittest.skipUnless(have_toolchain(), "host has no x86-64 gcc/ld")
class EmbeddedProbeImageContract(unittest.TestCase):
    """Build the exact embedded probe pair the way the Makefile does and check
    the loader contract against those bytes: PIE at bias 0, library placed
    after it, helper export resolved through the library and patched into the
    executable's JUMP_SLOT."""

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="zeroos-elfprobe-")
        self.addCleanup(self.temp.cleanup)
        self.work = Path(self.temp.name)

    def build(self):
        shutil.copytree(ROOT / "userspace" / "elfprobe", self.work / "elfprobe")
        (self.work / "check.c").write_text(PROBE_IMAGE_CHECK_C)
        base = ["-std=c11", "-m64", "-ffreestanding", "-fno-builtin",
                "-fno-stack-protector"]
        lib_flags = base + ["-fno-pic", "-fno-pie", "-nostdlib",
                            "-mno-red-zone", "-mgeneral-regs-only",
                            "-mcmodel=large", "-Wall", "-Wextra", "-Werror",
                            "-O2", "-fPIC", "-I", str(ROOT / "userspace" / "include")]
        pie_flags = base + ["-fPIE", "-fpie", "-nostdlib", "-mno-red-zone",
                            "-mgeneral-regs-only", "-mcmodel=small", "-Wall",
                            "-Wextra", "-Werror", "-O2",
                            "-I", str(ROOT / "userspace" / "include")]
        probe = self.work / "elfprobe"
        run = lambda argv: subprocess.run(argv, cwd=self.work, check=True,
                                           capture_output=True, text=True)
        run(["gcc"] + lib_flags + ["-c", str(probe / "lib.c"),
                                   "-o", str(self.work / "lib.o")])
        run(["ld", "-m", "elf_x86_64", "-shared", "-T", str(probe / "lib.ld"),
             "-soname", "libzero.so.1", "-o", str(self.work / "libzero.so.1"),
             str(self.work / "lib.o")])
        run(["gcc"] + pie_flags + ["-c", str(probe / "probe.c"),
                                   "-o", str(self.work / "probe.o")])
        run(["gcc"] + pie_flags + ["-c", str(probe / "probe_start.S"),
                                   "-o", str(self.work / "probe_start.o")])
        run(["ld", "-m", "elf_x86_64", "-pie", "--dynamic-linker",
             "/zeroos/loader", "-T", str(probe / "probe.ld"), "-o",
             str(self.work / "probe.elf"), str(self.work / "probe_start.o"),
             str(self.work / "probe.o"), str(self.work / "libzero.so.1")])
        run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(KERNEL),
             "-o", str(self.work / "check"), str(self.work / "check.c"),
             str(KERNEL / "elf_dynamic.c")])
        return run([str(self.work / "check"), str(self.work / "probe.elf"),
                    str(self.work / "libzero.so.1")])

    def test_embedded_probe_pair_contract(self):
        result = self.build()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("probe-image-contract: PASS", result.stdout)


if __name__ == "__main__":
    unittest.main(verbosity=2)
