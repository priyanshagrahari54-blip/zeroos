/* Hosted execution of real process-policy code with scheduler/VMM stubs.
 * This does not replace Ring-3, SMP-race or filesystem-boundary tests. */
#include <stdint.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "process.h"
#include "syscall.h"

void spinlock_init(struct spinlock *l) { l->value=0; l->contention=0; }
uint64_t spin_lock_irqsave(struct spinlock *l) { (void)l; return 0; }
void spin_unlock_irqrestore(struct spinlock *l,uint64_t f) { (void)l; (void)f; }
void wait_queue_init(struct wait_queue *q) { memset(q,0,sizeof(*q)); }
int vmm_space_create(struct vmm_space *s) { memset(s,0,sizeof(*s)); return 0; }

int main(void) {
    process_id_t parent_id,child_id;
    struct process *p,*c;
    uint64_t mask=(1ULL<<ZEROOS_SYS_EXIT)|(1ULL<<ZEROOS_SYS_OPEN);
    assert(process_system_init()==0);
    assert(process_create(0,&parent_id)==0);
    p=process_lookup(parent_id); assert(p);
    assert(p->syscall_allow_mask==ZEROOS_SYSCALL_MASK_ALL);
    assert(process_sandbox_set_fs_root(p,"/ram")==0);
    assert(process_sandbox_set_fs_root(p,"/ram/../data")==-ZEROOS_EINVAL);
    assert(process_sandbox_set_fs_root(p,"/ram//child")==-ZEROOS_EINVAL);
    assert(process_sandbox_set_fs_root(p,"/ram/")==-ZEROOS_EINVAL);
    assert(process_sandbox_set_fs_root(p,"/ramdisk")==-ZEROOS_EPERM);
    assert(process_sandbox_set_fs_root(p,"/")==-ZEROOS_EPERM);
    assert(process_sandbox_set_fs_root(p,"/ram/app")==0);
    assert(process_sandbox_restrict_syscalls(p,mask)==0);
    assert(process_sandbox_check_syscall(p,ZEROOS_SYS_OPEN)==1);
    assert(process_sandbox_check_syscall(p,ZEROOS_SYS_SETCRED)==0);
    assert(p->sandbox_denials==1);
    assert(process_sandbox_restrict_syscalls(p,ZEROOS_SYSCALL_MASK_ALL)==-ZEROOS_EPERM);
    assert(process_sandbox_restrict_syscalls(p,1ULL<<ZEROOS_SYS_OPEN)==-ZEROOS_EINVAL);
    assert(process_sandbox_restrict_syscalls(p,mask|(1ULL<<63))==-ZEROOS_EINVAL);
    assert(process_create(p,&child_id)==0);
    c=process_lookup(child_id); assert(c);
    assert(c->syscall_allow_mask==mask);
    assert(!strcmp(c->sandbox_fs_root,"/ram/app"));
    assert(process_sandbox_set_fs_root(c,"/ram")==-ZEROOS_EPERM);
    assert(process_sandbox_set_fs_root(c,"/ram/app/sub")==0);
    assert(process_sandbox_restrict_syscalls(c,1ULL<<ZEROOS_SYS_EXIT)==0);
    assert(process_sandbox_check_syscall(c,ZEROOS_SYS_OPEN)==0);
    assert(process_sandbox_check_syscall(p,ZEROOS_SYS_OPEN)==1);
    c->thread_count=1;
    assert(process_sandbox_set_fs_root(c,"/ram/app/sub/x")==-ZEROOS_EPERM);
    c->thread_count=0;
    c->creating_threads=1;
    assert(process_sandbox_set_fs_root(c,"/ram/app/sub/x")==-ZEROOS_EPERM);
    c->creating_threads=0;
    c->sandbox_denials=UINT32_MAX;
    process_sandbox_note_denial(c);
    assert(c->sandbox_denials==UINT32_MAX);
    assert(process_sandbox_restrict_syscalls((struct process *)(uintptr_t)1,mask)==-ZEROOS_EINVAL);
    assert(process_sandbox_check_syscall((struct process *)(uintptr_t)1,0)==0);
    puts("process sandbox policy tests: PASS");
    return 0;
}
