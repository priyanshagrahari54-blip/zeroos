#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "zd5_open_stack_core.h"

static void put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)(v >> 8);
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)((v >> 24) & 0xFFU);
    p[1] = (uint8_t)((v >> 16) & 0xFFU);
    p[2] = (uint8_t)((v >> 8) & 0xFFU);
    p[3] = (uint8_t)(v & 0xFFU);
}

static void test_spatial_and_plc(void)
{
    int16_t pcm[4] = { 10000, 0, 10000, 0 };
    struct zbinaural_cfg cfg = { 45, 64U, 256U };
    zbinaural_pan_crossfeed(pcm, 2U, &cfg);
    /* Right channel receives crossfeed from left; left attenuated slightly by +45 pan. */
    assert(pcm[1] > 0 && pcm[0] < 10000);

    int16_t plc[16];
    zbt_plc_conceal(10000, -10000, plc, 8U);
    assert(plc[0] < 10000 && plc[14] < plc[0]);
    assert(plc[1] > -10000 && plc[15] > plc[1]);
}

static void test_poly1305_pkg(void)
{
    uint8_t key[ZEROOS_POLY1305_KEY_LEN];
    uint8_t payload[32] = "ZeroOS-Open-Driver-Package-v1.0";
    struct zpkg_manifest m;
    memset(key, 0x33, sizeof(key));
    m.magic = ZPKG_MAGIC;
    m.version = 1U;
    m.flags = 0U;
    m.pci_vendor = 0x10ECU;
    m.pci_device = 0x8136U;
    m.payload_len = sizeof(payload);
    zeroos_poly1305(key, payload, sizeof(payload), m.tag);
    assert(zpkg_verify_manifest(&m, payload, sizeof(payload), key) == 0);
    payload[0] ^= 0x01U; /* Tamper */
    assert(zpkg_verify_manifest(&m, payload, sizeof(payload), key) == -1);
}

static void test_pe_and_brcm(void)
{
    uint8_t exe[256];
    struct zpe_info info;
    memset(exe, 0, sizeof(exe));
    exe[0] = 'M'; exe[1] = 'Z';
    put_le32(exe + 0x3C, 0x80U);
    exe[0x80] = 'P'; exe[0x81] = 'E';
    put_le16(exe + 0x84, ZPE_MACHINE_AMD64);
    put_le16(exe + 0x86, 5U);
    put_le16(exe + 0x94, 112U); /* opt header size */
    put_le16(exe + 0x98, 0x020BU); /* PE32+ */
    put_le32(exe + 0x98 + 56U, 0x20000U);
    put_le16(exe + 0x98 + 68U, ZPE_SUBSYS_GUI);
    assert(zpe_inspect_header(exe, sizeof(exe), &info) == ZPE_ERR_UNSUPPORTED_RUNTIME);
    assert(info.is_64bit == 1U && info.runtime_supported == 0U &&
           info.subsystem == ZPE_SUBSYS_GUI && info.num_sections == 5U);

    uint8_t fw[8 + 16 + 8 + 12];
    struct zbrcm_fw_summary sum;
    memset(fw, 0xAA, sizeof(fw));
    fw[0] = ZBRCM_FW_TYPE_UCODE; fw[1] = 0; fw[2] = 0; fw[3] = 0;
    put_be32(fw + 4, 16U);
    fw[24] = ZBRCM_FW_TYPE_IV; fw[25] = 0; fw[26] = 0; fw[27] = 0;
    put_be32(fw + 28, 12U);
    assert(zbrcm_parse_fw_container(fw, sizeof(fw), &sum) == 0);
    assert(sum.valid == 1U && sum.section_count == 2U &&
           sum.ucode_bytes == 16U && sum.iv_bytes == 12U);
    assert(zbrcm_parse_fw_container(fw, sizeof(fw) - 2U, &sum) == -1);
}

int main(void)
{
    test_spatial_and_plc();
    test_poly1305_pkg();
    test_pe_and_brcm();
    printf("zd5-open-stack-core-test: PASS (spatial+plc+poly1305-pkg+pe-inspect+brcm-hdr)\n");
    return 0;
}
