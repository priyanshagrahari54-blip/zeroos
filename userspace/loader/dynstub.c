/* libdynstub.so: the shared object the test dynamic executable links
 * against.  Its symbols cross the PLT/GOT (JUMP_SLOT/GLOB_DAT) and its
 * writable globals prove per-module RELATIVE relocations. */

int dynstub_data=7;

int dynstub_answer(void) {
    return 42;
}

/* Data crosses the boundary through an accessor to keep the reference
 * deterministic; v2 now also accepts R_X86_64_COPY when the linker
 * chooses it (DYNAMIC_LINKING.md section 8). */
int dynstub_data_value(void) {
    return dynstub_data;
}

/* Symbol defined by the ZeroOS loader at runtime (dynlink.c
 * special-cases the name when it binds JUMP_SLOT relocations).  The
 * weak declaration keeps this shared object from gaining a DT_NEEDED on
 * the host dynamic linker, which elf_dynamic_check_needed rejects. */
extern void *__tls_get_addr(void *ti) __attribute__((weak));

/* Cross-module static TLS: the executable reads this through a general-
 * dynamic / TLSDESC sequence that resolves against the preload's PT_TLS
 * block (module id 2). */
__thread volatile int dynstub_tls=7;

int dynstub_tls_value(void) {
    return (int)dynstub_tls;
}
