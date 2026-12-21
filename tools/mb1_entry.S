/* Entry for the ELF32 Multiboot1 stub: QEMU jumps here with
 * EAX = 0x2BADB002 (Multiboot1 magic) and EBX = mb1 info pointer. */
.section .text
.global _start
.extern stub_main

_start:
    cli
    movl %ebx, %esi          /* preserve mb1 info across the C call */
    movl %eax, %edi          /* preserve mb1 magic */
    movb $'S', %al
    outb %al, $0xe9
    movl $0x7f0000, %esp     /* temporary stack, inside the QEMU guest RAM */
    andl $-16, %esp
    subl $8, %esp            /* align stack for i386 SysV call boundary */
    pushl %esi               /* arg2: mb_info */
    pushl %edi               /* arg1: mb_magic */
    call stub_main
    addl $16, %esp
    movl %eax, %ecx          /* target ZEROOS entry */
    movb $'J', %al
    outb %al, $0xe9
    movl %esi, %ebx          /* mb1 info restored */
    movl %edi, %eax          /* mb1 magic restored */
    jmp *%ecx

.section .note.GNU-stack,"",@progbits
