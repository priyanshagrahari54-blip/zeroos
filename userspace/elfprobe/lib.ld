/* Shared object layout: ET_DYN linked at virtual address 0 so the loader can
 * place it anywhere by bias; one R-X and one R-W load, page aligned, matching
 * the loader's W^X page policy. */
ENTRY(zeroos_dyn_probe_helper)
PHDRS {
    text PT_LOAD FLAGS(5);
    data PT_LOAD FLAGS(6);
    dynamic PT_DYNAMIC FLAGS(6);
}
SECTIONS {
    . = 0;
    .hash : { *(.hash) } :text
    .gnu.hash : { *(.gnu.hash) } :text
    .dynsym : { *(.dynsym) } :text
    .dynstr : { *(.dynstr) } :text
    .text : { *(.text.start) *(.text .text.*) *(.rodata .rodata.*) } :text
    . = ALIGN(4096);
    .dynamic : { *(.dynamic) } :data :dynamic
    .got : { *(.got) *(.got.plt) } :data
    .data : { *(.data .data.*) } :data
    .bss : { *(.bss .bss.*) *(COMMON) } :data
    ASSERT(. < 0x200000, "shared object spans more than one load window")
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
