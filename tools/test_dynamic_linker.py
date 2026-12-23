#!/usr/bin/env python3
"""Dynamic linking (FR-USP-13) host + contract suite.

Builds the three embedded images with the production flags (interpreter,
PT_INTERP executable, preloaded shared object), asserts their ELF dynamic
contract byte-for-byte, compiles and runs both host C suites against the
production sources, and checks the wiring: boot milestones, Makefile,
CI step, stage2 markers, session self-test, design doc, and the
completion-matrix row (DYNAMIC_LINKING.md section 9).
"""

from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]

LCFLAGS = [
    "-nostdlib", "-ffreestanding", "-fno-builtin", "-fno-stack-protector",
    "-mgeneral-regs-only", "-O2", "-Wall", "-Wextra", "-Werror",
    "-Iuserspace/include", "-Ikernel",
]


def run(cmd, cwd=ROOT):
    result = subprocess.run(
        [str(part) for part in cmd], cwd=str(cwd),
        capture_output=True, text=True)
    assert result.returncode == 0, (
        "command failed: %s\n%s\n%s"
        % (" ".join(str(part) for part in cmd), result.stdout, result.stderr))
    return result


class Elf:
    """Minimal ELF64 reader: phdrs, dynamic tags, strings, reloc types."""

    PT_LOAD = 1
    PT_DYNAMIC = 2
    PT_INTERP = 3

    def __init__(self, path):
        self.data = Path(path).read_bytes()
        data = self.data
        assert data[:4] == b"\x7fELF", "not an ELF: %s" % path
        assert data[4] == 2 and data[5] == 1, "not ELF64 LE: %s" % path
        self.e_type = struct.unpack_from("<H", data, 16)[0]
        self.e_entry = struct.unpack_from("<Q", data, 24)[0]
        phoff = struct.unpack_from("<Q", data, 32)[0]
        phentsize, phnum = struct.unpack_from("<HH", data, 54)
        self.phdrs = []
        for index in range(phnum):
            off = phoff + index * phentsize
            p_type, p_flags = struct.unpack_from("<II", data, off)
            p_offset, p_vaddr, _p_paddr, p_filesz, p_memsz, _align = \
                struct.unpack_from("<QQQQQQ", data, off + 8)
            self.phdrs.append({
                "type": p_type, "flags": p_flags, "offset": p_offset,
                "vaddr": p_vaddr, "filesz": p_filesz, "memsz": p_memsz,
            })

    def segments(self, seg_type):
        return [p for p in self.phdrs if p["type"] == seg_type]

    def interp(self):
        segs = self.segments(self.PT_INTERP)
        if not segs:
            return None
        seg = segs[0]
        raw = self.data[seg["offset"]:seg["offset"] + seg["filesz"]]
        return raw.split(b"\0")[0].decode()

    def vaddr_to_off(self, vaddr):
        for seg in self.segments(self.PT_LOAD):
            if seg["vaddr"] <= vaddr < seg["vaddr"] + seg["filesz"]:
                return seg["offset"] + (vaddr - seg["vaddr"])
        return None

    def dynamic(self):
        segs = self.segments(self.PT_DYNAMIC)
        if not segs:
            return {}
        seg = segs[0]
        tags = {}
        off = seg["offset"]
        limit = seg["offset"] + seg["filesz"]
        while off + 16 <= limit:
            tag, value = struct.unpack_from("<QQ", self.data, off)
            off += 16
            if tag == 0:
                break
            tags.setdefault(tag, value)
        return tags

    def dynstr(self, tags, index):
        assert 5 in tags, "DT_STRTAB missing"
        off = self.vaddr_to_off(tags[5])
        assert off is not None, "DT_STRTAB not file-backed"
        raw = self.data[off:]
        end = raw.find(b"\0", index)
        assert end >= 0, "unterminated dynamic string"
        return raw[index:end].decode()

    def entry_in_executable_load(self):
        """Whether e_entry lands inside a PF_X PT_LOAD (kernel rule for
        main/interpreter images; shared objects are exempt with
        ZEROOS_ELF_LOAD_ALLOW_NO_ENTRY because their e_entry is 0)."""
        for seg in self.segments(self.PT_LOAD):
            if seg["flags"] & 1 and \
                    seg["vaddr"] <= self.e_entry < seg["vaddr"] + seg["memsz"]:
                return True
        return False

    def rela_types(self, tags):
        """Relocation types of DT_RELA and DT_JMPREL (r_info low 32 bits)."""
        types = []
        for table_tag, size_tag in ((7, 8), (23, 2)):
            if table_tag not in tags:
                continue
            off = self.vaddr_to_off(tags[table_tag])
            assert off is not None, "reloc table not file-backed"
            size = tags.get(size_tag, 0)
            assert size % 24 == 0, "reloc size not a multiple of 24"
            for index in range(size // 24):
                r_info = struct.unpack_from(
                    "<Q", self.data, off + index * 24 + 8)[0]
                types.append(r_info & 0xFFFFFFFF)
        return types


def build_images(directory):
    directory = Path(directory)
    loader = directory / "zeroos-ld.so"
    main = directory / "dyn_main.elf"
    lib = directory / "libdynstub.so"
    run(["gcc", "-static-pie", *LCFLAGS, "-Wl,--hash-style=sysv",
         "-o", loader,
         "userspace/loader/start.S", "userspace/loader/loader.c",
         "userspace/loader/dynlink.c"])
    run(["gcc", "-shared", "-nostdlib", "-fPIC", "-O2", "-Wall", "-Wextra",
         "-Werror", "-Wl,-soname,libdynstub.so", "-Wl,--hash-style=sysv",
         "-o", lib, "userspace/loader/dynstub.c"])
    run(["gcc", "-pie", *LCFLAGS,
         "-Wl,--dynamic-linker=/lib/ld-zeroos.so", "-Wl,--hash-style=sysv",
         "-Wl,--allow-shlib-undefined",
         "-o", main,
         "userspace/loader/dyn_main_start.S", "userspace/loader/dyn_main.c",
         "-L", directory, "-ldynstub"])
    return loader, main, lib


def test_image_contract(directory):
    loader, main, lib = build_images(directory)

    # Interpreter: ET_DYN with NO PT_INTERP - the kernel maps it directly
    # and bootstraps it through the DT_RELA contract (no chained loader).
    interp = Elf(loader)
    assert interp.e_type == 3, "interpreter must be ET_DYN"
    assert interp.interp() is None, "interpreter must not carry PT_INTERP"
    assert not interp.segments(Elf.PT_INTERP), "interpreter has PT_INTERP"
    interp_tags = interp.dynamic()
    assert 4 in interp_tags, "interpreter needs DT_HASH (SYSV-only loader)"
    assert set(interp.rela_types(interp_tags)) <= {0, 8}, \
        "interpreter bootstrap set must be NONE/RELATIVE only"
    assert interp.e_entry != 0, "interpreter needs an entry point"
    assert interp.entry_in_executable_load(), \
        "interpreter entry must land in an executable PT_LOAD"

    # PT_INTERP executable: exact interpreter path, preloaded NEEDED,
    # PLT machinery, and only the v1 relocation set.
    program = Elf(main)
    assert program.e_type == 3, "dynamic main must be ET_DYN (PIE)"
    assert program.interp() == "/lib/ld-zeroos.so", \
        "main PT_INTERP must be /lib/ld-zeroos.so"
    main_tags = program.dynamic()
    assert 1 in main_tags, "main needs DT_NEEDED"
    assert program.dynstr(main_tags, main_tags[1]) == "libdynstub.so"
    assert 2 in main_tags and main_tags[2] > 0, "main needs DT_PLTRELSZ"
    assert 23 in main_tags, "main needs DT_JMPREL"
    assert 20 in main_tags and main_tags[20] == 7, \
        "DT_PLTREL must be DT_RELA"
    main_types = program.rela_types(main_tags)
    assert main_types, "main must carry relocations"
    # v2 contract (DYNAMIC_LINKING.md section 8): the main set plus TLS,
    # COPY, and ifunc indirection.
    assert set(main_types) <= {0, 1, 5, 6, 7, 8, 10, 11, 16, 17, 18, 36,
                               37}, \
        "main reloc set outside the v2 contract: %s" % sorted(
            set(main_types))
    assert 7 in main_types, "main needs JUMP_SLOT relocations"
    assert 37 in main_types, "main needs the ifunc IRELATIVE relocation"
    assert program.segments(7), "main must carry PT_TLS for static TLS"
    assert program.entry_in_executable_load(), \
        "main entry must land in an executable PT_LOAD"

    # Preloaded shared object: soname, SYSV hash, symbol-bearing relocations.
    shared = Elf(lib)
    assert shared.e_type == 3, "shared object must be ET_DYN"
    shared_tags = shared.dynamic()
    assert 14 in shared_tags, "library needs DT_SONAME"
    assert shared.dynstr(shared_tags, shared_tags[14]) == "libdynstub.so"
    assert 4 in shared_tags, "library needs DT_HASH (SYSV-only loader)"
    assert 6 in shared_tags, "library needs DT_SYMTAB"
    shared_types = shared.rela_types(shared_tags)
    assert shared_types, "library must carry relocations"
    assert set(shared_types) <= {0, 6, 7, 8, 16, 17}, \
        "library reloc set outside the v2 contract: %s" % sorted(
            set(shared_types))
    assert 6 in shared_types, "library GLOB_DAT relocations expected"
    assert {16, 17} <= set(shared_types), \
        "library needs DTPMOD64/DTPOFF64 for its PT_TLS block"
    assert shared.segments(7), "library must carry PT_TLS"
    # Shared objects carry e_entry 0; the kernel waives the
    # entry-in-executable-segment rule for library loads only
    # (ZEROOS_ELF_LOAD_ALLOW_NO_ENTRY).
    assert shared.e_entry == 0, "test library must have e_entry 0"


def test_host_suites(directory):
    directory = Path(directory)
    run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Ikernel",
         "tests/elf_dynamic_test.c", "kernel/elf_dynamic.c",
         "-o", directory / "elf-dynamic-test"])
    run([directory / "elf-dynamic-test"])
    run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror",
         "-Iuserspace/include", "-Ikernel", "-Iuserspace/loader",
         "tests/loader_reloc_test.c", "userspace/loader/dynlink.c",
         "-o", directory / "loader-reloc-test"])
    run([directory / "loader-reloc-test"])
    run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Ikernel",
         "tests/spawn2_preflight_test.c", "kernel/elf_dynamic.c",
         "-o", directory / "spawn2-preflight-test"])
    run([directory / "spawn2-preflight-test",
         directory / "dyn_main.elf", directory / "zeroos-ld.so",
         directory / "libdynstub.so"])


def test_wiring():
    milestones = (ROOT / "tools/boot_milestones.txt").read_text()
    assert "ZEROOS: dynamic link relocation passed (stub=42)." in milestones
    assert "ZEROOS: session dynamic link self-test passed." in milestones

    makefile = (ROOT / "Makefile").read_text()
    assert "dynamic-linker-test" in makefile
    assert '--strict "Dynamic linker=QEMU_CERTIFIED"' in makefile
    assert "SESSION_DEPS += $(BUILD)/dynamic_images.h" in makefile
    assert "$(BUILD)/elf_dynamic.o" in makefile
    assert "$(BUILD)/dynamic_images.h" in makefile

    workflow = (ROOT / ".github/workflows/build.yml").read_text()
    assert "tools/test_dynamic_linker.py" in workflow, \
        "CI must run the dynamic linker suite"

    cert = (ROOT / "tools/stage2_userspace_cert.sh").read_text()
    assert "exec_spawn2" in cert
    assert "elf_dynamic_bootstrap" in cert
    assert "dyn_apply_relocations" in cert
    assert "ZEROOS_ELF_LOAD_ALLOW_INTERP" in cert

    session = (ROOT / "userspace/session/session.c").read_text()
    assert "zeroos_spawn2" in session
    assert "session dynamic link self-test passed" in session
    assert "dyn_image_main" in session

    design = ROOT / "docs/ZEROOS_MASTER/DYNAMIC_LINKING.md"
    assert design.exists(), "design doc must exist"
    design_text = design.read_text()
    assert "SPAWN2" in design_text
    assert "AT_BASE" in design_text

    matrix = (ROOT / "tools/completion_matrix.py").read_text()
    assert "Dynamic linker" in matrix, "completion matrix row must exist"

    embed = (ROOT / "tools/embed_elf.py").read_text()
    assert "dyn_image_loader" in embed

    # Shared objects have e_entry 0: library loads must waive the
    # entry-in-executable-segment rule, main/interpreter must not.
    elf_c = (ROOT / "kernel/elf.c").read_text()
    assert "ZEROOS_ELF_LOAD_ALLOW_NO_ENTRY" in elf_c
    exec_c = (ROOT / "kernel/exec.c").read_text()
    lib_call = ("ZEROOS_ELF_LOAD_ALLOW_DYNAMIC|\n"
                "                                      ZEROOS_ELF_LOAD_ALLOW_NO_ENTRY")
    assert lib_call in exec_c, "library loads must waive the entry rule"

    # FS_BASE is CPU-local state: every scheduler path that dispatches a user
    # task must install that thread's TLS pointer before returning to user mode.
    task_c = (ROOT / "kernel/task.c").read_text()
    fs_activate = task_c[
        task_c.index("static void task_activate_fs_base("):
        task_c.index("static void task_idle_entry(")
    ]
    assert "cpu_write_msr(MSR_FS_BASE,task->thread->fs_base)" in fs_activate
    cooperative_dispatch = task_c[
        task_c.index("static void dispatch_locked("):
        task_c.index("int task_system_init(")
    ]
    assert "task_activate_fs_base(target);" in cooperative_dispatch
    irq_dispatch = task_c[
        task_c.index("uint64_t task_reschedule_from_interrupt("):
        task_c.index("void task_scheduler_tick(")
    ]
    assert "task_activate_fs_base(target);" in irq_dispatch


def main():
    with tempfile.TemporaryDirectory(prefix="zeroos-dynlink-") as tmp:
        test_image_contract(tmp)
        test_host_suites(tmp)
    test_wiring()
    print("test_dynamic_linker: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
