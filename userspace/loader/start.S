/* zeroos-ld.so entry: the kernel starts the thread here with RSP pointing
 * at argc.  Pass the untouched stack pointer to loader_main (it parses
 * argc/argv/envp/auxv from there) while aligning our own call frame. */
    .section .text.start, "ax"
    .globl _start
_start:
    xorq %rbp, %rbp
    movq %rsp, %rdi
    andq $-16, %rsp
    call loader_main
1:  jmp 1b                  /* loader_main transfers control, never returns */
    .section .note.GNU-stack, "", @progbits
