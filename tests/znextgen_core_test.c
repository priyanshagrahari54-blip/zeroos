#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "znextgen_core.h"

int main(void)
{
    /* 1. io_uring-style SQ/CQ ring */
    struct zring_sqe sq[8];
    struct zring_cqe cq[8];
    struct zring_ctx ring;
    struct zring_sqe e = { ZRING_OP_READ, 0U, 3U, 4096U, 0ULL, 0xCAFEULL };
    struct zring_sqe out_sqe;
    struct zring_cqe out_cqe;
    assert(zring_init(&ring, sq, cq, 8U) == 0);
    assert(zring_submit(&ring, &e) == 0);
    assert(zring_pop_sqe(&ring, &out_sqe) == 0 && out_sqe.user_data == 0xCAFEULL);
    assert(zring_push_cqe(&ring, out_sqe.user_data, 4096) == 0);
    assert(zring_poll_cqe(&ring, &out_cqe) == 0 && out_cqe.res == 4096);

    /* 2. eBPF-style verifier-proven filter (drop non-IPv4 0x0800) */
    uint8_t eth_ip[14] = {0}; eth_ip[12] = 0x08U; eth_ip[13] = 0x00U;
    uint8_t eth_xx[14] = {0}; eth_xx[12] = 0x86U; eth_xx[13] = 0xDDU;
    const struct zbpf_insn filt[] = {
        { ZBPF_LD_H,    0, 0, 0, 12U    },
        { ZBPF_JEQ_JMP, 0, 1, 0, 0x0800U },
        { ZBPF_RET_IMM, 0, 0, 0, 0U     }, /* DROP */
        { ZBPF_RET_IMM, 0, 0, 0, 1U     }, /* PASS */
    };
    assert(zbpf_verify(filt, 4U) == 0);
    assert(zbpf_exec(filt, 4U, eth_ip, sizeof(eth_ip)) == 1);
    assert(zbpf_exec(filt, 4U, eth_xx, sizeof(eth_xx)) == 0);
    /* Reject bad backward/zero jump */
    const struct zbpf_insn bad[] = {
        { ZBPF_JEQ_JMP, 0, 0, 0, 0U },
        { ZBPF_RET_IMM, 0, 0, 0, 0U },
    };
    assert(zbpf_verify(bad, 2U) == -1);

    /* 3. Sandboxed ZAPP VM */
    const struct zbpf_insn app[] = {
        { ZBPF_MOV_IMM, 0, 0, 0, 40U },
        { ZBPF_ADD_IMM, 0, 0, 0, 2U  },
        { ZBPF_RET_R0,  0, 0, 0, 0U  },
    };
    struct zapp_result ar;
    assert(zapp_run_sandboxed(app, 3U, ZAPP_CAP_DISPLAY, ZAPP_CAP_NET, 100U, &ar) == -1 && ar.cap_denied == 1U);
    assert(zapp_run_sandboxed(app, 3U, ZAPP_CAP_DISPLAY, ZAPP_CAP_DISPLAY, 2U, &ar) == -1 && ar.faulted == 1U);
    assert(zapp_run_sandboxed(app, 3U, ZAPP_CAP_DISPLAY, ZAPP_CAP_DISPLAY, 10U, &ar) == 0 && ar.exit_code == 42);

    /* 4. ARC-like scan-resistant cache */
    struct zarc_policy arc;
    zarc_init(&arc, 4U);
    assert(zarc_on_access(&arc, 0, 0, 0, 0) == 0); /* miss -> t1=1 */
    assert(zarc_on_access(&arc, 1, 0, 0, 0) == 0); /* promote -> t2=1 */
    assert(zarc_on_access(&arc, 0, 0, 0, 0) == 0); /* t1=1, t2=1 */
    assert(zarc_on_access(&arc, 0, 0, 0, 0) == 0); /* t1=2, t2=1 */
    assert(zarc_on_access(&arc, 0, 0, 0, 0) == 0); /* t1=3, t2=1 */
    assert(zarc_on_access(&arc, 0, 0, 0, 0) == 1); /* evict from T1, T2 hot protected! */

    /* 5. Standard RFC 3720 / iSCSI CRC32C("123456789") == 0xE3069283 */
    const uint8_t test_vec[] = "123456789";
    assert(zcrc32c_fast(test_vec, 9U, 0U) == 0xE3069283U);

    uint32_t fb[17];
    zfb_fill_xrgb_fast64(fb, 17U, 0x00112233U);
    for (int i = 0; i < 17; ++i) assert(fb[i] == 0x00112233U);

    /* 6. Low-latency stereo audio ring */
    int16_t abuf[16], in_lr[8] = {1,2,3,4,5,6,7,8}, out_lr[12];
    struct zaud_ll_ring aring;
    assert(zaud_ll_init(&aring, abuf, 8U) == 0);
    assert(zaud_ll_write(&aring, in_lr, 4U) == 4U);
    assert(zaud_ll_read(&aring, out_lr, 6U) == 4U && aring.underruns == 1U);
    assert(out_lr[0] == 1 && out_lr[7] == 8 && out_lr[8] == 0 && out_lr[11] == 0);

    printf("znextgen-core-test: PASS (io_uring+zbpf+zapp+zarc+crc32c+fill64+ll_audio)\n");
    return 0;
}
