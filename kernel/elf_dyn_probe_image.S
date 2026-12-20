/* Embedded Stage 2 dynamic-executable probe pair: an ET_DYN PIE that calls
 * a shared object symbol through the PLT, and the shared object itself.
 * Built by the Makefile from userspace/elfprobe/ and embedded here so
 * kernel/elf_dynload.c can map, relocate and run them in Ring 3. */
    .section .rodata
    .balign 16
    .globl elf_dyn_probe_main_start
    .globl elf_dyn_probe_main_end
elf_dyn_probe_main_start:
    .incbin ELF_DYN_PROBE_MAIN
elf_dyn_probe_main_end:
    .balign 16
    .globl elf_dyn_probe_lib_start
    .globl elf_dyn_probe_lib_end
elf_dyn_probe_lib_start:
    .incbin ELF_DYN_PROBE_LIB
elf_dyn_probe_lib_end:
    .section .note.GNU-stack, "", @progbits
