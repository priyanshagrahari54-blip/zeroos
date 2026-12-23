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
extern int dynstub_tls_value(void);

/* Local static TLS (module 1, nearest the thread pointer).  volatile
 * keeps the compiler from constant-folding the read against the initial
 * value, so the image really performs a TLS load at runtime. */
static __thread volatile int dyn_main_tls=5;

/* ifunc: the loader must call the resolver eagerly and store its result
 * (R_X86_64_IRELATIVE, DYNAMIC_LINKING.md section 8). */
static int dyn_ifunc_impl(void) {
    return 11;
}
static int (*dyn_ifunc_resolver(void))(void) {
    return dyn_ifunc_impl;
}
__attribute__((ifunc("dyn_ifunc_resolver"))) int dyn_ifunc(void);

int dyn_c_main(void) {
    static const char milestone[]=
        "ZEROOS: dynamic link relocation passed (stub=42).\n";
    int (*answer_function)(void)=dynstub_answer;
    int answer=answer_function();
    int data=dynstub_data_value();
    int local_tls=(int)dyn_main_tls;
    int foreign_tls=dynstub_tls_value();
    int ifunc_value=dyn_ifunc();
    if (answer==42 && data==7 && local_tls==5 && foreign_tls==7 &&
        ifunc_value==11) {
        (void)zeroos_write(1,milestone,sizeof(milestone)-1U);
        return 42;
    }
    return 1;
}
