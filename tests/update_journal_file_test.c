#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <zeroos/desktop/update_journal_store.h>

/* Host persistence evidence only: not an OS block-device or guest boot test. */
static int file_read(void *ctx,unsigned slot,uint8_t *out) {
    int fd=*(int *)ctx;
    if (slot>=2) return -22;
    return pread(fd,out,ZD_JOURNAL_SECTOR_SIZE,(off_t)slot*ZD_JOURNAL_SECTOR_SIZE)==
        ZD_JOURNAL_SECTOR_SIZE ? 0 : -5;
}
static int file_write(void *ctx,unsigned slot,const uint8_t *in) {
    int fd=*(int *)ctx;
    if (slot>=2) return -22;
    return pwrite(fd,in,ZD_JOURNAL_SECTOR_SIZE,(off_t)slot*ZD_JOURNAL_SECTOR_SIZE)==
        ZD_JOURNAL_SECTOR_SIZE ? 0 : -5;
}
static int file_flush(void *ctx) { return fsync(*(int *)ctx)==0 ? 0 : -5; }
int main(void) {
    char path[]="/tmp/zeroos-journal-test-XXXXXX";
    int fd=mkstemp(path),status;
    uint8_t zero[2*ZD_JOURNAL_SECTOR_SIZE]={0};
    uint8_t record[ZD_UPDATE_JOURNAL_SIZE],out[ZD_UPDATE_JOURNAL_SIZE];
    struct zd_journal_sector_ops ops={file_read,file_write,file_flush,&fd};
    assert(fd>=0);
    assert(write(fd,zero,sizeof(zero))==(ssize_t)sizeof(zero));
    assert(fsync(fd)==0);
    pid_t child=fork();
    assert(child>=0);
    if (child==0) {
        memset(record,0x5c,sizeof(record));
        _exit(zd_journal_sector_store(&ops,record,sizeof(record))==0 ? 0 : 1);
    }
    assert(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==0);
    assert(close(fd)==0);
    fd=open(path,O_RDWR);
    assert(fd>=0);
    assert(zd_journal_sector_load(&ops,out)==0);
    memset(record,0x5c,sizeof(record));
    assert(!memcmp(record,out,sizeof(record)));
    memset(record,0x72,sizeof(record));
    assert(zd_journal_sector_store(&ops,record,sizeof(record))==0);
    assert(close(fd)==0);
    fd=open(path,O_RDONLY); assert(fd>=0);
    assert(zd_journal_sector_load(&ops,out)==0 && !memcmp(record,out,sizeof(record)));
    assert(close(fd)==0);
    assert(unlink(path)==0);
    puts("update journal host file persistence test: PASS");
    return 0;
}
