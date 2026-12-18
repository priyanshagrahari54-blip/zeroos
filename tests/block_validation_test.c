#include <stdint.h>
#include "storage/block_validation.h"

static int failures;

static void expect(int condition) {
    if (!condition)
        ++failures;
}

int main(void) {
    uint32_t sectors=0xdeadbeefU;

    expect(zeroos_block_sector_size_valid(512));
    expect(zeroos_block_sector_size_valid(4096));
    expect(!zeroos_block_sector_size_valid(0));
    expect(!zeroos_block_sector_size_valid(1));
    expect(!zeroos_block_sector_size_valid(16));
    expect(!zeroos_block_sector_size_valid(256));
    expect(!zeroos_block_sector_size_valid(8192));
    expect(!zeroos_block_sector_size_valid(768));

    expect(zeroos_block_request_sector_count(512,512,8,&sectors)==0);
    expect(sectors==1);
    expect(zeroos_block_request_sector_count(4096,4096,8,&sectors)==0);
    expect(sectors==1);
    expect(zeroos_block_request_sector_count(513,512,8,&sectors)!=0);
    expect(sectors==0);
    expect(zeroos_block_request_sector_count(512,256,8,&sectors)!=0);
    expect(sectors==0);

    /* A count beyond max_sectors is rejected while still uint64_t; it must
     * never wrap through uint32_t into a small accepted count. */
    expect(zeroos_block_request_sector_count(0x100000000ULL*512ULL,
                                             512,0xffffffffU,&sectors)!=0);
    expect(sectors==0);

    /* Segment sums up to 32 * UINT32_MAX remain representable in uint64_t,
     * then fail the configured device capacity before narrowing. */
    expect(zeroos_block_request_sector_count(32ULL*0xffffffffULL,
                                             512,65535,&sectors)!=0);
    expect(sectors==0);

    return failures ? 1 : 0;
}
