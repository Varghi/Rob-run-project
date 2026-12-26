/*
 * robrun_km.c - manually mapped helper driver for robrun v2.
 *
 * No injections, no module loads, no hooks. The game process only sees
 * a thread's context changed while suspended, plus a small RW allocation.
 * The device object is deleted (name removed) as soon as the client arms it;
 * the already-open handle remains valid for IOCTLs.
 */

#include <ntddk.h>
#include "../common/rb_abi.h"

#ifndef CONTEXT_FULL
#define CONTEXT_FULL (CONTEXT_AMD64 | CONTEXT_CONTROL | CONTEXT_INTEGER | CONTEXT_FLOATING_POINT)
#endif

/* Explicit prototypes so this builds against minimal WDK header sets. */
NTKERNELAPI NTSTATUS NTAPI IoCreateDriver(
    PUNICODE_STRING DriverName,
    PDRIVER_INITIALIZE InitializationFunction);

NTKERNELAPI NTSTATUS NTAPI PsGetContextThread(
    PETHREAD Thread,
    PCONTEXT ThreadContext,
    KPROCESSOR_MODE PreviousMode);

NTKERNELAPI NTSTATUS NTAPI PsSetContextThread(
    PETHREAD Thread,
    PCONTEXT ThreadContext,
    KPROCESSOR_MODE PreviousMode);

NTKERNELAPI NTSTATUS NTAPI PsLookupThreadByThreadId(
    HANDLE ThreadId,
    PETHREAD *Thread);

NTKERNELAPI NTSTATUS NTAPI MmCopyVirtualMemory(
    PEPROCESS SourceProcess,
    PVOID SourceAddress,
    PEPROCESS TargetProcess,
    PVOID TargetAddress,
    SIZE_T BufferSize,
    KPROCESSOR_MODE PreviousMode,
    PSIZE_T ReturnSize);

NTSYSAPI NTSTATUS NTAPI ZwOpenThread(
    PHANDLE ThreadHandle,
    ACCESS_MASK DesiredAccess,
    POBJECT_ATTRIBUTES ObjectAttributes,
    PCLIENT_ID ClientId);

NTSYSAPI NTSTATUS NTAPI ZwSuspendThread(
    HANDLE ThreadHandle,
    PULONG PreviousSuspendCount);

NTSYSAPI NTSTATUS NTAPI ZwResumeThread(
    HANDLE ThreadHandle,
    PULONG PreviousSuspendCount);

NTSYSAPI NTSTATUS NTAPI ZwAllocateVirtualMemory(
    HANDLE ProcessHandle,
    PVOID *BaseAddress,
    ULONG_PTR ZeroBits,
    PSIZE_T RegionSize,
    ULONG AllocationType,
    ULONG Protect);

NTSYSAPI NTSTATUS NTAPI ZwFreeVirtualMemory(
    HANDLE ProcessHandle,
    PVOID *BaseAddress,
    PSIZE_T RegionSize,
    ULONG FreeType);

typedef PVOID (NTAPI *PFN_GET_PEB)(PEPROCESS Process);

static PDEVICE_OBJECT g_dev = NULL;
static PFN_GET_PEB g_get_peb = NULL;

/* "\Device\Rbk0" + NUL, XOR 0xA5. */
static const UCHAR kDevNameBytes[13] = {
    0xF9, 0xE1, 0xC0, 0xD3, 0xCC, 0xC6, 0xC0,
    0xF9, 0xF7, 0xC7, 0xCE, 0x95, 0xA5
};

static NTSTATUS copy_from_proc(PEPROCESS proc, PVOID src, PVOID dst, SIZE_T len)
{
    SIZE_T done = 0;
    NTSTATUS st = MmCopyVirtualMemory(proc, src, PsGetCurrentProcess(), dst,
                                      len, KernelMode, &done);
    if (NT_SUCCESS(st) && done != len) return STATUS_PARTIAL_COPY;
    return st;
}

static NTSTATUS copy_to_proc(PEPROCESS proc, PVOID dst, PVOID src, SIZE_T len)
{
    SIZE_T done = 0;
    NTSTATUS st = MmCopyVirtualMemory(PsGetCurrentProcess(), src, proc, dst,
                                      len, KernelMode, &done);
    if (NT_SUCCESS(st) && done != len) return STATUS_PARTIAL_COPY;
    return st;
}

static NTSTATUS rb_ping(PVOID sys, ULONG out_len, PULONG info)
{
    if (out_len < sizeof(rb_u64)) return STATUS_BUFFER_TOO_SMALL;
    *(rb_u64 *)sys = (rb_u64)RB_MAGIC;
    *info = (ULONG)sizeof(rb_u64);
    return STATUS_SUCCESS;
}

static NTSTATUS rb_arm(PULONG info)
{
    PDEVICE_OBJECT dev = g_dev;
    g_dev = NULL;
    if (dev != NULL) IoDeleteDevice(dev);
    *info = 0;
    return STATUS_SUCCESS;
}

static NTSTATUS rb_peb(PVOID sys, ULONG in_len, ULONG out_len, PULONG info)
{
    ULONG pid;
    PEPROCESS proc = NULL;
    PVOID peb = NULL;
    NTSTATUS st;
    UNICODE_STRING fn;

    if (in_len < sizeof(rb_u32) || out_len < sizeof(rb_u64)) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    pid = *(ULONG *)sys;
    st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &proc);
    if (!NT_SUCCESS(st)) return st;

    if (g_get_peb == NULL) {
        RtlInitUnicodeString(&fn, L"PsGetProcessPeb");
        g_get_peb = (PFN_GET_PEB)MmGetSystemRoutineAddress(&fn);
    }

    if (g_get_peb == NULL) {
        ObDereferenceObject(proc);
        return STATUS_PROCEDURE_NOT_FOUND;
    }

    peb = g_get_peb(proc);
    ObDereferenceObject(proc);

    *(rb_u64 *)sys = (rb_u64)(ULONG_PTR)peb;
    *info = (ULONG)sizeof(rb_u64);
    return STATUS_SUCCESS;
}

static NTSTATUS rb_read(PVOID sys, ULONG in_len, ULONG out_len, PULONG info)
{
    RB_RW req;
    PEPROCESS proc = NULL;
    SIZE_T done = 0;
    NTSTATUS st;

    if (in_len < sizeof(RB_RW)) return STATUS_BUFFER_TOO_SMALL;

    req = *(RB_RW *)sys;
    if (req.size == 0 || req.size > RB_MAX_XFER) return STATUS_INVALID_PARAMETER;
    if (req.size > out_len) return STATUS_BUFFER_TOO_SMALL;

    st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)req.pid, &proc);
    if (!NT_SUCCESS(st)) return st;

    st = MmCopyVirtualMemory(proc, (PVOID)(ULONG_PTR)req.addr,
                             PsGetCurrentProcess(), sys, (SIZE_T)req.size,
                             KernelMode, &done);
    ObDereferenceObject(proc);

    if (!NT_SUCCESS(st)) return st;
    *info = (ULONG)done;
    if (done != (SIZE_T)req.size) return STATUS_PARTIAL_COPY;
    return STATUS_SUCCESS;
}

static NTSTATUS rb_write(PVOID sys, ULONG in_len, PULONG info)
{
    RB_RW req;
    PEPROCESS proc = NULL;
    SIZE_T done = 0;
    NTSTATUS st;

    if (in_len < sizeof(RB_RW)) return STATUS_BUFFER_TOO_SMALL;

    req = *(RB_RW *)sys;
    if (req.size == 0 || req.size > RB_MAX_XFER) return STATUS_INVALID_PARAMETER;
    if ((SIZE_T)in_len < sizeof(RB_RW) + (SIZE_T)req.size) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)req.pid, &proc);
    if (!NT_SUCCESS(st)) return st;

    st = MmCopyVirtualMemory(PsGetCurrentProcess(),
                             (PUCHAR)sys + sizeof(RB_RW),
                             proc, (PVOID)(ULONG_PTR)req.addr,
                             (SIZE_T)req.size, KernelMode, &done);
    ObDereferenceObject(proc);

    if (!NT_SUCCESS(st)) return st;
    *info = 0;
    if (done != (SIZE_T)req.size) return STATUS_PARTIAL_COPY;
    return STATUS_SUCCESS;
}

static NTSTATUS rb_alloc(PVOID sys, ULONG in_len, ULONG out_len, PULONG info)
{
    RB_ALLOC_REQ req;
    RB_ALLOC_REQ out;
    PEPROCESS proc = NULL;
    KAPC_STATE apc;
    PVOID base = NULL;
    SIZE_T region;
    NTSTATUS st;

    if (in_len < sizeof(RB_ALLOC_REQ) || out_len < sizeof(RB_ALLOC_REQ)) {
        return STATUS_BUFFER_TOO_SMALL;
    }

    req = *(RB_ALLOC_REQ *)sys;
    if (req.size == 0 || req.size > RB_MAX_ALLOC) return STATUS_INVALID_PARAMETER;

    st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)req.pid, &proc);
    if (!NT_SUCCESS(st)) return st;

    region = (SIZE_T)req.size;
    KeStackAttachProcess(proc, &apc);
    st = ZwAllocateVirtualMemory((HANDLE)(LONG_PTR)-1, &base, 0, &region,
                                 MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    KeUnstackDetachProcess(&apc);
    ObDereferenceObject(proc);

    if (!NT_SUCCESS(st) || base == NULL) {
        return NT_SUCCESS(st) ? STATUS_INSUFFICIENT_RESOURCES : st;
    }

    RtlZeroMemory(&out, sizeof(out));
    out.base = (rb_u64)(ULONG_PTR)base;
    *(RB_ALLOC_REQ *)sys = out;
    *info = (ULONG)sizeof(RB_ALLOC_REQ);
    return STATUS_SUCCESS;
}

static NTSTATUS rb_free(PVOID sys, ULONG in_len, PULONG info)
{
    RB_ALLOC_REQ req;
    PEPROCESS proc = NULL;
    KAPC_STATE apc;
    PVOID base;
    SIZE_T region = 0;
    NTSTATUS st;

    if (in_len < sizeof(RB_ALLOC_REQ)) return STATUS_BUFFER_TOO_SMALL;

    req = *(RB_ALLOC_REQ *)sys;
    if (req.base == 0) return STATUS_INVALID_PARAMETER;

    st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)req.pid, &proc);
    if (!NT_SUCCESS(st)) return st;

    base = (PVOID)(ULONG_PTR)req.base;
    KeStackAttachProcess(proc, &apc);
    st = ZwFreeVirtualMemory((HANDLE)(LONG_PTR)-1, &base, &region, MEM_RELEASE);
    KeUnstackDetachProcess(&apc);
    ObDereferenceObject(proc);

    *info = 0;
    return st;
}

static NTSTATUS rb_hijack(PVOID sys, ULONG in_len, PULONG info)
{
    RB_HIJACK_REQ req;
    PEPROCESS proc = NULL;
    PETHREAD thread = NULL;
    OBJECT_ATTRIBUTES oa;
    CLIENT_ID cid;
    HANDLE h_thread = NULL;
    ULONG prev_suspend = 0;
    CONTEXT ctx;
    NTSTATUS st;

    if (in_len < sizeof(RB_HIJACK_REQ)) return STATUS_BUFFER_TOO_SMALL;

    req = *(RB_HIJACK_REQ *)sys;
    if ((req.mode != 0 && req.mode != 1) || req.ctx_addr == 0) {
        return STATUS_INVALID_PARAMETER;
    }

    st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)req.pid, &proc);
    if (!NT_SUCCESS(st)) return st;

    st = PsLookupThreadByThreadId((HANDLE)(ULONG_PTR)req.tid, &thread);
    if (!NT_SUCCESS(st)) {
        ObDereferenceObject(proc);
        return st;
    }

    InitializeObjectAttributes(&oa, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    cid.UniqueProcess = (HANDLE)(ULONG_PTR)req.pid;
    cid.UniqueThread = (HANDLE)(ULONG_PTR)req.tid;

    st = ZwOpenThread(&h_thread, THREAD_SUSPEND_RESUME, &oa, &cid);
    if (!NT_SUCCESS(st)) {
        ObDereferenceObject(thread);
        ObDereferenceObject(proc);
        return st;
    }

    st = ZwSuspendThread(h_thread, &prev_suspend);
    if (NT_SUCCESS(st)) {
        RtlZeroMemory(&ctx, sizeof(ctx));

        if (req.mode == 1) {
            ctx.ContextFlags = CONTEXT_FULL;
            st = PsGetContextThread(thread, &ctx, KernelMode);
            if (NT_SUCCESS(st)) {
                st = copy_to_proc(proc, (PVOID)(ULONG_PTR)req.ctx_addr,
                                  &ctx, sizeof(ctx));
            }
        } else {
            st = copy_from_proc(proc, (PVOID)(ULONG_PTR)req.ctx_addr,
                                &ctx, sizeof(ctx));
            if (NT_SUCCESS(st)) {
                ctx.ContextFlags = CONTEXT_FULL;
                st = PsSetContextThread(thread, &ctx, KernelMode);
            }
        }

        /* Undo exactly the suspend we added; previous state is preserved. */
        ZwResumeThread(h_thread, NULL);
    }

    ZwClose(h_thread);
    ObDereferenceObject(thread);
    ObDereferenceObject(proc);

    *info = 0;
    return st;
}

static NTSTATUS NTAPI rb_pass(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI rb_ioctl(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    PIO_STACK_LOCATION sp;
    ULONG code;
    ULONG in_len;
    ULONG out_len;
    PVOID sys;
    ULONG info = 0;
    NTSTATUS st = STATUS_INVALID_DEVICE_REQUEST;

    UNREFERENCED_PARAMETER(DeviceObject);

    sp = IoGetCurrentIrpStackLocation(Irp);
    code = sp->Parameters.DeviceIoControl.IoControlCode;
    in_len = sp->Parameters.DeviceIoControl.InputBufferLength;
    out_len = sp->Parameters.DeviceIoControl.OutputBufferLength;
    sys = Irp->AssociatedIrp.SystemBuffer;

    if (sys == NULL && (in_len != 0 || out_len != 0)) {
        st = STATUS_INVALID_PARAMETER;
        goto done;
    }

    switch (code) {
    case RB_IOCTL_PING:
        st = rb_ping(sys, out_len, &info);
        break;
    case RB_IOCTL_ARM:
        st = rb_arm(&info);
        break;
    case RB_IOCTL_PEB:
        st = rb_peb(sys, in_len, out_len, &info);
        break;
    case RB_IOCTL_READ:
        st = rb_read(sys, in_len, out_len, &info);
        break;
    case RB_IOCTL_WRITE:
        st = rb_write(sys, in_len, &info);
        break;
    case RB_IOCTL_ALLOC:
        st = rb_alloc(sys, in_len, out_len, &info);
        break;
    case RB_IOCTL_FREE:
        st = rb_free(sys, in_len, &info);
        break;
    case RB_IOCTL_HIJACK:
        st = rb_hijack(sys, in_len, &info);
        break;
    default:
        st = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }

done:
    Irp->IoStatus.Status = st;
    Irp->IoStatus.Information = info;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return st;
}

static VOID rb_unload(PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
    if (g_dev != NULL) {
        IoDeleteDevice(g_dev);
        g_dev = NULL;
    }
}

static NTSTATUS NTAPI rb_init(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    WCHAR name[16];
    ULONG i;
    ULONG j;
    UNICODE_STRING dev_name;
    PDEVICE_OBJECT dev = NULL;
    NTSTATUS st;

    UNREFERENCED_PARAMETER(RegistryPath);

    for (i = 0; i < sizeof(kDevNameBytes); ++i) {
        name[i] = (WCHAR)(kDevNameBytes[i] ^ 0xA5);
    }

    dev_name.Buffer = name;
    dev_name.Length = (USHORT)((sizeof(kDevNameBytes) - 1) * sizeof(WCHAR));
    dev_name.MaximumLength = (USHORT)(sizeof(kDevNameBytes) * sizeof(WCHAR));

    st = IoCreateDevice(DriverObject, 0, &dev_name, FILE_DEVICE_UNKNOWN,
                        FILE_DEVICE_SECURE_OPEN, FALSE, &dev);
    if (!NT_SUCCESS(st)) return st;

    dev->Flags |= DO_BUFFERED_IO;
    dev->Flags &= ~DO_DEVICE_INITIALIZING;
    g_dev = dev;

    for (j = 0; j <= IRP_MJ_MAXIMUM_FUNCTION; ++j) {
        DriverObject->MajorFunction[j] = rb_pass;
    }
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = rb_ioctl;
    DriverObject->DriverUnload = rb_unload;

    return STATUS_SUCCESS;
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(DriverObject);
    UNREFERENCED_PARAMETER(RegistryPath);
    return IoCreateDriver(NULL, rb_init);
}
