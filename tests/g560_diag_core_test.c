#include <stdio.h>
#include "g560_diag_core.h"

static unsigned checks;
static unsigned failures;
#define CHECK(expr) do { checks++; if (!(expr)) { failures++; \
    fprintf(stderr,"FAIL %s:%d: %s\n",__FILE__,__LINE__,#expr); } } while (0)

int main(void) {
    struct g560_diag_facts f={
        .pci_functions=8,
        .display_functions=1,
        .ironlake_matches=1,
        .usb_controllers=1,
        .network_controllers=1,
        .audio_controllers=1,
        .storage_controllers=2,
        .acpi_madt_valid=1,
        .framebuffer_active=1,
        .ironlake_snapshot_valid=1
    };
    uint32_t r=g560_diag_evaluate(&f);
    CHECK((r&G560_DIAG_USB_HCD_GAP)!=0);
    CHECK((r&G560_DIAG_NETWORK_DRIVER_GAP)!=0);
    CHECK((r&G560_DIAG_AUDIO_ENGINE_GAP)!=0);
    CHECK((r&G560_DIAG_STORAGE_NOT_PROBED)!=0);
    CHECK((r&(G560_DIAG_ACPI_UNAVAILABLE|G560_DIAG_FRAMEBUFFER_UNAVAILABLE|
              G560_DIAG_TARGET_GPU_ABSENT|G560_DIAG_GPU_STATE_UNAVAILABLE|
              G560_DIAG_PCI_TABLE_OVERFLOW))==0);

    f.acpi_madt_valid=0;
    f.framebuffer_active=0;
    f.ironlake_matches=0;
    f.pci_overflow=1;
    r=g560_diag_evaluate(&f);
    CHECK((r&G560_DIAG_ACPI_UNAVAILABLE)!=0);
    CHECK((r&G560_DIAG_FRAMEBUFFER_UNAVAILABLE)!=0);
    CHECK((r&G560_DIAG_TARGET_GPU_ABSENT)!=0);
    CHECK((r&G560_DIAG_PCI_TABLE_OVERFLOW)!=0);
    CHECK((g560_diag_evaluate(0))==0xffffffffU);
    printf("g560-diagnostic-core-test: checks=%u failures=%u\n",checks,failures);
    return failures ? 1 : 0;
}
