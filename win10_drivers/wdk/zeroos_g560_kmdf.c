/*
 * ZeroOS Lenovo G560 — Safe Windows 10 KMDF Kernel-Mode Driver (.sys)
 * Supports BOTH Windows 10 32-bit (x86 / Win32) & 64-bit (x64 / AMD64).
 *
 * SAFETY DESIGN:
 *   - Binds to virtual root device (Root\ZeroOSG560DrvPack) so installing it
 *     in Test Mode NEVER replaces or risks Windows 10's live display, disk,
 *     audio, Wi-Fi, or USB boot drivers.
 *   - Executes real ZeroOS pure-integer, zero-heap, zero-FP/SIMD driver cores
 *     (starting with the 10/10 zdrv_unified_selftest gate) directly in Ring 0.
 *   - EC0 hardware writes remain strictly disabled (ec_write_allowed == 0).
 *   - Requires Microsoft WDK 10 + Test-Signing Mode (or EV WHQL signing for
 *     retail Secure Boot deployments). NO fake signatures or spoofing.
 */

#include <ntddk.h>
#include <wdf.h>

#include "zeroos_g560_kmdf.h"
#include "zdrv_unified_selftest.h"
#include "ec_g560_core.h"

typedef struct _ZEROOS_DEV_CTX {
    struct zeroos_g560_kmdf_status status;
} ZEROOS_DEV_CTX, *PZEROOS_DEV_CTX;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(ZEROOS_DEV_CTX, ZeroOsGetDevCtx)

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD ZeroOsEvtDeviceAdd;
EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL ZeroOsEvtIoDeviceControl;

static void ZeroOsRefreshSelftest(PZEROOS_DEV_CTX ctx)
{
    struct zust_report rep;
    int rc;

    RtlZeroMemory(&rep, sizeof(rep));
    rc = zdrv_unified_run_all(&rep);

    ctx->status.magic            = ZEROOS_G560_STATUS_MAGIC;
    ctx->status.struct_size      = (uint32_t)sizeof(ctx->status);
#if defined(_M_IX86)
    ctx->status.arch_bits        = 32U;
#else
    ctx->status.arch_bits        = 64U;
#endif
    ctx->status.core_count       = 63U;
    ctx->status.selftest_passed  = rep.passed;
    ctx->status.selftest_total   = rep.total;
    ctx->status.selftest_mask    = rep.pass_mask;
    ctx->status.ec_write_allowed = (uint32_t)ec_g560_write_allowed();
    ctx->status.last_rc          = (uint32_t)rc;
}

VOID ZeroOsEvtIoDeviceControl(
    _In_ WDFQUEUE   Queue,
    _In_ WDFREQUEST Request,
    _In_ size_t     OutputBufferLength,
    _In_ size_t     InputBufferLength,
    _In_ ULONG      IoControlCode)
{
    UNREFERENCED_PARAMETER(InputBufferLength);

    WDFDEVICE device = WdfIoQueueGetDevice(Queue);
    PZEROOS_DEV_CTX ctx = ZeroOsGetDevCtx(device);
    NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
    size_t info = 0;

    if (IoControlCode == IOCTL_ZEROOS_G560_QUERY_STATUS ||
        IoControlCode == IOCTL_ZEROOS_G560_RUN_SELFTEST) {
        PVOID outBuf = NULL;
        if (OutputBufferLength < sizeof(struct zeroos_g560_kmdf_status)) {
            status = STATUS_BUFFER_TOO_SMALL;
        } else {
            status = WdfRequestRetrieveOutputBuffer(
                Request, sizeof(struct zeroos_g560_kmdf_status), &outBuf, NULL);
            if (NT_SUCCESS(status)) {
                if (IoControlCode == IOCTL_ZEROOS_G560_RUN_SELFTEST) {
                    ZeroOsRefreshSelftest(ctx);
                }
                ctx->status.ioctl_calls++;
                RtlCopyMemory(outBuf, &ctx->status, sizeof(ctx->status));
                info = sizeof(ctx->status);
            }
        }
    }

    WdfRequestCompleteWithInformation(Request, status, info);
}

NTSTATUS ZeroOsEvtDeviceAdd(
    _In_    WDFDRIVER       Driver,
    _Inout_ PWDFDEVICE_INIT DeviceInit)
{
    UNREFERENCED_PARAMETER(Driver);

    NTSTATUS status;
    WDF_OBJECT_ATTRIBUTES devAttrs;
    WDFDEVICE device;
    WDF_IO_QUEUE_CONFIG qCfg;
    DECLARE_CONST_UNICODE_STRING(symLink, ZEROOS_G560_SYMLINK_NAME);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&devAttrs, ZEROOS_DEV_CTX);
    status = WdfDeviceCreate(&DeviceInit, &devAttrs, &device);
    if (!NT_SUCCESS(status)) return status;

    PZEROOS_DEV_CTX ctx = ZeroOsGetDevCtx(device);
    RtlZeroMemory(&ctx->status, sizeof(ctx->status));
    ZeroOsRefreshSelftest(ctx);

    status = WdfDeviceCreateSymbolicLink(device, &symLink);
    if (!NT_SUCCESS(status)) return status;

    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&qCfg, WdfIoQueueDispatchSequential);
    qCfg.EvtIoDeviceControl = ZeroOsEvtIoDeviceControl;

    status = WdfIoQueueCreate(device, &qCfg, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
    return status;
}

NTSTATUS DriverEntry(
    _In_ PDRIVER_OBJECT  DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG cfg;
    WDF_DRIVER_CONFIG_INIT(&cfg, ZeroOsEvtDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &cfg, WDF_NO_HANDLE);
}
