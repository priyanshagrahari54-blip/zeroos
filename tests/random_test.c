#include <stdint.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "random.h"
#include "syscall.h"
#include "sync.h"
struct source { unsigned count,fail_at; };
uint64_t spin_lock_irqsave(struct spinlock *lock) { (void)lock; return 0; }
void spin_unlock_irqrestore(struct spinlock *lock,uint64_t flags) { (void)lock; (void)flags; }
static int word(void *context,uint64_t *out) {
    struct source *s=context;
    if (s->count++==s->fail_at) return -1;
    *out=0x0807060504030201ULL;
    return 0;
}
int main(void) {
    struct source src={0,UINT32_MAX};
    uint8_t bytes[ZEROOS_RANDOM_MAX+1];
    memset(bytes,0xaa,sizeof(bytes));
    assert(random_fill_from_source(bytes,9,word,&src)==0);
    for (unsigned i=0;i<9;++i) assert(bytes[i]==(i%8)+1);
    assert(bytes[9]==0xaa && src.count==2);
    memset(bytes,0xaa,sizeof(bytes)); src=(struct source){0,1};
    assert(random_fill_from_source(bytes,17,word,&src)==-ZEROOS_EAGAIN);
    for (unsigned i=0;i<17;++i) assert(bytes[i]==0);
    assert(bytes[17]==0xaa);
    assert(random_fill_from_source(bytes,0,word,&src)==-ZEROOS_EINVAL);
    assert(random_fill_from_source(bytes,ZEROOS_RANDOM_MAX+1,word,&src)==-ZEROOS_EINVAL);
    assert(random_fill_from_source(0,4,word,&src)==-ZEROOS_EINVAL);
    assert(random_fill_from_source(bytes,4,0,&src)==-ZEROOS_EINVAL);
    memset(bytes,0xaa,sizeof(bytes));
    if (!random_hardware_available()) {
        assert(random_hardware_fill(bytes,12)==-ZEROOS_ENOSYS);
        for (unsigned i=0;i<12;++i) assert(bytes[i]==0);
    } else {
        int rc=random_hardware_fill(bytes,12);
        assert(rc==0 || rc==-ZEROOS_EAGAIN);
    }
    puts("hardware random source tests: PASS");
    return 0;
}
