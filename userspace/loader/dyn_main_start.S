/* Test dynamic executable entry: the loader jumps here with RSP at argc.
 * Run the C body and exit with its status (ZEROOS_SYS_EXIT = 1). */
    .section .text.start, "ax"
    .globl _start
_start:
    xorq %rbp, %rbp
    andq $-16, %rsp
    call dyn_c_main
    movl %eax, %edi
    movq $1, %rax           /* ZEROOS_SYS_EXIT */
    int $0x80
1:  jmp 1b
    .section .note.GNU-stack, "", @progbits
