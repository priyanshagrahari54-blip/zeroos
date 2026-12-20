#include "exec.h"
#include "elf.h"
#include "elf_dynamic.h"
#include "memory.h"
#include "process.h"
#include "thread.h"
#include "sync.h"
#include "syscall.h"
#include "user.h"
#include "vmm.h"
#include "storage/vfs.h"

struct exec_workspace {
    struct spinlock lock;
    uint8_t initialized;
    uint8_t image[ZEROOS_EXEC_MAX_IMAGE];
    uint8_t stack[VMM_PAGE_SIZE];
    uint8_t strings[ZEROOS_EXEC_MAX_STRING_BYTES];
    uint64_t argument_offsets[ZEROOS_EXEC_MAX_ARGUMENTS];
    uint64_t environment_offsets[ZEROOS_EXEC_MAX_ARGUMENTS];
    uint64_t argument_addresses[ZEROOS_EXEC_MAX_ARGUMENTS];
    uint64_t environment_addresses[ZEROOS_EXEC_MAX_ARGUMENTS];
    uint64_t string_bytes;
    /* SPAWN2 scratch: dynamic-section summaries persist across staging
     * buffer reuse for the cross-module DT_NEEDED check, and the load
     * results carry segment ranges for exactly-once rollback. */
    struct zeroos_dyn_info dyn_main;
    struct zeroos_dyn_info dyn_interp;
    struct zeroos_dyn_info dyn_libs[ZEROOS_SPAWN2_MAX_LIBRARIES];
    struct zeroos_elf_load_result dynamic_results
        [2U+ZEROOS_SPAWN2_MAX_LIBRARIES];
    struct zeroos_zo_preload_table preload;
    /* Filesystem acquisition (DYNAMIC_LINKING.md section 4): names the
     * kernel resolved through the VFS, in library-slot order after the
     * supplied preloads. */
    char acquired_names[ZEROOS_SPAWN2_MAX_LIBRARIES][ZEROOS_DYN_NAME_MAX];
    uint32_t acquired_count;
    uint8_t interp_from_fs;
};

static struct exec_workspace exec_workspace;

#define ZEROOS_AUXV_NULL    0ULL
#define ZEROOS_AUXV_PHDR    3ULL
#define ZEROOS_AUXV_PHENT   4ULL
#define ZEROOS_AUXV_PHNUM   5ULL
#define ZEROOS_AUXV_PAGESZ  6ULL
#define ZEROOS_AUXV_BASE    7ULL
#define ZEROOS_AUXV_ENTRY   9ULL

static int exec_copy_from_user(const struct process *process,
                               uint64_t source, void *destination,
                               uint64_t length) {
    return process_address_space_copy_from(process,source,destination,length)==0
        ? 0 : -ZEROOS_EFAULT;
}

static int exec_copy_string(const struct process *process, uint64_t source,
                            uint64_t offset, uint64_t *length_out) {
    uint64_t length=0;
    if (!source || offset>=ZEROOS_EXEC_MAX_STRING_BYTES)
        return -ZEROOS_EFAULT;
    while (length<ZEROOS_EXEC_MAX_STRING) {
        uint8_t byte=0;
        if (source>~0ULL-length)
            return -ZEROOS_EFAULT;
        int result=exec_copy_from_user(process,source+length,&byte,1);
        if (result!=0)
            return result;
        if (offset+length>=ZEROOS_EXEC_MAX_STRING_BYTES)
            return -ZEROOS_E2BIG;
        exec_workspace.strings[offset+length]=byte;
        ++length;
        if (byte==0) {
            *length_out=length;
            return 0;
        }
    }
    return -ZEROOS_E2BIG;
}

static int exec_stack_push(uint64_t *cursor, uint64_t value) {
    if (!cursor || *cursor<sizeof(value))
        return -ZEROOS_E2BIG;
    *cursor-=sizeof(value);
    for (uint32_t i=0; i<sizeof(value); ++i)
        exec_workspace.stack[*cursor+i]=(uint8_t)(value>>(i*8U));
    return 0;
}

static int exec_stack_copy_string(uint64_t *cursor, uint64_t source_offset,
                                  uint64_t length, uint64_t *address_out) {
    if (!cursor || !address_out || length>*cursor)
        return -ZEROOS_E2BIG;
    *cursor-=length;
    for (uint64_t i=0; i<length; ++i)
        exec_workspace.stack[*cursor+i]=
            exec_workspace.strings[source_offset+i];
    *address_out=ZEROOS_USER_STACK_PAGE+*cursor;
    return 0;
}

/* Build the initial user stack image.  Static spawns pass interp_result and
 * preload as NULL and keep the historical 16-word auxiliary vector with
 * AT_BASE=0.  Dynamic spawns (SPAWN2) add AT_BASE=interpreter bias and one
 * ZEROOS_AUXV_ZO_PRELOAD_TABLE entry whose value points at a table pushed
 * at the very top of the stack image (DYNAMIC_LINKING.md section 7). */
static int exec_build_stack(const struct zeroos_elf_load_result *main_result,
                            const struct zeroos_elf_load_result *interp_result,
                            const struct zeroos_zo_preload_table *preload,
                            const struct zeroos_zo_tls *tls,
                            uint64_t argc, uint64_t envc,
                            uint64_t *stack_pointer_out) {
    uint64_t cursor=VMM_PAGE_SIZE;
    uint64_t auxiliary_words;
    uint64_t total_words;
    uint64_t preload_address=0;
    uint64_t tls_address=0;

    if ((!main_result) ||
        ((interp_result==0)!=(preload==0)) ||
        (preload && preload->count>ZEROOS_SPAWN2_MAX_LIBRARIES))
        return -ZEROOS_EINVAL;
    /* Dynamic children carry the preload table (16 words) and, when a TLS
     * block was built, the zeroos_zo_tls struct (8 words, even so the
     * auxv pair stream stays aligned) plus its auxv pair: 10 more. */
    auxiliary_words=preload ? (tls ? 26ULL : 16ULL) : 14ULL;
    total_words=auxiliary_words+envc+1ULL+argc+1ULL+1ULL;

    for (uint64_t i=0; i<VMM_PAGE_SIZE; ++i)
        exec_workspace.stack[i]=0;
    if (preload) {
        /* Push the table first so it occupies the highest stack bytes and
         * the string/auxv vectors grow below it.  In-memory order after
         * the reverse pushes: count, then entries[0..count) ascending. */
        for (uint64_t i=preload->count; i>0; --i) {
            if (exec_stack_push(&cursor,preload->entries[i-1].phnum)!=0 ||
                exec_stack_push(&cursor,preload->entries[i-1].phdr)!=0 ||
                exec_stack_push(&cursor,preload->entries[i-1].base)!=0)
                return -ZEROOS_E2BIG;
        }
        if (exec_stack_push(&cursor,preload->count)!=0)
            return -ZEROOS_E2BIG;
        preload_address=ZEROOS_USER_STACK_PAGE+cursor;
    }
    if (tls) {
        /* Static-TLS description above AT_NULL, exactly like the preload
         * table: the auxv pair stream must not contain the struct's
         * words, because zero tpoff slots would read as AT_NULL and end
         * the loader's pair walk early (losing AT_ZO_PRELOAD_TABLE).
         * Push order gives memory order tp, module_count, tpoff...,
         * reserved (struct zeroos_zo_tls). */
        if (exec_stack_push(&cursor,0) != 0)      /* reserved, highest */
            return -ZEROOS_E2BIG;
        for (uint64_t i=ZEROOS_SPAWN2_MAX_LIBRARIES+1U; i>0; --i) {
            uint64_t slot=i-1U;
            if (exec_stack_push(&cursor,(uint64_t)tls->tpoff[slot]) != 0)
                return -ZEROOS_E2BIG;
        }
        if (exec_stack_push(&cursor,tls->module_count) != 0 ||
            exec_stack_push(&cursor,tls->tp) != 0)
            return -ZEROOS_E2BIG;
        tls_address=ZEROOS_USER_STACK_PAGE+cursor;
    }
    for (uint64_t i=0; i<envc; ++i) {
        uint64_t offset=exec_workspace.environment_offsets[i];
        uint64_t length=0;
        while (offset+length<exec_workspace.string_bytes &&
               exec_workspace.strings[offset+length]!=0)
            ++length;
        ++length;
        if (exec_stack_copy_string(&cursor,offset,length,
                                   &exec_workspace.environment_addresses[i])!=0)
            return -ZEROOS_E2BIG;
    }
    /* The strings were copied in forward order; their exact order in memory
     * is irrelevant because the vectors below retain each address. Re-copy
     * argument strings from the same immutable workspace after env strings. */
    for (uint64_t i=0; i<argc; ++i) {
        uint64_t offset=exec_workspace.argument_offsets[i];
        uint64_t length=0;
        while (offset+length<exec_workspace.string_bytes &&
               exec_workspace.strings[offset+length]!=0)
            ++length;
        ++length;
        if (exec_stack_copy_string(&cursor,offset,length,
                                   &exec_workspace.argument_addresses[i])!=0)
            return -ZEROOS_E2BIG;
    }

    cursor&=~0xfULL;
    if (total_words&1ULL) {
        if (cursor<sizeof(uint64_t))
            return -ZEROOS_E2BIG;
        cursor-=sizeof(uint64_t);
    }

    /* Push the auxiliary vector from high address to low address. AT_PHDR is
     * zero only when the loader could not prove that the table is mapped;
     * AT_BASE is the interpreter bias for dynamic children and zero for
     * static ones; AT_ENTRY is always the main image's entry.  The ZEROOS
     * preload-table pair is pushed last so it sits at the lowest auxv
     * address, immediately above the envp terminator. */
    if (exec_stack_push(&cursor,0) != 0 ||
        exec_stack_push(&cursor,ZEROOS_AUXV_NULL) != 0 ||
        exec_stack_push(&cursor,main_result->entry) != 0 ||
        exec_stack_push(&cursor,ZEROOS_AUXV_ENTRY) != 0 ||
        exec_stack_push(&cursor,interp_result ?
                        interp_result->load_bias : 0) != 0 ||
        exec_stack_push(&cursor,ZEROOS_AUXV_BASE) != 0 ||
        exec_stack_push(&cursor,VMM_PAGE_SIZE) != 0 ||
        exec_stack_push(&cursor,ZEROOS_AUXV_PAGESZ) != 0 ||
        exec_stack_push(&cursor,main_result->phnum) != 0 ||
        exec_stack_push(&cursor,ZEROOS_AUXV_PHNUM) != 0 ||
        exec_stack_push(&cursor,main_result->phentsize) != 0 ||
        exec_stack_push(&cursor,ZEROOS_AUXV_PHENT) != 0 ||
        exec_stack_push(&cursor,main_result->program_header_address) != 0 ||
        exec_stack_push(&cursor,ZEROOS_AUXV_PHDR) != 0)
        return -ZEROOS_E2BIG;
    if (preload &&
        (exec_stack_push(&cursor,preload_address) != 0 ||
         exec_stack_push(&cursor,ZEROOS_AUXV_ZO_PRELOAD_TABLE) != 0))
        return -ZEROOS_E2BIG;
    if (tls) {
        /* Only the auxv pair lives in the pair stream; the description
         * struct itself sits above AT_NULL (pushed with the table). */
        if (exec_stack_push(&cursor,tls_address) != 0 ||
            exec_stack_push(&cursor,ZEROOS_AUXV_ZO_TLS) != 0)
            return -ZEROOS_E2BIG;
    }

    if (exec_stack_push(&cursor,0)!=0)
        return -ZEROOS_E2BIG;
    for (uint64_t i=envc; i>0; --i)
        if (exec_stack_push(&cursor,exec_workspace.environment_addresses[i-1])!=0)
            return -ZEROOS_E2BIG;
    if (exec_stack_push(&cursor,0)!=0)
        return -ZEROOS_E2BIG;
    for (uint64_t i=argc; i>0; --i)
        if (exec_stack_push(&cursor,exec_workspace.argument_addresses[i-1])!=0)
            return -ZEROOS_E2BIG;
    if (exec_stack_push(&cursor,argc)!=0)
        return -ZEROOS_E2BIG;

    *stack_pointer_out=ZEROOS_USER_STACK_PAGE+cursor;
    return 0;
}

static int exec_copy_vectors(const struct process *parent,
                             uint64_t user_vector, uint64_t count,
                             uint64_t *offsets_out) {
    for (uint64_t i=0; i<count; ++i) {
        uint64_t pointer=0;
        int result=exec_copy_from_user(parent,
                                       user_vector+i*sizeof(pointer),
                                       &pointer,sizeof(pointer));
        uint64_t length=0;
        if (result!=0)
            return result;
        if (exec_workspace.string_bytes>=ZEROOS_EXEC_MAX_STRING_BYTES)
            return -ZEROOS_E2BIG;
        result=exec_copy_string(parent,pointer,exec_workspace.string_bytes,
                                &length);
        if (result!=0)
            return result;
        offsets_out[i]=exec_workspace.string_bytes;
        exec_workspace.string_bytes+=length;
    }
    return 0;
}

int exec_system_init(void) {
    spinlock_init(&exec_workspace.lock);
    exec_workspace.initialized=1;
    exec_workspace.string_bytes=0;
    return 0;
}

int exec_spawn(struct process *parent, uint64_t user_image,
               uint64_t image_size, uint64_t user_argv, uint64_t argc,
               uint64_t user_envp, uint64_t envc,
               struct zeroos_exec_spawn_result *result) {
    uint64_t lock_flags;
    process_id_t pid=0;
    thread_id_t tid=0;
    struct process *child=0;
    struct zeroos_elf_load_result load_result={0};
    const struct zeroos_elf64_ehdr *header;
    void *stack_page=0;
    uint64_t stack_pointer=0;
    uint8_t image_loaded=0;
    uint8_t stack_mapped=0;
    int copy_result;
    int failure_result=-ZEROOS_ENOMEM;

    if (result) {
        result->pid=0;
        result->tid=0;
    }
    if (!exec_workspace.initialized || !parent || !result ||
        image_size==0 || image_size>ZEROOS_EXEC_MAX_IMAGE ||
        argc>ZEROOS_EXEC_MAX_ARGUMENTS || envc>ZEROOS_EXEC_MAX_ARGUMENTS ||
        (argc && !user_argv) || (envc && !user_envp))
        return -ZEROOS_EINVAL;
    if ((argc && argc>0 && user_argv>~0ULL-(argc-1ULL)*sizeof(uint64_t)) ||
        (envc && envc>0 && user_envp>~0ULL-(envc-1ULL)*sizeof(uint64_t)))
        return -ZEROOS_EFAULT;

    lock_flags=spin_lock_irqsave(&exec_workspace.lock);
    exec_workspace.string_bytes=0;
    copy_result=exec_copy_from_user(parent,user_image,exec_workspace.image,
                                    image_size);
    if (copy_result!=0) {
        failure_result=copy_result;
        goto fail_locked;
    }
    copy_result=exec_copy_vectors(parent,user_argv,argc,
                                  exec_workspace.argument_offsets);
    if (copy_result!=0) {
        failure_result=copy_result;
        goto fail_locked;
    }
    copy_result=exec_copy_vectors(parent,user_envp,envc,
                                  exec_workspace.environment_offsets);
    if (copy_result!=0) {
        failure_result=copy_result;
        goto fail_locked;
    }

    header=(const struct zeroos_elf64_ehdr *)exec_workspace.image;
    if (image_size<sizeof(*header) || header->phnum==0) {
        failure_result=-ZEROOS_EINVAL;
        goto fail_locked;
    }

    if (process_create(parent,&pid)!=0)
        goto fail_locked;
    child=process_lookup(pid);
    if (!child || process_set_limits(child,4,4,64)!=0)
        goto fail_locked;
    failure_result=elf_load_image(child,exec_workspace.image,image_size,
                                  ZEROOS_USER_BASE,ZEROOS_ELF_LOAD_STATIC,
                                  &load_result);
    if (failure_result!=0)
        goto fail_locked;
    image_loaded=1;

    stack_page=page_alloc_zero();
    if (!stack_page) {
        failure_result=-ZEROOS_ENOMEM;
        goto fail_locked;
    }
    if (process_address_space_map_page(child,ZEROOS_USER_STACK_PAGE,
                                       (uint64_t)stack_page,
                                       VMM_USER|VMM_WRITABLE|VMM_NO_EXECUTE)!=0) {
        failure_result=-ZEROOS_ENOMEM;
        goto fail_locked;
    }
    stack_mapped=1;
    for (uint64_t i=0; i<VMM_PAGE_SIZE; ++i)
        ((uint8_t *)(uint64_t)stack_page)[i]=0;
    failure_result=exec_build_stack(&load_result,0,0,0,argc,envc,
                                    &stack_pointer);
    if (failure_result!=0)
        goto fail_locked;
    for (uint64_t i=0; i<VMM_PAGE_SIZE; ++i)
        ((uint8_t *)(uint64_t)stack_page)[i]=exec_workspace.stack[i];
    page_free(stack_page);
    stack_page=0;
    stack_mapped=1;

    if (thread_create_user(child,load_result.entry,stack_pointer,&tid)!=0)
        goto fail_locked;
    result->pid=pid;
    result->tid=tid;
    spin_unlock_irqrestore(&exec_workspace.lock,lock_flags);
    return 0;

fail_locked:
    if (stack_page)
        page_free(stack_page);
    if (stack_mapped && child)
        (void)process_address_space_unmap_page(child,ZEROOS_USER_STACK_PAGE);
    if (image_loaded && child)
        (void)elf_unload_image(child,&load_result);
    if (child && child->state==PROCESS_NEW)
        (void)process_abort_new(child);
    spin_unlock_irqrestore(&exec_workspace.lock,lock_flags);
    return failure_result;
}

/* Runtime slot check: a loaded image must fit entirely inside the fixed
 * region reserved for it (DYNAMIC_LINKING.md section 2). */
static int exec_slot_check(const struct zeroos_elf_load_result *result,
                           uint64_t slot_base, uint64_t slot_size) {
    if (!result || slot_size==0 || slot_base>~0ULL-slot_size ||
        result->highest_address<=result->lowest_address ||
        result->lowest_address<slot_base ||
        result->highest_address>slot_base+slot_size)
        return -ZEROOS_EINVAL;
    return 0;
}

struct exec_reloc_context {
    struct process *process;
    uint8_t failed;
};

/* Bootstrap relocation store: write through the child's page tables so
 * the kernel never assumes a direct alias of user memory. */
static void exec_reloc_store(void *context, uint64_t address, uint64_t value) {
    struct exec_reloc_context *ctx=(struct exec_reloc_context *)context;
    uint64_t physical;
    if (!ctx || ctx->failed)
        return;
    physical=vmm_space_translate(&ctx->process->address_space,address);
    if (!physical) {
        ctx->failed=1;
        return;
    }
    *(uint64_t *)(uint64_t)physical=value;
}

/* Read a whole ELF image from the VFS into the staging buffer.  Returns
 * 0 and the byte count, or a negative errno.  The path must already be
 * validated (PT_INTERP payload or a checked DT_NEEDED name under /lib). */
static int exec_read_vfs_image(const struct process *process,
                               const char *path, uint64_t *size_out) {
    struct vfs_cred cred;
    struct vfs_file *file=0;
    int64_t got;
    int rc;

    if (!process || !path || !size_out)
        return -ZEROOS_EINVAL;
    cred.uid=process->uid;
    cred.gid=process->gid;
    rc=vfs_open(&cred,path,VFS_O_RDONLY,0,&file);
    if (rc!=0 || !file)
        return rc!=0 ? rc : -ZEROOS_EIO;
    got=vfs_read(file,exec_workspace.image,ZEROOS_EXEC_MAX_IMAGE);
    vfs_file_put(file);
    if (got<=0)
        return got<0 ? (int)got : -ZEROOS_EIO;
    if ((uint64_t)got>ZEROOS_EXEC_MAX_IMAGE)
        return -ZEROOS_E2BIG;
    *size_out=(uint64_t)got;
    return 0;
}

/* DT_NEEDED names become /lib/<name>: reject path syntax outright so a
 * crafted dynamic section can never escape the search directory. */
static int exec_needed_name_valid(const char *name) {
    uint64_t length=0;
    if (!name || !name[0])
        return 0;
    if (name[0]=='.' && (name[1]==0 || (name[1]=='/' && name[2]==0)))
        return 0; /* "." and ".." */
    for (; name[length]; ++length) {
        char c=name[length];
        if (length>=ZEROOS_DYN_NAME_MAX-1U)
            return 0;
        if (c=='/' || c=='\\' || c<0x20 || c==0x7f)
            return 0;
        if (!((c>='a' && c<='z') || (c>='A' && c<='Z') ||
              (c>='0' && c<='9') || c=='.' || c=='_' || c=='-' ||
              c=='+'))
            return 0;
    }
    return length>0;
}

static uint64_t exec_str_len(const char *text) {
    uint64_t length=0;
    while (text[length])
        ++length;
    return length;
}

int exec_spawn2(struct process *parent, uint64_t user_desc,
                struct zeroos_exec_spawn_result *result) {
    uint64_t lock_flags;
    process_id_t pid=0;
    thread_id_t tid=0;
    struct process *child=0;
    struct zeroos_spawn2_desc desc;
    struct zeroos_spawn2_library libraries[ZEROOS_SPAWN2_MAX_LIBRARIES];
    uint64_t desc_size=0;
    uint64_t stack_pointer=0;
    char interp_path[ZEROOS_DYN_NAME_MAX];
    uint8_t image_loaded[2U+ZEROOS_SPAWN2_MAX_LIBRARIES];
    uint32_t stack_pages_mapped=0;
    uint8_t stack_top_mapped=0;
    struct zeroos_zo_tls tls_info;
    uint64_t tls_page_base=0;
    uint32_t tls_pages_mapped=0;
    uint32_t total_libs=0;
    uint64_t interp_load_size=0;
    int copy_result;
    int failure_result=-ZEROOS_ENOMEM;

    if (result) {
        result->pid=0;
        result->tid=0;
    }
    if (!exec_workspace.initialized || !parent || !result)
        return -ZEROOS_EINVAL;

    lock_flags=spin_lock_irqsave(&exec_workspace.lock);
    exec_workspace.string_bytes=0;
    for (uint32_t i=0; i<sizeof(image_loaded); ++i)
        image_loaded[i]=0;
    exec_workspace.preload.count=0;
    exec_workspace.acquired_count=0;
    exec_workspace.interp_from_fs=0;
    tls_info=(struct zeroos_zo_tls){0};

    /* Descriptor: versioned by size, strict about the v1 fields. */
    desc=(struct zeroos_spawn2_desc){0};
    copy_result=exec_copy_from_user(parent,user_desc,&desc_size,
                                    sizeof(desc_size));
    if (copy_result!=0) {
        failure_result=copy_result;
        goto fail_locked;
    }
    if (desc_size<ZEROOS_SPAWN2_DESC_WORDS*sizeof(uint64_t) ||
        desc_size>sizeof(desc)) {
        failure_result=-ZEROOS_EINVAL;
        goto fail_locked;
    }
    copy_result=exec_copy_from_user(parent,user_desc,&desc,desc_size);
    if (copy_result!=0) {
        failure_result=copy_result;
        goto fail_locked;
    }
    if ((desc.flags&~(uint64_t)ZEROOS_SPAWN2_FLAG_MASK)!=0 ||
        desc.image==0 || desc.image_size==0 ||
        desc.image_size>ZEROOS_EXEC_MAX_IMAGE ||
        (desc.interpreter==0)!=(desc.interpreter_size==0) ||
        (desc.interpreter_size>ZEROOS_EXEC_MAX_IMAGE) ||
        ((desc.interpreter==0 || desc.interpreter_size==0) &&
         (desc.flags&ZEROOS_SPAWN2_FLAG_FS_INTERP)==0) ||
        desc.library_count>ZEROOS_SPAWN2_MAX_LIBRARIES ||
        (desc.library_count && !desc.libraries) ||
        (desc.libraries &&
         desc.library_count>
             ~0ULL/sizeof(struct zeroos_spawn2_library)) ||
        desc.argc>ZEROOS_EXEC_MAX_ARGUMENTS ||
        desc.envc>ZEROOS_EXEC_MAX_ARGUMENTS ||
        (desc.argc && !desc.argv) || (desc.envc && !desc.envp)) {
        failure_result=-ZEROOS_EINVAL;
        goto fail_locked;
    }

    copy_result=exec_copy_vectors(parent,desc.argv,desc.argc,
                                  exec_workspace.argument_offsets);
    if (copy_result!=0) {
        failure_result=copy_result;
        goto fail_locked;
    }
    copy_result=exec_copy_vectors(parent,desc.envp,desc.envc,
                                  exec_workspace.environment_offsets);
    if (copy_result!=0) {
        failure_result=copy_result;
        goto fail_locked;
    }

    /* Validate every module while the parent is frozen inside this
     * syscall: each image is staged, parsed, and its dynamic-section
     * names copied out before the staging buffer moves on. */
    copy_result=exec_copy_from_user(parent,desc.image,exec_workspace.image,
                                    desc.image_size);
    if (copy_result!=0) {
        failure_result=copy_result;
        goto fail_locked;
    }
    if (elf_dynamic_interp_path(exec_workspace.image,desc.image_size,
                                interp_path,sizeof(interp_path))!=0 ||
        elf_dynamic_parse(exec_workspace.image,desc.image_size,
                          ZEROOS_DYN_POLICY_MAIN,
                          &exec_workspace.dyn_main)!=0) {
        failure_result=-ZEROOS_EINVAL;
        goto fail_locked;
    }
    {
        uint64_t interp_size=desc.interpreter_size;
        if (desc.interpreter_size) {
            copy_result=exec_copy_from_user(parent,desc.interpreter,
                                            exec_workspace.image,
                                            desc.interpreter_size);
            if (copy_result!=0) {
                failure_result=copy_result;
                goto fail_locked;
            }
        } else {
            /* FS_INTERP: the interpreter path comes from the main
             * image's PT_INTERP (already validated by
             * elf_dynamic_interp_path) and is resolved here. */
            copy_result=exec_read_vfs_image(parent,interp_path,
                                            &interp_size);
            if (copy_result!=0) {
                failure_result=copy_result;
                goto fail_locked;
            }
            exec_workspace.interp_from_fs=1;
        }
        if (elf_dynamic_parse(exec_workspace.image,interp_size,
                              ZEROOS_DYN_POLICY_INTERPRETER,
                              &exec_workspace.dyn_interp)!=0) {
            failure_result=-ZEROOS_EINVAL;
            goto fail_locked;
        }
    }
    if (desc.library_count) {
        copy_result=exec_copy_from_user(parent,desc.libraries,libraries,
                                        desc.library_count*
                                        sizeof(struct zeroos_spawn2_library));
        if (copy_result!=0) {
            failure_result=copy_result;
            goto fail_locked;
        }
    }
    for (uint64_t i=0; i<desc.library_count; ++i) {
        if (libraries[i].image==0 || libraries[i].image_size==0 ||
            libraries[i].image_size>ZEROOS_EXEC_MAX_IMAGE) {
            failure_result=-ZEROOS_EINVAL;
            goto fail_locked;
        }
        copy_result=exec_copy_from_user(parent,libraries[i].image,
                                        exec_workspace.image,
                                        libraries[i].image_size);
        if (copy_result!=0) {
            failure_result=copy_result;
            goto fail_locked;
        }
        if (elf_dynamic_parse(exec_workspace.image,libraries[i].image_size,
                              ZEROOS_DYN_POLICY_LIBRARY,
                              &exec_workspace.dyn_libs[i])!=0) {
            failure_result=-ZEROOS_EINVAL;
            goto fail_locked;
        }
    }
    /* Filesystem acquisition (SPAWN2_FLAG_FS_NEEDED): resolve every
     * still-unsatisfied DT_NEEDED through /lib with the same fail-closed
     * validation as supplied images.  Acquired libraries slot in after
     * the supplied ones and may pull in further dependencies. */
    if (desc.flags&ZEROOS_SPAWN2_FLAG_FS_NEEDED) {
        for (;;) {
            char missing[ZEROOS_DYN_NAME_MAX];
            char path[ZEROOS_DYN_NAME_MAX+8U];
            uint64_t missing_size=0;
            uint32_t total=(uint32_t)desc.library_count+
                exec_workspace.acquired_count;
            int have_missing=elf_dynamic_missing_needed(
                &exec_workspace.dyn_main,exec_workspace.dyn_libs,total,
                missing,sizeof(missing));
            if (have_missing<0) {
                failure_result=-ZEROOS_EINVAL;
                goto fail_locked;
            }
            if (have_missing==0)
                break;
            if (total>=ZEROOS_SPAWN2_MAX_LIBRARIES ||
                !exec_needed_name_valid(missing)) {
                failure_result=-ZEROOS_ENOENT;
                goto fail_locked;
            }
            path[0]='/';
            path[1]='l';
            path[2]='i';
            path[3]='b';
            path[4]='/';
            for (uint64_t n=0; missing[n]; ++n)
                path[5U+n]=missing[n];
            path[5U+exec_str_len(missing)]=0;
            copy_result=exec_read_vfs_image(parent,path,&missing_size);
            if (copy_result!=0) {
                failure_result=copy_result;
                goto fail_locked;
            }
            if (elf_dynamic_parse(exec_workspace.image,missing_size,
                                  ZEROOS_DYN_POLICY_LIBRARY,
                                  &exec_workspace.dyn_libs[total])!=0) {
                failure_result=-ZEROOS_EINVAL;
                goto fail_locked;
            }
            for (uint64_t n=0; missing[n]; ++n)
                exec_workspace.acquired_names
                    [exec_workspace.acquired_count][n]=missing[n];
            exec_workspace.acquired_names
                [exec_workspace.acquired_count]
                [exec_str_len(missing)]=0;
            ++exec_workspace.acquired_count;
        }
    }
    total_libs=(uint32_t)desc.library_count+exec_workspace.acquired_count;
    if (elf_dynamic_check_needed(&exec_workspace.dyn_main,
                                 exec_workspace.dyn_libs,
                                 total_libs)!=0) {
        failure_result=-ZEROOS_EINVAL;
        goto fail_locked;
    }

    if (process_create(parent,&pid)!=0)
        goto fail_locked;
    child=process_lookup(pid);
    if (!child || process_set_limits(child,4,4,64)!=0)
        goto fail_locked;

    /* Main image at the standard base. */
    copy_result=exec_copy_from_user(parent,desc.image,exec_workspace.image,
                                    desc.image_size);
    if (copy_result!=0) {
        failure_result=copy_result;
        goto fail_locked;
    }
    failure_result=elf_load_image(child,exec_workspace.image,
                                  desc.image_size,ZEROOS_USER_BASE,
                                  ZEROOS_ELF_LOAD_ALLOW_INTERP|
                                  ZEROOS_ELF_LOAD_ALLOW_DYNAMIC,
                                  &exec_workspace.dynamic_results[0]);
    if (failure_result!=0)
        goto fail_locked;
    image_loaded[0]=1;
    if (exec_slot_check(&exec_workspace.dynamic_results[0],ZEROOS_USER_BASE,
                        ZEROOS_USER_STACK_PAGE-ZEROOS_USER_BASE)!=0 ||
        exec_workspace.dynamic_results[0].program_header_address==0) {
        failure_result=-ZEROOS_EINVAL;
        goto fail_locked;
    }

    /* Interpreter in its fixed slot, then bootstrap relocations. */
    if (exec_workspace.interp_from_fs) {
        copy_result=exec_read_vfs_image(parent,interp_path,
                                        &interp_load_size);
    } else {
        interp_load_size=desc.interpreter_size;
        copy_result=exec_copy_from_user(parent,desc.interpreter,
                                        exec_workspace.image,
                                        desc.interpreter_size);
    }
    if (copy_result!=0) {
        failure_result=copy_result;
        goto fail_locked;
    }
    failure_result=elf_load_image(child,exec_workspace.image,
                                  interp_load_size,
                                  ZEROOS_USER_INTERP_BASE,
                                  ZEROOS_ELF_LOAD_ALLOW_DYNAMIC,
                                  &exec_workspace.dynamic_results[1]);
    if (failure_result!=0)
        goto fail_locked;
    image_loaded[1]=1;
    if (exec_slot_check(&exec_workspace.dynamic_results[1],
                        ZEROOS_USER_INTERP_BASE,
                        ZEROOS_USER_SLOT_SIZE)!=0) {
        failure_result=-ZEROOS_EINVAL;
        goto fail_locked;
    }
    if (exec_workspace.dynamic_results[1].tls_memsz ||
        exec_workspace.dynamic_results[1].tls_filesz) {
        /* The loader is TLS-stateless by design: PT_TLS in the
         * interpreter would need a module context the bootstrap walk
         * cannot carry.  Fail closed. */
        failure_result=-ZEROOS_EINVAL;
        goto fail_locked;
    }
    {
        struct exec_reloc_context reloc_context;
        reloc_context.process=child;
        reloc_context.failed=0;
        failure_result=elf_dynamic_bootstrap(
            exec_workspace.image,interp_load_size,
            exec_workspace.dynamic_results[1].load_bias,
            exec_workspace.dynamic_results[1].segments,
            exec_workspace.dynamic_results[1].segment_count,
            exec_reloc_store,&reloc_context);
        if (failure_result!=0 || reloc_context.failed) {
            failure_result=-ZEROOS_EINVAL;
            goto fail_locked;
        }
    }

    /* Preloaded libraries, one fixed slot each: supplied images come
     * back from the parent, acquired ones are re-read from /lib. */
    for (uint64_t i=0; i<total_libs; ++i) {
        uint64_t slot=ZEROOS_USER_LIB_BASE+i*ZEROOS_USER_SLOT_SIZE;
        uint64_t library_size;
        if (i<desc.library_count) {
            library_size=libraries[i].image_size;
            copy_result=exec_copy_from_user(parent,libraries[i].image,
                                            exec_workspace.image,
                                            library_size);
        } else {
            char path[ZEROOS_DYN_NAME_MAX+8U];
            const char *name=exec_workspace.acquired_names
                [i-desc.library_count];
            path[0]='/';
            path[1]='l';
            path[2]='i';
            path[3]='b';
            path[4]='/';
            for (uint64_t n=0; name[n]; ++n)
                path[5U+n]=name[n];
            path[5U+exec_str_len(name)]=0;
            copy_result=exec_read_vfs_image(parent,path,&library_size);
        }
        if (copy_result!=0) {
            failure_result=copy_result;
            goto fail_locked;
        }
        failure_result=elf_load_image(child,exec_workspace.image,
                                      library_size,slot,
                                      ZEROOS_ELF_LOAD_ALLOW_DYNAMIC|
                                      ZEROOS_ELF_LOAD_ALLOW_NO_ENTRY,
                                      &exec_workspace.dynamic_results[2U+i]);
        if (failure_result!=0)
            goto fail_locked;
        image_loaded[2U+i]=1;
        if (exec_slot_check(&exec_workspace.dynamic_results[2U+i],slot,
                            ZEROOS_USER_SLOT_SIZE)!=0 ||
            exec_workspace.dynamic_results[2U+i].program_header_address==0) {
            failure_result=-ZEROOS_EINVAL;
            goto fail_locked;
        }
        exec_workspace.preload.count=i+1U;
        exec_workspace.preload.entries[i].base=
            exec_workspace.dynamic_results[2U+i].load_bias;
        exec_workspace.preload.entries[i].phdr=
            exec_workspace.dynamic_results[2U+i].program_header_address;
        exec_workspace.preload.entries[i].phnum=
            exec_workspace.dynamic_results[2U+i].phnum;
    }

    /* Static-TLS block (Variant II, DYNAMIC_LINKING.md section 8): one
     * contiguous region directly below the user base.  Modules lay out
     * downward from the thread pointer: main image first (nearest TP),
     * then preload libraries in spawn order.  tpoff[i] is the block's
     * start offset from TP (<= 0), zero for modules without PT_TLS.
     * Template bytes are copied through the images' mapped physical
     * pages; the memsz-filesz tail of each block is already zero. */
    tls_info.module_count=1U+exec_workspace.preload.count;
    {
        uint64_t mod_bias[1U+ZEROOS_SPAWN2_MAX_LIBRARIES];
        uint64_t mod_vaddr[1U+ZEROOS_SPAWN2_MAX_LIBRARIES];
        uint64_t mod_filesz[1U+ZEROOS_SPAWN2_MAX_LIBRARIES];
        uint64_t mod_memsz[1U+ZEROOS_SPAWN2_MAX_LIBRARIES];
        uint64_t mod_align[1U+ZEROOS_SPAWN2_MAX_LIBRARIES];
        uint32_t mod_count=1U+(uint32_t)exec_workspace.preload.count;
        uint64_t align_max=1;
        uint64_t cursor=0;

        for (uint32_t i=0; i<mod_count; ++i) {
            const struct zeroos_elf_load_result *module_result=
                i==0 ? &exec_workspace.dynamic_results[0]
                     : &exec_workspace.dynamic_results[1U+i];
            mod_bias[i]=module_result->load_bias;
            mod_vaddr[i]=module_result->tls_vaddr;
            mod_filesz[i]=module_result->tls_filesz;
            mod_memsz[i]=module_result->tls_memsz;
            mod_align[i]=module_result->tls_align ?
                module_result->tls_align : 1ULL;
            if (mod_align[i]>align_max)
                align_max=mod_align[i];
            if (mod_memsz[i]) {
                cursor=(cursor+mod_align[i]-1ULL)&~(mod_align[i]-1ULL);
                cursor+=mod_memsz[i];
                tls_info.tpoff[i]=-(int64_t)cursor;
            } else {
                tls_info.tpoff[i]=0;
            }
        }
        if (align_max>0x10000ULL || cursor>0x100000ULL) {
            failure_result=-ZEROOS_EINVAL;
            goto fail_locked;
        }
        if (cursor) {
            /* The block lives at the TOP of the slot-254 user window.
             * Placing it below USER_BASE would leave PML4 index 254, and
             * vmm_space_map_page only accepts the user PML4 entry.  The
             * window's top (BASE + 1 GiB) is far above the fixed
             * image/stack/interp/lib slots, and the cursor cap (1 MiB)
             * keeps the block inside the window. */
            uint64_t page_start;
            uint64_t page_end;
            uint64_t region_top=ZEROOS_USER_BASE+0x40000000ULL;
            tls_info.tp=(region_top-cursor)&~(align_max-1ULL);
            page_start=(tls_info.tp-cursor)&~(VMM_PAGE_SIZE-1ULL);
            page_end=(tls_info.tp+(VMM_PAGE_SIZE-1ULL))&~(VMM_PAGE_SIZE-1ULL);
            if (page_start<ZEROOS_USER_BASE || page_end>region_top) {
                failure_result=-ZEROOS_EINVAL;
                goto fail_locked;
            }
            tls_page_base=page_start;
            for (uint64_t address=page_start; address<page_end;
                 address+=VMM_PAGE_SIZE) {
                void *page=page_alloc_zero();
                if (!page) {
                    failure_result=-ZEROOS_ENOMEM;
                    goto fail_locked;
                }
                if (process_address_space_map_page(
                        child,address,(uint64_t)page,
                        VMM_USER|VMM_WRITABLE|VMM_NO_EXECUTE)!=0) {
                    page_free(page);
                    failure_result=-ZEROOS_ENOMEM;
                    goto fail_locked;
                }
                page_free(page); /* the mapping holds the frame */
                ++tls_pages_mapped;
            }
            /* Copy each module's template; blocks were mapped zero so the
             * memsz-filesz tail needs no work. */
            for (uint32_t i=0; i<mod_count && mod_filesz[i]; ++i) {
                uint64_t src=mod_bias[i]+mod_vaddr[i];
                uint64_t dst=tls_info.tp+tls_info.tpoff[i];
                uint64_t offset=0;
                while (offset<mod_filesz[i]) {
                    uint64_t src_page_off=(src+offset)&(VMM_PAGE_SIZE-1ULL);
                    uint64_t dst_page_off=(dst+offset)&(VMM_PAGE_SIZE-1ULL);
                    uint64_t chunk=mod_filesz[i]-offset;
                    uint64_t src_phys;
                    uint64_t dst_phys;
                    if (chunk>VMM_PAGE_SIZE-src_page_off)
                        chunk=VMM_PAGE_SIZE-src_page_off;
                    if (chunk>VMM_PAGE_SIZE-dst_page_off)
                        chunk=VMM_PAGE_SIZE-dst_page_off;
                    src_phys=vmm_space_translate(&child->address_space,
                                                 (src+offset)&
                                                     ~(VMM_PAGE_SIZE-1ULL));
                    dst_phys=vmm_space_translate(&child->address_space,
                                                 (dst+offset)&
                                                     ~(VMM_PAGE_SIZE-1ULL));
                    if (!src_phys || !dst_phys) {
                        failure_result=-ZEROOS_EINVAL;
                        goto fail_locked;
                    }
                    for (uint64_t j=0; j<chunk; ++j)
                        ((uint8_t *)dst_phys)[dst_page_off+j]=
                            ((uint8_t *)src_phys)[src_page_off+j];
                    offset+=chunk;
                }
            }
        }
    }
    child->tls_tp=tls_info.tp;

    /* 15 growth pages below the top stack page: the loader and the main
     * image share one stack and the loader's frames sit below the argc
     * slot the thread starts on.  The top page is mapped last, already
     * holding the built stack image. */
    for (uint64_t i=1; i<ZEROOS_USER_STACK_PAGES; ++i) {
        void *stack_page=page_alloc_zero();
        if (!stack_page) {
            failure_result=-ZEROOS_ENOMEM;
            goto fail_locked;
        }
        if (process_address_space_map_page(
                child,ZEROOS_USER_STACK_PAGE-i*VMM_PAGE_SIZE,
                (uint64_t)stack_page,
                VMM_USER|VMM_WRITABLE|VMM_NO_EXECUTE)!=0) {
            page_free(stack_page);
            failure_result=-ZEROOS_ENOMEM;
            goto fail_locked;
        }
        page_free(stack_page); /* the mapping holds the frame */
        stack_pages_mapped=(uint32_t)i;
    }

    failure_result=exec_build_stack(&exec_workspace.dynamic_results[0],
                                    &exec_workspace.dynamic_results[1],
                                    &exec_workspace.preload,
                                    tls_info.tp ? &tls_info : 0,
                                    desc.argc,desc.envc,&stack_pointer);
    if (failure_result!=0)
        goto fail_locked;
    {
        void *top_page=page_alloc_zero();
        if (!top_page) {
            failure_result=-ZEROOS_ENOMEM;
            goto fail_locked;
        }
        for (uint64_t i=0; i<VMM_PAGE_SIZE; ++i)
            ((uint8_t *)(uint64_t)top_page)[i]=exec_workspace.stack[i];
        if (process_address_space_map_page(
                child,ZEROOS_USER_STACK_PAGE,(uint64_t)top_page,
                VMM_USER|VMM_WRITABLE|VMM_NO_EXECUTE)!=0) {
            page_free(top_page);
            failure_result=-ZEROOS_ENOMEM;
            goto fail_locked;
        }
        page_free(top_page);
        stack_top_mapped=1;
    }

    /* Start at the interpreter, not the main image: AT_ENTRY on the stack
     * is what tells the loader where the main image begins. */
    failure_result=-ZEROOS_ENOMEM;
    if (thread_create_user(child,exec_workspace.dynamic_results[1].entry,
                           stack_pointer,&tid)!=0)
        goto fail_locked;
    result->pid=pid;
    result->tid=tid;
    spin_unlock_irqrestore(&exec_workspace.lock,lock_flags);
    return 0;

fail_locked:
    for (uint32_t i=0; i<tls_pages_mapped && child; ++i)
        (void)process_address_space_unmap_page(
            child,tls_page_base+(uint64_t)i*VMM_PAGE_SIZE);
    if (stack_top_mapped && child)
        (void)process_address_space_unmap_page(child,ZEROOS_USER_STACK_PAGE);
    for (uint32_t i=1; i<=stack_pages_mapped; ++i)
        (void)process_address_space_unmap_page(
            child,ZEROOS_USER_STACK_PAGE-(uint64_t)i*VMM_PAGE_SIZE);
    for (uint32_t i=2U+ZEROOS_SPAWN2_MAX_LIBRARIES; i>0; --i) {
        if (image_loaded[i-1U] && child)
            (void)elf_unload_image(child,
                                   &exec_workspace.dynamic_results[i-1U]);
    }
    if (child && child->state==PROCESS_NEW)
        (void)process_abort_new(child);
    spin_unlock_irqrestore(&exec_workspace.lock,lock_flags);
    return failure_result;
}

int exec_debug_validate(void) {
    if (!exec_workspace.initialized ||
        ZEROOS_EXEC_MAX_ARGUMENTS==0 ||
        ZEROOS_EXEC_MAX_STRING<2 ||
        ZEROOS_EXEC_MAX_IMAGE<VMM_PAGE_SIZE ||
        ZEROOS_USER_STACK_PAGE>=ZEROOS_USER_STACK_TOP ||
        ZEROOS_USER_STACK_TOP>ZEROOS_USER_STACK_PAGE+VMM_PAGE_SIZE ||
        (ZEROOS_USER_STACK_TOP&0xfULL)!=0 ||
        sizeof(struct zeroos_spawn2_desc)!=
            ZEROOS_SPAWN2_DESC_WORDS*sizeof(uint64_t) ||
        sizeof(struct zeroos_zo_preload_table)!=104U ||
        ZEROOS_AUXV_ZO_PRELOAD_TABLE!=0x5a4f0001ULL ||
        ZEROOS_SPAWN2_MAX_LIBRARIES==0)
        return -1;
    return 0;
}
