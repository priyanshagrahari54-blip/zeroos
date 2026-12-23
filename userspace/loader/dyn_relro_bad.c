/* dyn_relro_bad.c: negative companion for the v2 RELRO gate.
 *
 * The loader downgrades every PT_GNU_RELRO page to read-only right after
 * relocations and before entering the image (DYNAMIC_LINKING.md section
 * 7).  This executable stores into a .data.rel.ro variable - a write the
 * ELF contract places inside the RELRO range - so the kernel must take a
 * page fault instead of letting the store succeed.  The session waits
 * for the child and expects exit status 0x100 + 14 = 270 (interrupts.c:
 * faulted thread exits with 0x100 + vector).
 *
 * The image is self-contained (no DT_NEEDED), carries PT_INTERP so the
 * loader runs, and one RELATIVE relocation keeps the pointer in
 * .data.rel.ro.
 */

int relro_target_a=1;
int relro_target_b=2;

/* Placed in .data.rel.ro: the loader's MPROTECT makes this page
 * read-only before the entry point runs. */
int *relro_slot __attribute__((section(".data.rel.ro")))=&relro_target_a;

void dyn_relro_entry(void);

void dyn_relro_entry(void) {
    /* The store faults when RELRO holds; making the value differ keeps
     * the compiler from folding the write away. */
    relro_slot=&relro_target_b;
    /* Unreachable under a correct loader.  A loader that skipped the
     * downgrade must still exit cleanly so the boot test reports a
     * status mismatch instead of hanging. */
    __asm__ volatile (
        "movl %0, %%edi\n\t"
        "movl $1, %%eax\n\t"
        "int $0x80\n\t"
        :
        : "i" (0)
        : "eax", "edi", "memory");
    for (;;) {
        __asm__ volatile ("jmp ." ::: "memory");
    }
}
