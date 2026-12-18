.section .text.ap_trampoline,"ax"

.global ap_trampoline_start
.global ap_trampoline_end
.global ap_trampoline_cr3
.global ap_trampoline_entry
.global ap_trampoline_stack
.global ap_trampoline_cpu_id
.global ap_trampoline_gdt_ptr
.global ap_trampoline_gdt
.global ap_trampoline_protected
.global ap_trampoline_protected_far

.code16
ap_trampoline_start:
    cli
    movw $0xe9, %dx
    movb $'r', %al
    outb %al, %dx
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss

    /* Compute the physical address of the copied trampoline from CS:0. */
    xorl %eax, %eax
    movw %cs, %ax
    shll $4, %eax
    movl %eax, %edx
    addl $(ap_trampoline_gdt_ptr-ap_trampoline_start+2), %edx
    movl %eax, %ecx
    addl $(ap_trampoline_gdt-ap_trampoline_start), %ecx
    movl %ecx, (%edx)

    movl %eax, %edx
    addl $(ap_trampoline_gdt_ptr-ap_trampoline_start), %edx
    lgdtl (%edx)
    movl %eax, %ebx
    movw $0xe9, %dx
    movb $'g', %al
    outb %al, %dx
    movl %ebx, %eax

    movl %eax, %edx
    addl $(ap_trampoline_cr3-ap_trampoline_start), %edx
    movl (%edx), %eax
    movl %eax, %cr3
    movw $0xe9, %dx
    movb $'q', %al
    outb %al, %dx

    /* Keep an absolute protected-mode stack ready before PE is enabled. */
    movl %ebx, %esp
    addl $0x1f0, %esp
    movw $0xe9, %dx
    movb $'e', %al
    outb %al, %dx
    movl %ebx, %edx
    addl $(ap_trampoline_protected_far-ap_trampoline_start), %edx

    movl %cr0, %eax
    orl $0x00000001, %eax
    movl %eax, %cr0
    ljmpl *(%edx)

.code32
ap_trampoline_protected:
    movw $0xe9, %dx
    movb $'p', %al
    outb %al, %dx
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss

    movl %cr4, %eax
    orl $0x00000620, %eax
    movl %eax, %cr4

    /* Enable long mode on every AP. NX is optional, so probe the extended
     * CPUID leaf before touching EFER.NXE; shared page-table construction
     * applies the same capability policy on the BSP. */
    movl $0xc0000080, %ecx
    rdmsr
    orl $0x00000100, %eax
    wrmsr
    movl $0x80000000, %eax
    cpuid
    cmpl $0x80000001, %eax
    jb .Lno_ap_nx
    movl $0x80000001, %eax
    cpuid
    testl $0x00100000, %edx
    jz .Lno_ap_nx
    movl $0xc0000080, %ecx
    rdmsr
    orl $0x00000800, %eax
    wrmsr
.Lno_ap_nx:

    movl %cr0, %eax
    /* Clear CD, NW, EM and TS: each AP must be able to execute the first
     * FXSAVE64/FXRSTOR64 after long-mode entry without a lazy-FPU #NM. */
    andl $~0x6000000c, %eax
    orl $0x80010023, %eax
    movl %eax, %cr0

    /* Code and data descriptors are flat; recover the copied page's physical
     * address from the absolute protected-mode instruction pointer. */
    call 1f
1:
    popl %eax
    subl $(1b-ap_trampoline_start), %eax
    addl $(ap_trampoline_long-ap_trampoline_start), %eax
    pushl $0x18
    pushl %eax
    lret

.code64
ap_trampoline_long:
    movw $0xe9, %dx
    movb $'l', %al
    outb %al, %dx
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss

    movw $0xe9, %dx
    movb $'c', %al
    outb %al, %dx

    leaq ap_trampoline_stack(%rip), %rsi
    movq (%rsi), %rsp
    andq $-16, %rsp
    subq $8, %rsp

    leaq ap_trampoline_cpu_id(%rip), %rsi
    movl (%rsi), %edi

    leaq ap_trampoline_entry(%rip), %rsi
    movq (%rsi), %rax
    jmp *%rax

.align 8
ap_trampoline_cr3:
    .quad 0
ap_trampoline_entry:
    .quad 0
ap_trampoline_stack:
    .quad 0
ap_trampoline_cpu_id:
    .long 0
    .long 0

.align 8
ap_trampoline_protected_far:
    .long 0
    .word 0

.align 8
ap_trampoline_gdt_ptr:
    .word ap_trampoline_gdt_end-ap_trampoline_gdt-1
    .long 0

.align 8
ap_trampoline_gdt:
    .quad 0x0000000000000000
    /* 32-bit protected-mode code. */
    .quad 0x00cf9a000000ffff
    /* Flat data. */
    .quad 0x00cf92000000ffff
    /* 64-bit long-mode code. */
    .quad 0x00af9a000000ffff
ap_trampoline_gdt_end:

ap_trampoline_end:
.section .note.GNU-stack,"",@progbits
