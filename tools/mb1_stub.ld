/* Link script for the ELF32 Multiboot1 stub.
 * Text lives at 0x600000; the embedded kernel blob is placed at
 * 16 MiB so the stub stays clear of the kernel's 1 MiB load address and
 * the low-memory BIOS/EBDA regions. QEMU loads by physical address. */
ENTRY(_start)

SECTIONS
{
    . = 0x600000;

    .multiboot :
    {
        KEEP(*(.multiboot))
    }

    .text :
    {
        *(.text*)
    }

    . = 0x1000000;

    .rodata :
    {
        *(.rodata*)
    }

    .data :
    {
        *(.data*)
    }

    .bss :
    {
        *(.bss*)
        *(COMMON)
    }

    /DISCARD/ :
    {
        *(.note*)
        *(.comment*)
        *(.eh_frame*)
    }
}
