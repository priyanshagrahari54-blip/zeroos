#define _GNU_SOURCE

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

#include "acpi.h"

#define TEST_PHYSICAL_BASE 0x80000000ULL
#define TEST_MEMORY_SIZE 0x10000ULL
#define RSDP_OFFSET 0x1000ULL
#define XSDT_OFFSET 0x2000ULL
#define MADT_OFFSET 0x3000ULL
#define MULTIBOOT_TOTAL_SIZE 64U
#define ACPI_HEADER_SIZE 36U

static uint8_t *test_memory;

static void put_u32(uint8_t *destination, uint32_t value) {
    memcpy(destination,&value,sizeof(value));
}

static void put_u64(uint8_t *destination, uint64_t value) {
    memcpy(destination,&value,sizeof(value));
}

static void set_checksum(uint8_t *bytes, uint32_t length,
                         uint32_t checksum_offset) {
    uint8_t sum=0;
    bytes[checksum_offset]=0;
    for (uint32_t i=0; i<length; ++i)
        sum=(uint8_t)(sum+bytes[i]);
    bytes[checksum_offset]=(uint8_t)(0U-sum);
}

static void set_sdt_header(uint8_t *table, const char signature[4],
                           uint32_t length) {
    memcpy(table,signature,4U);
    put_u32(table+4U,length);
    table[8U]=1U;
    table[9U]=0U;
}

static int build_fixture(int malformed_x2apic_entry,
                         uint64_t xsdt_physical_override) {
    uint8_t *boot=test_memory;
    uint8_t *tag=boot+8U;
    uint8_t *rsdp=tag+8U;
    uint8_t *xsdt=test_memory+XSDT_OFFSET;
    uint8_t *madt=test_memory+MADT_OFFSET;
    uint32_t cursor=ACPI_HEADER_SIZE+8U;
    uint32_t madt_length;

    memset(test_memory,0,(size_t)TEST_MEMORY_SIZE);
    put_u32(boot,MULTIBOOT_TOTAL_SIZE);
    put_u32(boot+4U,0U);
    put_u32(tag,15U); /* MULTIBOOT_TAG_TYPE_ACPI_NEW */
    put_u32(tag+4U,44U);

    memcpy(rsdp,"RSD PTR ",8U);
    memcpy(rsdp+9U,"ZEROOS",6U);
    rsdp[15U]=2U;
    put_u32(rsdp+16U,0U);
    put_u32(rsdp+20U,36U);
    put_u64(rsdp+24U,xsdt_physical_override ? xsdt_physical_override :
            TEST_PHYSICAL_BASE+XSDT_OFFSET);
    set_checksum(rsdp,20U,8U);
    set_checksum(rsdp,36U,32U);

    put_u32(boot+56U,0U); /* Multiboot end tag */
    put_u32(boot+60U,8U);

    set_sdt_header(xsdt,"XSDT",ACPI_HEADER_SIZE+8U);
    put_u64(xsdt+ACPI_HEADER_SIZE,TEST_PHYSICAL_BASE+MADT_OFFSET);
    set_checksum(xsdt,ACPI_HEADER_SIZE+8U,9U);

    /* Fixed Local APIC address and flags in the MADT body. */
    put_u32(madt+ACPI_HEADER_SIZE,0xfee00000U);
    put_u32(madt+ACPI_HEADER_SIZE+4U,1U);

    /* Enabled BSP, followed by a disabled-but-online-capable CPU. */
    madt[cursor]=0U;
    madt[cursor+1U]=8U;
    madt[cursor+2U]=0U;
    madt[cursor+3U]=0U;
    put_u32(madt+cursor+4U,1U);
    cursor+=8U;

    madt[cursor]=0U;
    madt[cursor+1U]=8U;
    madt[cursor+2U]=2U;
    madt[cursor+3U]=2U;
    put_u32(madt+cursor+4U,2U);
    cursor+=8U;

    /* Active x2APIC with the same identity as a legacy entry (dedupe). */
    madt[cursor]=9U;
    madt[cursor+1U]=malformed_x2apic_entry ? 12U : 16U;
    put_u32(madt+cursor+4U,1U);
    put_u32(madt+cursor+8U,1U);
    put_u32(madt+cursor+12U,1U);
    cursor+=malformed_x2apic_entry ? 12U : 16U;

    if (!malformed_x2apic_entry) {
        /* A second x2APIC ID must not be truncated to the legacy 8-bit field. */
        madt[cursor]=9U;
        madt[cursor+1U]=16U;
        put_u32(madt+cursor+4U,0x101U);
        put_u32(madt+cursor+8U,1U);
        put_u32(madt+cursor+12U,3U);
        cursor+=16U;
    }

    /* A matching legacy record is deliberately repeated after type 9. */
    if (!malformed_x2apic_entry) {
        madt[cursor]=0U;
        madt[cursor+1U]=8U;
        madt[cursor+2U]=1U;
        madt[cursor+3U]=1U;
        put_u32(madt+cursor+4U,1U);
        cursor+=8U;
    }

    madt_length=cursor;
    set_sdt_header(madt,"APIC",madt_length);
    put_u32(madt+ACPI_HEADER_SIZE,0xfee00000U);
    put_u32(madt+ACPI_HEADER_SIZE+4U,1U);
    set_checksum(madt,madt_length,9U);
    return 0;
}

static int check(int condition, const char *message) {
    if (condition)
        return 0;
    fprintf(stderr,"acpi_smp_host_test: FAIL: %s\n",message);
    return -1;
}

int main(void) {
    void *mapping=mmap((void *)(uintptr_t)TEST_PHYSICAL_BASE,
                       (size_t)TEST_MEMORY_SIZE,
                       PROT_READ|PROT_WRITE,
                       MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE,
                       -1,0);
    if (mapping==MAP_FAILED) {
        fprintf(stderr,"acpi_smp_host_test: cannot map 2-GiB test window: %s\n",
                strerror(errno));
        return 1;
    }
    if ((uintptr_t)mapping>=0x100000000ULL) {
        fprintf(stderr,"acpi_smp_host_test: mapping is outside 4-GiB bootstrap range\n");
        (void)munmap(mapping,(size_t)TEST_MEMORY_SIZE);
        return 1;
    }
    test_memory=(uint8_t *)mapping;

    if (build_fixture(0,0)!=0 || acpi_discover((uint64_t)(uintptr_t)test_memory)!=0)
        return 1;
    const struct acpi_info *info=acpi_info();
    if (check(info->valid && info->error==ZEROOS_ACPI_ERROR_NONE,
              "valid mixed MADT was rejected")!=0 ||
        check(info->processor_count==3U,
              "enabled legacy/x2APIC processors were not deduplicated")!=0 ||
        check(info->processors[0].apic_id==0U &&
              info->processors[1].apic_id==1U &&
              info->processors[2].apic_id==0x101U,
              "legacy or full-width x2APIC IDs were parsed incorrectly")!=0 ||
        check(info->processors[2].processor_uid==3U,
              "x2APIC processor UID was truncated")!=0)
        return 1;

    if (build_fixture(1,0)!=0 || acpi_discover((uint64_t)(uintptr_t)test_memory)!=0)
        return 1;
    info=acpi_info();
    if (check(!info->valid && info->error==ZEROOS_ACPI_ERROR_BAD_MADT,
              "short x2APIC entry was not rejected")!=0)
        return 1;

    if (build_fixture(0,(1ULL<<32)+XSDT_OFFSET)!=0 ||
        acpi_discover((uint64_t)(uintptr_t)test_memory)!=0)
        return 1;
    info=acpi_info();
    if (check(!info->valid && info->error==ZEROOS_ACPI_ERROR_BAD_ROOT,
              "table root above the temporary identity map was not rejected")!=0)
        return 1;

    (void)munmap(mapping,(size_t)TEST_MEMORY_SIZE);
    puts("acpi_smp_host_test: PASS (high physical root, MADT type 0/9, enabled filtering, dedupe, full-width IDs, malformed records)");
    return 0;
}
