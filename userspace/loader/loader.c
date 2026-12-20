#include "dynlink.h"

/* zeroos-ld.so: the dynamic interpreter (DYNAMIC_LINKING.md section 8).
 *
 * The kernel maps this image, applies its R_X86_64_RELATIVE bootstrap
 * relocations, and starts the thread here with the standard initial stack.
 * This file parses that stack, builds the module scope from the ZEROOS
 * preload table, runs the relocation engine over every module, and jumps
 * to AT_ENTRY with the original stack pointer. */

/* Identity pointer whose address is taken: this forces an
 * R_X86_64_RELATIVE relocation into the loader image, so the kernel's
 * interpreter bootstrap (DYNAMIC_LINKING.md section 6) is load-bearing.
 * The volatile qualifier stops the compiler from constant-folding the
 * pointer away; loader_main compares the loaded value against AT_BASE
 * without dereferencing it, so an unrelocated image fails closed with a
 * message instead of faulting. */
static const char loader_name[]="zeroos-ld";
static const char *volatile loader_identity=loader_name;

static void dyn_die(uint64_t code, const char *message) {
    static const char prefix[]="ZEROOS: dynamic loader: ";
    static const char suffix[]="\n";
    uint64_t length=0;
    while (message[length])
        ++length;
    (void)zeroos_write(1,prefix,sizeof(prefix)-1U);
    (void)zeroos_write(1,message,length);
    (void)zeroos_write(1,suffix,1U);
    zeroos_exit(code);
    for (;;) {
        __asm__ volatile ("hlt");
    }
}

__attribute__((noreturn)) static void dyn_jump(uint64_t entry,
                                               uint64_t stack_pointer) {
    __asm__ volatile (
        "movq %0, %%rsp\n\t"
        "jmpq *%1\n\t"
        :
        : "r"(stack_pointer),"r"(entry)
        : "memory");
    __builtin_unreachable();
}

static uint64_t dyn_count_env(uint64_t *envp) {
    uint64_t count=0;
    while (count<1024U && envp[count])
        ++count;
    if (count==1024U)
        dyn_die(DYN_EXIT_AUXV,"environment vector unterminated");
    return count;
}

void loader_main(uint64_t *stack) {
    static struct dyn_module modules[DYN_MAX_MODULES];
    uint64_t argc;
    uint64_t *envp;
    uint64_t *auxv;
    uint64_t at_phdr=0;
    uint64_t at_phent=0;
    uint64_t at_phnum=0;
    uint64_t at_pagesz=0;
    uint64_t at_base=0;
    uint64_t at_entry=0;
    uint64_t at_table=0;
    uint64_t at_tls=0;
    uint64_t main_base=0;
    uint32_t library_count;
    uint32_t module_count;
    uint64_t pairs=0;

    if (!stack)
        dyn_die(DYN_EXIT_AUXV,"missing initial stack");
    argc=stack[0];
    if (argc>1024U)
        dyn_die(DYN_EXIT_AUXV,"argc out of range");
    envp=stack+argc+2U; /* argc, argv[argc+1], then envp */
    auxv=envp+dyn_count_env(envp)+1U;

    for (; pairs<64U; ++pairs) {
        uint64_t type=auxv[pairs*2U];
        uint64_t value=auxv[pairs*2U+1U];
        if (type==0) /* AT_NULL */
            break;
        switch (type) {
        case 3: at_phdr=value; break;
        case 4: at_phent=value; break;
        case 5: at_phnum=value; break;
        case 6: at_pagesz=value; break;
        case 7: at_base=value; break;
        case 9: at_entry=value; break;
        case ZEROOS_AUXV_ZO_PRELOAD_TABLE: at_table=value; break;
        case ZEROOS_AUXV_ZO_TLS: at_tls=value; break;
        default: break;
        }
    }
    if (pairs==64U || !at_phdr || !at_entry || !at_table || !at_base ||
        at_phent!=sizeof(struct zeroos_elf64_phdr) ||
        at_phnum==0 || at_phnum>DYN_MAX_SEGMENTS ||
        at_pagesz!=4096U)
        dyn_die(DYN_EXIT_AUXV,"dynamic auxiliary vector incomplete");

    /* The identity pointer must have been rebased by the kernel
     * bootstrap: its runtime value sits inside this interpreter's own
     * image at AT_BASE.  A link-time value proves the bootstrap did not
     * run (or ran on the wrong image). */
    {
        uint64_t identity=(uint64_t)(uintptr_t)loader_identity;
        if (identity<at_base || identity>=at_base+0x4000000ULL)
            dyn_die(DYN_EXIT_PARSE,"interpreter image not relocated");
    }

    {
        const struct zeroos_zo_preload_table *table=
            (const struct zeroos_zo_preload_table *)(uintptr_t)at_table;
        if (table->count>ZEROOS_SPAWN2_MAX_LIBRARIES)
            dyn_die(DYN_EXIT_AUXV,"preload table count out of range");
        library_count=(uint32_t)table->count;
        module_count=library_count+1U;

        /* Main load bias: AT_PHDR is the runtime phdr table and PT_PHDR
         * carries its link-time address (kernel contract, section 4). */
        uint32_t phdr_found=0;
        for (uint32_t i=0; i<at_phnum; ++i) {
            const struct zeroos_elf64_phdr *program=
                (const struct zeroos_elf64_phdr *)(uintptr_t)
                (at_phdr+(uint64_t)i*sizeof(struct zeroos_elf64_phdr));
            if (program->type==ZEROOS_ELF_PT_PHDR) {
                if (program->virtual_address>at_phdr)
                    dyn_die(DYN_EXIT_PARSE,"PT_PHDR address mismatch");
                main_base=at_phdr-program->virtual_address;
                phdr_found=1;
                break;
            }
        }
        if (!phdr_found || main_base==0)
            dyn_die(DYN_EXIT_PARSE,"PT_PHDR missing for main image");

        for (uint32_t i=0; i<library_count; ++i) {
            int rc;
            if (!table->entries[i].phdr || !table->entries[i].phnum)
                dyn_die(DYN_EXIT_PARSE,"preload entry incomplete");
            rc=dyn_module_init(&modules[i],table->entries[i].base,
                               table->entries[i].phdr,
                               table->entries[i].phnum);
            if (rc!=DYN_EXIT_OK)
                dyn_die((uint64_t)rc,"preload dynamic section");
        }
        {
            int rc=dyn_module_init(&modules[library_count],main_base,
                                   at_phdr,at_phnum);
            if (rc!=DYN_EXIT_OK)
                dyn_die((uint64_t)rc,"main dynamic section");
        }

        /* Module ids (DYNAMIC_LINKING.md section 8): main = 1, then
         * libraries in spawn order, matching the kernel's tpoff slots
         * (slot 0 = main). */
        modules[library_count].module_id=1;
        for (uint32_t i=0; i<library_count; ++i)
            modules[i].module_id=2U+i;

        /* Static-TLS description from the kernel (auxv).  Its absence
         * means no image carried PT_TLS; TLS relocations then fail
         * closed below. */
        if (at_tls) {
            const struct zeroos_zo_tls *tls=
                (const struct zeroos_zo_tls *)(uintptr_t)at_tls;
            if (tls->module_count!=module_count ||
                (tls->tp==0 && module_count!=0))
                dyn_die(DYN_EXIT_AUXV,"static-TLS description incomplete");
            dyn_tls_init(tls->tp,tls->module_count,tls->tpoff);
        }

        {
            int rc=dyn_check_needed(&modules[library_count],modules,
                                    module_count,library_count);
            if (rc!=DYN_EXIT_OK)
                dyn_die((uint64_t)rc,"DT_NEEDED not preloaded");
        }
        for (uint32_t i=0; i<module_count; ++i) {
            int rc=dyn_apply_relocations(&modules[i],modules,module_count);
            if (rc!=DYN_EXIT_OK)
                dyn_die((uint64_t)rc,"relocation failed");
        }

        /* RELRO: after EVERY relocation (COPY and ifunc results
         * included) the read-only segment class is locked down.  The
         * kernel enforces W^X and per-page presence, so a failure here
         * is fatal and the process exits with DYN_EXIT_RELRO. */
        for (uint32_t i=0; i<module_count; ++i) {
            const struct dyn_module *module=&modules[i];
            if (module->relro_end<=module->relro_start)
                continue;
            if (zeroos_mprotect(module->relro_start,
                                module->relro_end-module->relro_start,
                                ZEROOS_PROT_READ)!=0)
                dyn_die(DYN_EXIT_RELRO,"RELRO downgrade failed");
        }
    }

    dyn_jump(at_entry,(uint64_t)stack);
}
