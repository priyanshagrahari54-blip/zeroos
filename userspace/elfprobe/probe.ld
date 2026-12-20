/* ZEROOS dynamic probe executable: ET_DYN PIE. The linker lays the PT_LOAD
 * segments out at virtual address 0 with the program-header table in the
 * first page (so the image runs at bias ZEROOS_DYN_LOAD_BASE); the PT_INTERP
 * entry is produced by `ld --dynamic-linker /zeroos/loader`. Separate R-X /
 * R-W loads (W^X), page aligned, below the user stack page. */
ENTRY(_start)
PHDRS {
    interp PT_INTERP FLAGS(4);
    text PT_LOAD FLAGS(5);
    data PT_LOAD FLAGS(6);
    dynamic PT_DYNAMIC FLAGS(6);
}
SECTIONS {
    . = 0;
    .interp : { *(.interp) } :text :interp
    .hash : { *(.hash) } :text
    .gnu.hash : { *(.gnu.hash) } :text
    .dynsym : { *(.dynsym) } :text
    .dynstr : { *(.dynstr) } :text
    .rela.plt : { *(.rela.plt) *(.rela.*) } :text
    .text : { *(.text.start) *(.plt) *(.plt.*) *(.text .text.*) *(.rodata .rodata.*) } :text
    . = ALIGN(4096);
    .dynamic : { *(.dynamic) } :data :dynamic
    .got : { *(.got) *(.got.plt) } :data
    .data : { *(.data .data.*) } :data
    .bss : { *(.bss .bss.*) *(COMMON) } :data
    ASSERT(. < 0x00007f00001ff000, "dynamic probe image overlaps the user stack page")
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
