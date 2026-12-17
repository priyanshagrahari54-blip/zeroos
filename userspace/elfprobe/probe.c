/*
 * ZEROOS Stage 2 dynamic-executable probe.
 *
 * Built as an ET_DYN PIE whose PT_INTERP is the policy loader path and whose
 * single DT_NEEDED is libzero.so.1 (userspace/elfprobe/lib.c). It calls the
 * shared object's exported function through the PLT, so the call only works
 * if the kernel's eager dynamic binder resolved the JUMP_SLOT relocation and
 * wrote the final address into the GOT at load time.
 *
 * It runs in Ring 3 on the syscall ABI only (no libc): the one dependency is
 * a user header plus the shared object symbol.
 */
#include <zeroos/syscall.h>
#include <zeroos/dynprobe.h>

extern int zeroos_dyn_probe_helper(int value);

static uint64_t probe_strlen(const char *text) {
    uint64_t length = 0;
    while (text[length])
        ++length;
    return length;
}

static void probe_write(const char *text) {
    (void)zeroos_write(1, text, probe_strlen(text));
}

int probe_main(void) {
    int value = zeroos_dyn_probe_helper(35);
    if (value != 42) {
        probe_write("ZEROOS: dynamic loader probe FAILED (helper result wrong).\n");
        return 1;
    }
    /* Second call through the resolved GOT slot; a lazy-only binding that
     * forgot to patch the slot would fault or jump to address 0 here. */
    if (zeroos_dyn_probe_helper(1) != 8) {
        probe_write("ZEROOS: dynamic loader probe FAILED (second call).\n");
        return 2;
    }
    probe_write(ZEROOS_ELF_DYN_PROBE_MARKER "\n");
    return 0;
}
