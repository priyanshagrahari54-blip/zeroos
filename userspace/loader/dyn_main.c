#include <zeroos/syscall.h>

/* Test dynamic executable: reached only through zeroos-ld.so after the
 * preload scope has been relocated.  Reaching exit status 42 proves:
 *   - the PLT call            -> R_X86_64_JUMP_SLOT,
 *   - the address-taken call  -> R_X86_64_GLOB_DAT,
 *   - the library's own data  -> R_X86_64_RELATIVE inside the preload,
 * and the milestone line itself proves this image ran at its biased
 * entry point. */

extern int dynstub_answer(void);
extern int dynstub_data_value(void);

int dyn_c_main(void) {
    static const char milestone[]=
        "ZEROOS: dynamic link relocation passed (stub=42).\n";
    int (*answer_function)(void)=dynstub_answer;
    int answer=answer_function();
    int data=dynstub_data_value();
    if (answer==42 && data==7) {
        (void)zeroos_write(1,milestone,sizeof(milestone)-1U);
        return 42;
    }
    return 1;
}
