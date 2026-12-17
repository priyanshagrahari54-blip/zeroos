#ifndef ZEROOS_ELF_DYNLOAD_H
#define ZEROOS_ELF_DYNLOAD_H

#include "types.h"

struct process;

/*
 * ZEROOS kernel-side dynamic loader (Stage 2: dynamic ELFs).
 *
 * Pairs with kernel/elf_dynamic.{h,c}: that module parses ELF images and
 * computes relocation plans without touching memory; this module maps the
 * segments of an ET_DYN executable and its shared objects into a process
 * address space, applies the planned relocations, and returns the entry
 * point to start.
 *
 * Scope of this landing: the executable and its NEEDED object are a matched,
 * kernel-embedded pair (same model as the embedded session and storage
 * probes). Symbols are resolved eagerly at load time, so the pair executes
 * without a lazy PLT resolver. A future user-space runtime loader at the
 * PT_INTERP path builds on the same `zeroos_dyn_parse` / `lookup_symbol` /
 * `plan_relocs` core; lazy binding is not claimed here.
 */

int elf_dynload_system_init(void);

/*
 * Load `main_image`/`main_size` (an ET_DYN executable whose PT_INTERP is the
 * policy loader and whose single DT_NEEDED is `lib_name`) and
 * `lib_image`/`lib_size` (that shared object) into `process`, apply
 * relocations, and publish `entry_out`. Returns 0 on success, a negative
 * ZEROOS_DYN_* code otherwise; on failure every page mapped by this call is
 * unmapped again.
 */
int elf_dynload_apply(struct process *process, const void *main_image,
                      uint64_t main_size, const void *lib_image,
                      uint64_t lib_size, const char *lib_name,
                      uint64_t *entry_out);

/*
 * Certification probe: load the kernel-embedded dynamic executable and its
 * shared object into a fresh uid-0 process, start it at the computed entry,
 * reap it like any other Ring-3 process, and return its exit status (0 on
 * success). Requires the page-cache/VFS layer to be initialized (the probe
 * prints through the write syscall; the embedded probe only needs the
 * serial/VFS console, which the existing storage-less path provides).
 */
int elf_dynload_run_probe(void);

#endif /* ZEROOS_ELF_DYNLOAD_H */
