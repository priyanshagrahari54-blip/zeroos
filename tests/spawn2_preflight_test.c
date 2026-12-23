/* Host reproduction of the exec_spawn2 pre-flight (kernel/exec.c): the
 * exact validation sequence the kernel runs on the three embedded images
 * before any mapping happens - PT_INTERP path check, parse as
 * MAIN/INTERPRETER/LIBRARY, then the NEEDED<->soname cross-check.  When a
 * guest spawn fails with -EINVAL this test pinpoints which stage rejects
 * the real byte streams (DYNAMIC_LINKING.md section 9).
 *
 * Usage: spawn2-preflight-test <main> <interpreter> <library> */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "elf.h"
#include "elf_dynamic.h"

static unsigned char *slurp(const char *path, uint64_t *size_out) {
    FILE *file=fopen(path,"rb");
    unsigned char *buffer;
    long length;
    if (!file) {
        fprintf(stderr,"cannot open %s\n",path);
        return 0;
    }
    if (fseek(file,0,SEEK_END)!=0 || (length=ftell(file))<=0) {
        fclose(file);
        return 0;
    }
    rewind(file);
    buffer=(unsigned char *)malloc((size_t)length);
    if (!buffer || fread(buffer,1,(size_t)length,file)!=(size_t)length) {
        free(buffer);
        fclose(file);
        return 0;
    }
    fclose(file);
    *size_out=(uint64_t)length;
    return buffer;
}

#define STAGE(label, expr) do { \
    int rc=(expr); \
    printf("%-28s rc=%d\n",(label),rc); \
    if (rc!=0) { \
        fprintf(stderr,"preflight failed at stage: %s\n",(label)); \
        return 1; \
    } \
} while (0)

int main(int argc, char **argv) {
    unsigned char *main_image,*interp_image,*lib_image;
    uint64_t main_size=0,interp_size=0,lib_size=0;
    struct zeroos_dyn_info main_info,interp_info,lib_info;
    char interp_path[ZEROOS_DYN_NAME_MAX];

    if (argc!=4) {
        fprintf(stderr,"usage: %s <main> <interp> <lib>\n",argv[0]);
        return 2;
    }
    main_image=slurp(argv[1],&main_size);
    interp_image=slurp(argv[2],&interp_size);
    lib_image=slurp(argv[3],&lib_size);
    if (!main_image || !interp_image || !lib_image)
        return 2;

    STAGE("interp_path",
          elf_dynamic_interp_path(main_image,main_size,
                                  interp_path,sizeof(interp_path)));
    printf("%-28s %s\n","interp path",interp_path);
    STAGE("parse MAIN",
          elf_dynamic_parse(main_image,main_size,
                            ZEROOS_DYN_POLICY_MAIN,&main_info));
    printf("%-28s needed=%u soname=%d\n","main info",
           main_info.needed_count,main_info.has_soname);
    STAGE("parse INTERPRETER",
          elf_dynamic_parse(interp_image,interp_size,
                            ZEROOS_DYN_POLICY_INTERPRETER,&interp_info));
    STAGE("parse LIBRARY",
          elf_dynamic_parse(lib_image,lib_size,
                            ZEROOS_DYN_POLICY_LIBRARY,&lib_info));
    printf("%-28s soname=%s\n","library info",lib_info.soname);
    STAGE("check_needed",
          elf_dynamic_check_needed(&main_info,&lib_info,1));

    printf("spawn2 preflight: PASS\n");
    free(main_image);
    free(interp_image);
    free(lib_image);
    return 0;
}
