/*
 * Host-side transaction tests for in-place EXEC. This exercises the production
 * kernel/exec.c path with deterministic VMM, ELF, and process service fakes;
 * it complements (but does not replace) the Ring-3/QEMU probe.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "elf.h"
#include "exec.h"
#include "memory.h"
#include "process.h"
#include "sync.h"
#include "syscall.h"
#include "thread.h"
#include "user.h"
#include "vmm.h"

#define USER_BASE 0x100000ULL
#define USER_BYTES 0x10000ULL
#define IMAGE_OFFSET 0x1000ULL
#define ARGV_OFFSET 0x2000ULL
#define ENVP_OFFSET 0x2040ULL
#define ARG0_OFFSET 0x3000ULL
#define ARG1_OFFSET 0x3020ULL
#define ENV0_OFFSET 0x3040ULL
#define BULK_ARGV_OFFSET 0x4000ULL
#define BULK_ENVP_OFFSET 0x4100ULL
#define BULK_STRINGS_OFFSET 0x5000ULL
#define BULK_ENV_STRING_OFFSET 0x6000ULL
#define EXPECTED_ENTRY (ZEROOS_USER_CODE_BASE + 0x100ULL)
#define EXPECTED_PHDR (ZEROOS_USER_CODE_BASE + 0x40ULL)
#define OLD_ROOT_PHYS 0x111000ULL
#define STAGING_ROOT_PHYS 0x222000ULL

static uint8_t user_memory[USER_BYTES];
static uint8_t stack_page[VMM_PAGE_SIZE] __attribute__((aligned(4096)));
static uint64_t old_root_storage;
static uint64_t staging_root_storage;
static struct process test_process;
static struct process existing_child;
static struct process parent_process;
static struct thread test_thread;

static int begin_result;
static int get_limits_result;
static int create_space_result;
static int set_limit_result;
static int load_result_code;
static int alloc_result;
static int map_result;
static int commit_result;
static int activate_result;
static int destroy_result;
static int finish_result;
static uint64_t max_pages;
static uint64_t begin_calls;
static uint64_t copy_calls;
static uint64_t create_space_calls;
static uint64_t load_calls;
static uint64_t alloc_calls;
static uint64_t free_calls;
static uint64_t map_calls;
static uint64_t commit_calls;
static uint64_t activate_calls;
static uint64_t old_destroy_calls;
static uint64_t staging_destroy_calls;
static uint64_t storage_exec_calls;
static uint64_t finish_calls;
static uint64_t last_storage_pid;
static uint32_t last_storage_generation;
static uint64_t last_entry;
static uint64_t last_stack;
static char events[64];
static uint32_t event_count;

static void record_event(char event) {
    assert(event_count < sizeof(events));
    events[event_count++]=event;
}

static uint64_t user_address(uint64_t offset) {
    assert(offset <= USER_BYTES);
    return USER_BASE+offset;
}

static void put_user(uint64_t offset, const void *source, uint64_t length) {
    assert(offset <= USER_BYTES && length <= USER_BYTES-offset);
    memcpy(user_memory+offset,source,(size_t)length);
}

static void put_user_string(uint64_t offset, const char *string) {
    put_user(offset,string,(uint64_t)strlen(string)+1ULL);
}

static void build_test_image(uint64_t offset) {
    struct zeroos_elf64_ehdr header={0};
    struct zeroos_elf64_phdr program={0};
    header.ident[0]=0x7f;
    header.ident[1]='E';
    header.ident[2]='L';
    header.ident[3]='F';
    header.ident[4]=2;
    header.ident[5]=1;
    header.ident[6]=1;
    header.type=ZEROOS_ELF_ET_EXEC;
    header.machine=ZEROOS_ELF_EM_X86_64;
    header.version=1;
    header.entry=EXPECTED_ENTRY;
    header.phoff=sizeof(header);
    header.ehsize=sizeof(header);
    header.phentsize=sizeof(program);
    header.phnum=1;
    program.type=ZEROOS_ELF_PT_LOAD;
    program.flags=ZEROOS_ELF_PF_R|ZEROOS_ELF_PF_X;
    program.offset=0;
    program.virtual_address=ZEROOS_USER_CODE_BASE;
    program.file_size=VMM_PAGE_SIZE;
    program.memory_size=VMM_PAGE_SIZE;
    program.alignment=VMM_PAGE_SIZE;
    put_user(offset,&header,sizeof(header));
    put_user(offset+sizeof(header),&program,sizeof(program));
}

static void build_vectors(void) {
    uint64_t argv[3]={user_address(ARG0_OFFSET),user_address(ARG1_OFFSET),0};
    uint64_t envp[2]={user_address(ENV0_OFFSET),0};
    put_user(ARGV_OFFSET,argv,sizeof(argv));
    put_user(ENVP_OFFSET,envp,sizeof(envp));
    put_user_string(ARG0_OFFSET,"exec-zero");
    put_user_string(ARG1_OFFSET,"arg-one");
    put_user_string(ENV0_OFFSET,"EXEC_MODE=production");
}

static void build_bulk_arguments(uint64_t count, uint64_t bytes_per_string) {
    uint64_t argv[ZEROOS_EXEC_MAX_ARGUMENTS]={0};
    uint8_t text[ZEROOS_EXEC_MAX_STRING];
    assert(count<=ZEROOS_EXEC_MAX_ARGUMENTS);
    assert(bytes_per_string>0 && bytes_per_string<=sizeof(text));
    memset(text,'q',sizeof(text));
    text[bytes_per_string-1U]=0;
    for (uint64_t i=0; i<count; ++i) {
        uint64_t offset=BULK_STRINGS_OFFSET+i*bytes_per_string;
        argv[i]=user_address(offset);
        put_user(offset,text,bytes_per_string);
    }
    put_user(BULK_ARGV_OFFSET,argv,count*sizeof(argv[0]));
}

static void reset_fixture(void) {
    memset(user_memory,0,sizeof(user_memory));
    memset(stack_page,0xa5,sizeof(stack_page));
    memset(&test_process,0,sizeof(test_process));
    memset(&existing_child,0,sizeof(existing_child));
    memset(&parent_process,0,sizeof(parent_process));
    memset(&test_thread,0,sizeof(test_thread));
    memset(events,0,sizeof(events));
    event_count=0;
    begin_result=0;
    get_limits_result=0;
    create_space_result=0;
    set_limit_result=0;
    load_result_code=0;
    alloc_result=0;
    map_result=0;
    commit_result=0;
    activate_result=0;
    destroy_result=0;
    finish_result=0;
    max_pages=32;
    begin_calls=0;
    copy_calls=0;
    create_space_calls=0;
    load_calls=0;
    alloc_calls=0;
    free_calls=0;
    map_calls=0;
    commit_calls=0;
    activate_calls=0;
    old_destroy_calls=0;
    staging_destroy_calls=0;
    storage_exec_calls=0;
    finish_calls=0;
    last_storage_pid=0;
    last_storage_generation=0;
    last_entry=0;
    last_stack=0;

    parent_process.pid=2;
    parent_process.state=PROCESS_RUNNING;
    test_process.pid=37;
    test_process.generation=9;
    test_process.state=PROCESS_RUNNING;
    test_process.parent=&parent_process;
    test_process.first_child=&existing_child;
    test_process.child_count=1;
    test_process.uid=120;
    test_process.gid=121;
    test_process.first_thread=&test_thread;
    test_process.thread_count=1;
    test_process.live_thread_count=1;
    test_process.max_address_space_pages=max_pages;
    test_process.resident_pages=3;
    test_process.address_space.root=(uint64_t *)(uintptr_t)&old_root_storage;
    test_process.address_space.root_physical=OLD_ROOT_PHYS;
    test_process.address_space.mapped_pages=3;
    test_process.address_space.max_pages=max_pages;
    existing_child.pid=38;
    existing_child.state=PROCESS_RUNNING;
    existing_child.parent=&test_process;
    test_thread.process=&test_process;
    test_thread.user_mode=1;
    test_thread.user_entry=ZEROOS_USER_CODE_BASE+0x80ULL;
    test_thread.user_stack=ZEROOS_USER_STACK_TOP;

    build_test_image(IMAGE_OFFSET);
    build_vectors();
    assert(exec_system_init()==0);
}

static int run_exec(uint64_t image_address, uint64_t image_size,
                    uint64_t argv_address, uint64_t argc,
                    uint64_t envp_address, uint64_t envc,
                    struct zeroos_exec_replace_result *result) {
    return exec_replace(&test_process,&test_thread,image_address,image_size,
                        argv_address,argc,envp_address,envc,result);
}

static uint64_t stack_word(uint64_t address) {
    uint64_t value=0;
    uint64_t offset;
    assert(address>=ZEROOS_USER_STACK_PAGE);
    offset=address-ZEROOS_USER_STACK_PAGE;
    assert(offset<=VMM_PAGE_SIZE-sizeof(value));
    memcpy(&value,stack_page+offset,sizeof(value));
    return value;
}

static const char *stack_string(uint64_t address) {
    uint64_t offset;
    assert(address>=ZEROOS_USER_STACK_PAGE);
    offset=address-ZEROOS_USER_STACK_PAGE;
    assert(offset<VMM_PAGE_SIZE);
    return (const char *)(stack_page+offset);
}

static void assert_auxv(uint64_t stack_pointer, uint64_t offset) {
    assert(stack_word(stack_pointer+offset)==3);
    assert(stack_word(stack_pointer+offset+8ULL)==EXPECTED_PHDR);
    assert(stack_word(stack_pointer+offset+16ULL)==4);
    assert(stack_word(stack_pointer+offset+24ULL)==
           sizeof(struct zeroos_elf64_phdr));
    assert(stack_word(stack_pointer+offset+32ULL)==5);
    assert(stack_word(stack_pointer+offset+40ULL)==1);
    assert(stack_word(stack_pointer+offset+48ULL)==6);
    assert(stack_word(stack_pointer+offset+56ULL)==VMM_PAGE_SIZE);
    assert(stack_word(stack_pointer+offset+64ULL)==7);
    assert(stack_word(stack_pointer+offset+72ULL)==0);
    assert(stack_word(stack_pointer+offset+80ULL)==9);
    assert(stack_word(stack_pointer+offset+88ULL)==EXPECTED_ENTRY);
    assert(stack_word(stack_pointer+offset+96ULL)==0);
    assert(stack_word(stack_pointer+offset+104ULL)==0);
}

static uint32_t event_index(char event) {
    for (uint32_t i=0; i<event_count; ++i)
        if (events[i]==event)
            return i;
    return UINT32_MAX;
}

static void assert_old_image_unchanged(void) {
    assert(test_process.address_space.root==
           (uint64_t *)(uintptr_t)&old_root_storage);
    assert(test_process.address_space.root_physical==OLD_ROOT_PHYS);
    assert(test_process.address_space.mapped_pages==3);
    assert(test_process.resident_pages==3);
    assert(test_thread.user_entry==ZEROOS_USER_CODE_BASE+0x80ULL);
    assert(test_thread.user_stack==ZEROOS_USER_STACK_TOP);
}

static void test_invalid_image_rolls_back_and_releases_exec_gate(void) {
    struct zeroos_exec_replace_result result={0xdead,0xbeef};
    reset_fixture();
    assert(run_exec(user_address(IMAGE_OFFSET),
                    sizeof(struct zeroos_elf64_ehdr)-1ULL,
                    user_address(ARGV_OFFSET),2,
                    user_address(ENVP_OFFSET),1,&result)==-ZEROOS_EINVAL);
    assert(result.entry==0 && result.stack_pointer==0);
    assert(begin_calls==1 && finish_calls==1);
    assert(create_space_calls==0 && load_calls==0 && commit_calls==0);
    assert_old_image_unchanged();
    assert(test_process.execing==0);
}

static void test_bad_user_pointer_rolls_back_before_staging(void) {
    struct zeroos_exec_replace_result result={1,1};
    reset_fixture();
    assert(run_exec(UINT64_MAX-7ULL,sizeof(struct zeroos_elf64_ehdr),
                    user_address(ARGV_OFFSET),2,
                    user_address(ENVP_OFFSET),1,&result)==-ZEROOS_EFAULT);
    assert(result.entry==0 && result.stack_pointer==0);
    assert(begin_calls==1 && finish_calls==1);
    assert(create_space_calls==0 && load_calls==0 && commit_calls==0);
    assert_old_image_unchanged();
}

static void test_invalid_vector_string_rolls_back_before_staging(void) {
    struct zeroos_exec_replace_result result={1,1};
    uint64_t bad_argv[1]={USER_BASE+USER_BYTES+8ULL};
    reset_fixture();
    put_user(ARGV_OFFSET,bad_argv,sizeof(bad_argv));
    assert(run_exec(user_address(IMAGE_OFFSET),
                    sizeof(struct zeroos_elf64_ehdr)+
                    sizeof(struct zeroos_elf64_phdr),
                    user_address(ARGV_OFFSET),1,0,0,&result)==-ZEROOS_EFAULT);
    assert(begin_calls==1 && finish_calls==1);
    assert(create_space_calls==0 && load_calls==0 && commit_calls==0);
    assert_old_image_unchanged();
}

static void test_preflight_image_vector_and_pointer_limits(void) {
    struct zeroos_exec_replace_result result={1,1};
    reset_fixture();
    assert(run_exec(user_address(IMAGE_OFFSET),ZEROOS_EXEC_MAX_IMAGE+1ULL,
                    0,0,0,0,&result)==-ZEROOS_EINVAL);
    assert(begin_calls==0 && copy_calls==0 && finish_calls==0);
    assert(result.entry==0 && result.stack_pointer==0);

    reset_fixture();
    assert(run_exec(user_address(IMAGE_OFFSET),
                    sizeof(struct zeroos_elf64_ehdr),
                    user_address(ARGV_OFFSET),
                    ZEROOS_EXEC_MAX_ARGUMENTS+1ULL,0,0,&result)==-ZEROOS_EINVAL);
    assert(begin_calls==0 && copy_calls==0 && finish_calls==0);

    reset_fixture();
    assert(run_exec(user_address(IMAGE_OFFSET),
                    sizeof(struct zeroos_elf64_ehdr),
                    user_address(ARGV_OFFSET),0,
                    user_address(ENVP_OFFSET),
                    ZEROOS_EXEC_MAX_ARGUMENTS+1ULL,&result)==-ZEROOS_EINVAL);
    assert(begin_calls==0 && copy_calls==0 && finish_calls==0);

    reset_fixture();
    assert(run_exec(user_address(IMAGE_OFFSET),
                    sizeof(struct zeroos_elf64_ehdr),
                    UINT64_MAX-7ULL,2,0,0,&result)==-ZEROOS_EFAULT);
    assert(begin_calls==0 && copy_calls==0 && finish_calls==0);

    reset_fixture();
    assert(run_exec(user_address(IMAGE_OFFSET),
                    sizeof(struct zeroos_elf64_ehdr),
                    0,0,UINT64_MAX-7ULL,2,&result)==-ZEROOS_EFAULT);
    assert(begin_calls==0 && copy_calls==0 && finish_calls==0);
}

static void test_exact_combined_string_budget_is_accepted(void) {
    struct zeroos_exec_replace_result result={0};
    reset_fixture();
    build_bulk_arguments(ZEROOS_EXEC_MAX_ARGUMENTS,ZEROOS_EXEC_MAX_STRING);
    assert(run_exec(user_address(IMAGE_OFFSET),
                    sizeof(struct zeroos_elf64_ehdr)+
                    sizeof(struct zeroos_elf64_phdr),
                    user_address(BULK_ARGV_OFFSET),
                    ZEROOS_EXEC_MAX_ARGUMENTS,0,0,&result)==0);
    assert(stack_word(result.stack_pointer)==ZEROOS_EXEC_MAX_ARGUMENTS);
    assert(commit_calls==1 && finish_calls==1);
}

static void test_combined_string_budget_plus_one_is_rejected(void) {
    struct zeroos_exec_replace_result result={0};
    uint64_t empty_environment[1]={user_address(BULK_ENV_STRING_OFFSET)};
    reset_fixture();
    build_bulk_arguments(ZEROOS_EXEC_MAX_ARGUMENTS,ZEROOS_EXEC_MAX_STRING);
    put_user(BULK_ENVP_OFFSET,empty_environment,sizeof(empty_environment));
    put_user_string(BULK_ENV_STRING_OFFSET,"");
    assert(run_exec(user_address(IMAGE_OFFSET),
                    sizeof(struct zeroos_elf64_ehdr)+
                    sizeof(struct zeroos_elf64_phdr),
                    user_address(BULK_ARGV_OFFSET),
                    ZEROOS_EXEC_MAX_ARGUMENTS,
                    user_address(BULK_ENVP_OFFSET),1,&result)==-ZEROOS_E2BIG);
    assert(create_space_calls==0 && load_calls==0 && commit_calls==0);
    assert(finish_calls==1);
    assert_old_image_unchanged();
}

static void test_unterminated_max_length_string_is_rejected(void) {
    struct zeroos_exec_replace_result result={0};
    uint64_t argv[1]={user_address(BULK_STRINGS_OFFSET)};
    uint8_t too_long[ZEROOS_EXEC_MAX_STRING+1U];
    reset_fixture();
    memset(too_long,'x',sizeof(too_long));
    too_long[ZEROOS_EXEC_MAX_STRING]=0;
    put_user(BULK_ARGV_OFFSET,argv,sizeof(argv));
    put_user(BULK_STRINGS_OFFSET,too_long,sizeof(too_long));
    assert(run_exec(user_address(IMAGE_OFFSET),
                    sizeof(struct zeroos_elf64_ehdr),
                    user_address(BULK_ARGV_OFFSET),1,0,0,&result)==-ZEROOS_E2BIG);
    assert(create_space_calls==0 && load_calls==0 && commit_calls==0);
    assert(finish_calls==1);
    assert_old_image_unchanged();
}

static void test_exec_admission_and_staging_resource_failures(void) {
    struct zeroos_exec_replace_result result={1,1};
    reset_fixture();
    begin_result=1;
    assert(run_exec(user_address(IMAGE_OFFSET),
                    sizeof(struct zeroos_elf64_ehdr)+
                    sizeof(struct zeroos_elf64_phdr),
                    user_address(ARGV_OFFSET),2,
                    user_address(ENVP_OFFSET),1,&result)==-ZEROOS_EBUSY);
    assert(begin_calls==1 && finish_calls==0 && create_space_calls==0);
    assert_old_image_unchanged();

    reset_fixture();
    create_space_result=1;
    assert(run_exec(user_address(IMAGE_OFFSET),
                    sizeof(struct zeroos_elf64_ehdr)+
                    sizeof(struct zeroos_elf64_phdr),
                    user_address(ARGV_OFFSET),2,
                    user_address(ENVP_OFFSET),1,&result)==-ZEROOS_ENOMEM);
    assert(create_space_calls==1 && load_calls==0);
    assert(staging_destroy_calls==0 && old_destroy_calls==0);
    assert(finish_calls==1);
    assert_old_image_unchanged();

    reset_fixture();
    set_limit_result=1;
    assert(run_exec(user_address(IMAGE_OFFSET),
                    sizeof(struct zeroos_elf64_ehdr)+
                    sizeof(struct zeroos_elf64_phdr),
                    user_address(ARGV_OFFSET),2,
                    user_address(ENVP_OFFSET),1,&result)==-ZEROOS_ENOMEM);
    assert(create_space_calls==1 && load_calls==0);
    assert(staging_destroy_calls==1 && old_destroy_calls==0);
    assert(finish_calls==1);
    assert_old_image_unchanged();

    reset_fixture();
    alloc_result=1;
    assert(run_exec(user_address(IMAGE_OFFSET),
                    sizeof(struct zeroos_elf64_ehdr)+
                    sizeof(struct zeroos_elf64_phdr),
                    user_address(ARGV_OFFSET),2,
                    user_address(ENVP_OFFSET),1,&result)==-ZEROOS_ENOMEM);
    assert(create_space_calls==1 && load_calls==1 && alloc_calls==1);
    assert(free_calls==0 && staging_destroy_calls==1 && old_destroy_calls==0);
    assert(finish_calls==1);
    assert_old_image_unchanged();
}

static void test_loader_failure_destroys_only_staging_space(void) {
    struct zeroos_exec_replace_result result={1,1};
    reset_fixture();
    load_result_code=-ZEROOS_EINVAL;
    assert(run_exec(user_address(IMAGE_OFFSET),
                    sizeof(struct zeroos_elf64_ehdr)+
                    sizeof(struct zeroos_elf64_phdr),
                    user_address(ARGV_OFFSET),2,
                    user_address(ENVP_OFFSET),1,&result)==-ZEROOS_EINVAL);
    assert(create_space_calls==1 && load_calls==1);
    assert(staging_destroy_calls==1 && old_destroy_calls==0);
    assert(finish_calls==1 && commit_calls==0);
    assert_old_image_unchanged();
}

static void test_stack_map_failure_releases_frame_and_staging_space(void) {
    struct zeroos_exec_replace_result result={1,1};
    reset_fixture();
    map_result=-1;
    assert(run_exec(user_address(IMAGE_OFFSET),
                    sizeof(struct zeroos_elf64_ehdr)+
                    sizeof(struct zeroos_elf64_phdr),
                    user_address(ARGV_OFFSET),2,
                    user_address(ENVP_OFFSET),1,&result)==-ZEROOS_ENOMEM);
    assert(alloc_calls==1 && free_calls==1 && map_calls==1);
    assert(staging_destroy_calls==1 && old_destroy_calls==0);
    assert(finish_calls==1 && commit_calls==0);
    assert_old_image_unchanged();
}

static void test_commit_refusal_destroys_staged_image_and_keeps_old(void) {
    struct zeroos_exec_replace_result result={1,1};
    reset_fixture();
    commit_result=-1;
    assert(run_exec(user_address(IMAGE_OFFSET),
                    sizeof(struct zeroos_elf64_ehdr)+
                    sizeof(struct zeroos_elf64_phdr),
                    user_address(ARGV_OFFSET),2,
                    user_address(ENVP_OFFSET),1,&result)==-ZEROOS_EBUSY);
    assert(commit_calls==1 && staging_destroy_calls==1 && old_destroy_calls==0);
    assert(activate_calls==0 && storage_exec_calls==0 && finish_calls==1);
    assert_old_image_unchanged();
}

static void test_success_commits_stack_then_destroys_old_root(void) {
    struct zeroos_exec_replace_result result={0};
    reset_fixture();
    assert(run_exec(user_address(IMAGE_OFFSET),
                    sizeof(struct zeroos_elf64_ehdr)+
                    sizeof(struct zeroos_elf64_phdr),
                    user_address(ARGV_OFFSET),2,
                    user_address(ENVP_OFFSET),1,&result)==0);
    assert(result.entry==EXPECTED_ENTRY);
    assert(result.stack_pointer==test_thread.user_stack);
    assert((result.stack_pointer&0xfULL)==0);
    assert(stack_word(result.stack_pointer)==2);
    assert(stack_word(result.stack_pointer+8ULL)==
           ZEROOS_USER_STACK_PAGE+0x0ULL ||
           stack_word(result.stack_pointer+8ULL)>=ZEROOS_USER_STACK_PAGE);
    uint64_t argv0=stack_word(result.stack_pointer+8ULL);
    uint64_t argv1=stack_word(result.stack_pointer+16ULL);
    assert(argv0>=ZEROOS_USER_STACK_PAGE && argv1>=ZEROOS_USER_STACK_PAGE);
    assert(strcmp(stack_string(argv0),"exec-zero")==0);
    assert(strcmp(stack_string(argv1),"arg-one")==0);
    assert(stack_word(result.stack_pointer+24ULL)==0);
    uint64_t env0=stack_word(result.stack_pointer+32ULL);
    assert(env0>=ZEROOS_USER_STACK_PAGE);
    assert(strcmp(stack_string(env0),"EXEC_MODE=production")==0);
    assert(stack_word(result.stack_pointer+40ULL)==0);
    assert_auxv(result.stack_pointer,48ULL);

    assert(commit_calls==1 && activate_calls==1);
    assert(old_destroy_calls==1 && staging_destroy_calls==0);
    assert(storage_exec_calls==1 && finish_calls==1);
    assert(test_process.pid==37 && test_process.generation==9);
    assert(test_process.parent==&parent_process);
    assert(test_process.first_child==&existing_child &&
           test_process.child_count==1);
    assert(test_process.uid==120 && test_process.gid==121);
    assert(test_thread.user_entry==EXPECTED_ENTRY &&
           test_thread.user_stack==result.stack_pointer);
    assert(test_process.address_space.root==
           (uint64_t *)(uintptr_t)&staging_root_storage);
    assert(test_process.address_space.root_physical==STAGING_ROOT_PHYS);
    assert(test_process.execing==0);
    assert(last_storage_pid==37 && last_storage_generation==9);
    assert(event_index('K')<event_index('A'));
    assert(event_index('A')<event_index('D'));
    assert(event_index('D')<event_index('S'));
    assert(event_index('S')<event_index('F'));
    assert(event_index('f')<event_index('K'));
}

static void test_empty_vectors_build_valid_initial_stack(void) {
    struct zeroos_exec_replace_result result={0};
    reset_fixture();
    assert(run_exec(user_address(IMAGE_OFFSET),
                    sizeof(struct zeroos_elf64_ehdr)+
                    sizeof(struct zeroos_elf64_phdr),
                    0,0,0,0,&result)==0);
    assert(result.entry==EXPECTED_ENTRY);
    assert((result.stack_pointer&0xfULL)==0);
    assert(stack_word(result.stack_pointer)==0);
    assert(stack_word(result.stack_pointer+8ULL)==0);
    assert(stack_word(result.stack_pointer+16ULL)==0);
    assert_auxv(result.stack_pointer,24ULL);
    assert(commit_calls==1 && activate_calls==1 && old_destroy_calls==1);
    assert(finish_calls==1 && test_process.execing==0);
}

int main(void) {
    test_invalid_image_rolls_back_and_releases_exec_gate();
    test_bad_user_pointer_rolls_back_before_staging();
    test_invalid_vector_string_rolls_back_before_staging();
    test_preflight_image_vector_and_pointer_limits();
    test_exact_combined_string_budget_is_accepted();
    test_combined_string_budget_plus_one_is_rejected();
    test_unterminated_max_length_string_is_rejected();
    test_exec_admission_and_staging_resource_failures();
    test_loader_failure_destroys_only_staging_space();
    test_stack_map_failure_releases_frame_and_staging_space();
    test_commit_refusal_destroys_staged_image_and_keeps_old();
    test_success_commits_stack_then_destroys_old_root();
    test_empty_vectors_build_valid_initial_stack();
    puts("exec-replace-host-test: PASS (13 transaction scenarios; limits, rollback, staging cleanup, argv/envp/auxv ABI, commit ordering)");
    return 0;
}

/* Deterministic kernel-service fakes. These isolate exec_replace orchestration
 * without pretending to emulate Ring-3 execution or the real VMM/process locks. */
void spinlock_init(struct spinlock *lock) {
    lock->value=0;
    lock->contention=0;
}

uint64_t spin_lock_irqsave(struct spinlock *lock) {
    assert(lock && lock->value==0);
    lock->value=1;
    return 0x5511ULL;
}

void spin_unlock_irqrestore(struct spinlock *lock, uint64_t flags) {
    assert(lock && flags==0x5511ULL && lock->value==1);
    lock->value=0;
}

int process_address_space_copy_from(const struct process *process,
                                    uint64_t source,
                                    void *destination,
                                    uint64_t length) {
    ++copy_calls;
    if (process!=&test_process || !destination || source<USER_BASE)
        return -1;
    uint64_t offset=source-USER_BASE;
    if (offset>USER_BYTES || length>USER_BYTES-offset)
        return -1;
    memcpy(destination,user_memory+offset,(size_t)length);
    return 0;
}

int process_exec_begin(struct process *process, struct thread *thread) {
    ++begin_calls;
    record_event('B');
    if (process!=&test_process || thread!=&test_thread || begin_result ||
        process->execing)
        return -1;
    process->execing=1;
    return 0;
}

int process_exec_finish(struct process *process) {
    ++finish_calls;
    record_event('F');
    if (process!=&test_process || !process->execing || finish_result)
        return -1;
    process->execing=0;
    return 0;
}

int process_get_limits(const struct process *process, uint64_t *max_threads,
                       uint64_t *max_children,
                       uint64_t *max_address_space_pages) {
    (void)max_threads;
    (void)max_children;
    if (process!=&test_process || get_limits_result)
        return -1;
    *max_address_space_pages=max_pages;
    return 0;
}

int process_exec_commit(struct process *process, struct vmm_space *staging,
                        struct vmm_space *old_space_out,
                        struct thread *thread, uint64_t entry,
                        uint64_t stack_pointer) {
    ++commit_calls;
    record_event('K');
    last_entry=entry;
    last_stack=stack_pointer;
    if (process!=&test_process || thread!=&test_thread || !staging ||
        !staging->root || commit_result)
        return -1;
    *old_space_out=process->address_space;
    process->address_space=*staging;
    staging->root=0;
    staging->root_physical=0;
    staging->mapped_pages=0;
    staging->max_pages=0;
    process->resident_pages=process->address_space.mapped_pages;
    thread->user_entry=entry;
    thread->user_stack=stack_pointer;
    return 0;
}

int vmm_space_create(struct vmm_space *space) {
    ++create_space_calls;
    record_event('C');
    if (!space || create_space_result)
        return -1;
    memset(space,0,sizeof(*space));
    space->root=(uint64_t *)(uintptr_t)&staging_root_storage;
    space->root_physical=STAGING_ROOT_PHYS;
    return 0;
}

int vmm_space_set_page_limit(struct vmm_space *space, uint64_t page_limit) {
    if (!space || !space->root || set_limit_result)
        return -1;
    space->max_pages=page_limit;
    return 0;
}

int elf_load_image_into_space(struct vmm_space *space, const void *image,
                              uint64_t image_size,
                              struct zeroos_elf_load_result *result) {
    const struct zeroos_elf64_ehdr *header=image;
    ++load_calls;
    record_event('L');
    assert(space && space->root && image && result);
    assert(image_size>=sizeof(*header));
    assert(header->phnum==1);
    if (load_result_code)
        return load_result_code;
    result->entry=EXPECTED_ENTRY;
    result->program_header_address=EXPECTED_PHDR;
    result->mapped_pages=2;
    space->mapped_pages=2;
    return 0;
}

void *page_alloc_zero(void) {
    ++alloc_calls;
    record_event('P');
    if (alloc_result)
        return 0;
    memset(stack_page,0,sizeof(stack_page));
    return stack_page;
}

void page_free(void *page) {
    assert(page==stack_page);
    ++free_calls;
    record_event('f');
}

int vmm_space_map_page(struct vmm_space *space, uint64_t virtual_address,
                       uint64_t physical_address, uint64_t flags) {
    ++map_calls;
    record_event('M');
    assert(space && space->root);
    assert(virtual_address==ZEROOS_USER_STACK_PAGE);
    assert(physical_address==(uint64_t)(uintptr_t)stack_page);
    assert(flags==(VMM_USER|VMM_WRITABLE|VMM_NO_EXECUTE));
    if (map_result)
        return map_result;
    ++space->mapped_pages;
    return 0;
}

int vmm_space_activate(const struct vmm_space *space) {
    ++activate_calls;
    record_event('A');
    assert(space==&test_process.address_space);
    assert(space->root==(uint64_t *)(uintptr_t)&staging_root_storage);
    return activate_result;
}

int vmm_space_destroy(struct vmm_space *space) {
    assert(space && space->root);
    if (space->root==(uint64_t *)(uintptr_t)&staging_root_storage) {
        ++staging_destroy_calls;
        record_event('X');
    } else if (space->root==(uint64_t *)(uintptr_t)&old_root_storage) {
        ++old_destroy_calls;
        record_event('D');
    } else {
        assert(!"unexpected address-space root passed to destroy");
    }
    if (destroy_result)
        return destroy_result;
    memset(space,0,sizeof(*space));
    return 0;
}

void storage_process_exec(uint64_t pid, uint32_t generation) {
    ++storage_exec_calls;
    record_event('S');
    last_storage_pid=pid;
    last_storage_generation=generation;
}
