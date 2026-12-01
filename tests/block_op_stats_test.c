#include <stdint.h>
#include <stdio.h>
#include "storage/block_op_stats.h"

static unsigned checks;
static unsigned failures;

#define CHECK(condition) do { \
    ++checks; \
    if (!(condition)) { \
        ++failures; \
        fprintf(stderr,"FAIL %s:%d: %s\\n",__FILE__,__LINE__,#condition); \
    } \
} while (0)

int main(void) {
    uint32_t index=0xfeedbeefU;

    CHECK(block_op_stats_index(BLOCK_OP_READ,&index)==0 && index==BLOCK_OP_READ);
    CHECK(block_op_stats_index(BLOCK_OP_WRITE,&index)==0 && index==BLOCK_OP_WRITE);
    CHECK(block_op_stats_index(BLOCK_OP_FLUSH,&index)==0 && index==BLOCK_OP_FLUSH);

    index=0xfeedbeefU;
    CHECK(block_op_stats_index(BLOCK_OP_STATS_COUNT,&index)!=0);
    CHECK(index==0xfeedbeefU);

    index=0xfeedbeefU;
    CHECK(block_op_stats_index(0xffffffffU,&index)!=0);
    CHECK(index==0xfeedbeefU);
    CHECK(block_op_stats_index(BLOCK_OP_READ,0)!=0);
    CHECK(BLOCK_OP_STATS_COUNT==3U);

    printf("block-op-stats-test: %u checks, %u failures\\n",checks,failures);
    return failures ? 1 : 0;
}
