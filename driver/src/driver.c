/*
 * Clean-room Windows Volume Upper Filter Driver (M4 + M5, v0.3.0.0)
 * Features:
 *   - Per-volume L1 RAM cache with Clock eviction (zero alloc on hot path)
 *   - Multi-block aligned read fast path (up to 128 blocks / 512 KiB per IRP)
 *   - Range-based TRIM invalidation (DEVICE_MANAGE_DATA_SET_ATTRIBUTES)
 *   - Modes: ReadOnly, ReadWrite (Write-Through), Defer-Write (M5 Write-Back)
 *   - M4 persistent clean-only L2 cache (PCL2CACH, IEEE CRC32, clean shutdown)
 *   - M5 background flusher thread + FLUSH / SHUTDOWN / POWER / REMOVE barriers
 *   - Global volume list with per-volume IOCTL stats, config, pause/resume, L2 attach/detach
 */

#include <ntddk.h>
#include <ntdddisk.h>
#include <ntddstor.h>
#include "../include/pc_ioctl.h"
#include "l1_cache.h"
#include "l2_store.h"
#include "defer_write.h"

#define PC_DEFAULT_BLOCK_SIZE      4096u
#define PC_DEFAULT_CAPACITY_BLOCKS 8192u /* 32 MiB L1 RAM pool per filtered volume */
#define PC_MAX_CACHED_IRP_BLOCKS   256u  /* 1 MiB max multi-block IRP fast path */
#define PC_MIN_AUTO_CACHE_BYTES    (1024ULL * 1024ULL * 1024ULL) /* 1 GiB: skip System Reserved / Recovery */
#define PC_REG_PARAMS_PATH         L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\primocache_filter\\Parameters"

typedef struct _PC_DEVICE_EXT {
    BOOLEAN is_control_device;
    PDEVICE_OBJECT self_dev;
    PDEVICE_OBJECT lower_dev;
    PDEVICE_OBJECT pdo;
    LIST_ENTRY list_entry;
    BOOLEAN in_volume_list;
    BOOLEAN shutdown_registered;
    pc_u32 volume_id;
    LONG enabled;
    LONG mode; /* PC_MODE_READ_ONLY / PC_MODE_READ_WRITE / PC_MODE_DEFER_WRITE */
    PC_DEFER_CONFIG defer_cfg;
    KSPIN_LOCK cache_lock;
    PC_L1_CACHE l1_cache;
    BOOLEAN cache_initialized;
    /* M4 persistent L2 tier */
    PC_L2_STORE l2_store;
    /* M5 background flusher thread */
    PKTHREAD flusher_thread;
    KEVENT flush_event;
    LONG flusher_stop;
    LONG flush_force;
    /* v0.4.0.0: streaming read-ahead & LBA exclude blacklist */
    LONG readahead_blocks;
    ULONGLONG last_read_end;
    ULONG seq_read_streak;
    pc_u32 exclude_count;
    PC_EXCLUDE_RANGE exclude_ranges[PC_MAX_EXCLUDES];
    /* v0.7.0.0: cached DOS drive letter ('C', 'D', ...) or 0 */
    pc_u32 drive_letter;
    BOOLEAN l2_autoload_attempted;
    /* v0.8.0.0: Defer-Write averaging flush & L1 write quota */
    LONG flush_mode;      /* PC_FLUSH_NATIVE / PC_FLUSH_AVERAGING */
    LONG write_quota_pct; /* 10..100 (default 30) */
} PC_DEVICE_EXT, *PPC_DEVICE_EXT;

static PDEVICE_OBJECT g_ctl_device = NULL;
static LIST_ENTRY g_volume_list;
static KSPIN_LOCK g_volume_list_lock;
static LONG g_next_volume_id = 0;
static BOOLEAN g_dirty_boot_detected = FALSE;
static BOOLEAN g_fail_safe_triggered = FALSE;

static NTSTATUS PcRegOpenSubkey(PCWSTR subkey_name, BOOLEAN create, PHANDLE out_key) {
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || out_key == NULL) {
        return STATUS_INVALID_DEVICE_STATE;
    }

    WCHAR path_buf[260];
    UNICODE_STRING key_path;
    OBJECT_ATTRIBUTES oa;
    HANDLE params_key = NULL;
    NTSTATUS st;

    *out_key = NULL;
    RtlInitUnicodeString(&key_path, PC_REG_PARAMS_PATH);
    InitializeObjectAttributes(&oa, &key_path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    st = create
        ? ZwCreateKey(&params_key, KEY_ALL_ACCESS, &oa, 0, NULL, REG_OPTION_NON_VOLATILE, NULL)
        : ZwOpenKey(&params_key, KEY_READ, &oa);
    if (!NT_SUCCESS(st)) {
        return st;
    }

    if (subkey_name == NULL || subkey_name[0] == L'\0') {
        *out_key = params_key;
        return STATUS_SUCCESS;
    }

    RtlInitUnicodeString(&key_path, subkey_name);
    (void)path_buf;
    InitializeObjectAttributes(&oa, &key_path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, params_key, NULL);
    st = create
        ? ZwCreateKey(out_key, KEY_ALL_ACCESS, &oa, 0, NULL, REG_OPTION_NON_VOLATILE, NULL)
        : ZwOpenKey(out_key, KEY_READ, &oa);
    ZwClose(params_key);
    return st;
}

static NTSTATUS PcRegWriteDword(HANDLE key, PCWSTR name, pc_u32 value) {
    UNICODE_STRING val_name;
    ULONG data = (ULONG)value;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || key == NULL) {
        return STATUS_INVALID_DEVICE_STATE;
    }
    RtlInitUnicodeString(&val_name, name);
    return ZwSetValueKey(key, &val_name, 0, REG_DWORD, &data, sizeof(data));
}

static BOOLEAN PcRegReadDword(HANDLE key, PCWSTR name, pc_u32 *out_value) {
    UCHAR buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)buf;
    UNICODE_STRING val_name;
    ULONG result_len = 0;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL || key == NULL || out_value == NULL) {
        return FALSE;
    }
    RtlInitUnicodeString(&val_name, name);
    NTSTATUS st = ZwQueryValueKey(key, &val_name, KeyValuePartialInformation, buf, sizeof(buf), &result_len);
    if (NT_SUCCESS(st) && info->Type == REG_DWORD && info->DataLength == sizeof(ULONG)) {
        RtlCopyMemory(out_value, info->Data, sizeof(ULONG));
        return TRUE;
    }
    return FALSE;
}

static VOID PcFormatVolSubkeyName(pc_u32 volume_id, WCHAR out_buf[32]) {
    static const WCHAR prefix[] = L"Vol_";
    WCHAR digits[16];
    ULONG dcount = 0;
    pc_u32 v = volume_id;
    ULONG pos = 0;

    while (prefix[pos] != L'\0') {
        out_buf[pos] = prefix[pos];
        pos++;
    }
    if (v == 0) {
        digits[dcount++] = L'0';
    } else {
        while (v > 0 && dcount < 15) {
            digits[dcount++] = (WCHAR)(L'0' + (v % 10u));
            v /= 10u;
        }
    }
    while (dcount > 0) {
        out_buf[pos++] = digits[--dcount];
    }
    out_buf[pos] = L'\0';
}

static VOID PcSaveVolumeConfig(
    pc_u32 volume_id,
    pc_u32 block_size,
    pc_u32 l1_size_mb,
    pc_u32 mode,
    pc_u32 defer_latency_ms,
    pc_u32 flush_mode,
    pc_u32 write_quota_pct
) {
    WCHAR sub[32];
    HANDLE key = NULL;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return;
    }
    PcFormatVolSubkeyName(volume_id, sub);
    if (NT_SUCCESS(PcRegOpenSubkey(sub, TRUE, &key))) {
        (void)PcRegWriteDword(key, L"BlockSize", block_size);
        (void)PcRegWriteDword(key, L"L1SizeMB", l1_size_mb);
        (void)PcRegWriteDword(key, L"Mode", mode);
        (void)PcRegWriteDword(key, L"DeferLatencyMs", defer_latency_ms);
        (void)PcRegWriteDword(key, L"FlushMode", flush_mode);
        (void)PcRegWriteDword(key, L"WriteQuotaPct", write_quota_pct);
        (void)PcRegWriteDword(key, L"Released", 0u);
        ZwClose(key);
    }
}

static VOID PcSaveVolumeReleased(pc_u32 volume_id, pc_u32 released) {
    WCHAR sub[32];
    HANDLE key = NULL;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return;
    }
    PcFormatVolSubkeyName(volume_id, sub);
    if (NT_SUCCESS(PcRegOpenSubkey(sub, TRUE, &key))) {
        (void)PcRegWriteDword(key, L"Released", released);
        ZwClose(key);
    }
}

static VOID PcSaveVolumeReadAhead(pc_u32 volume_id, pc_u32 blocks) {
    WCHAR sub[32];
    HANDLE key = NULL;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return;
    }
    PcFormatVolSubkeyName(volume_id, sub);
    if (NT_SUCCESS(PcRegOpenSubkey(sub, TRUE, &key))) {
        (void)PcRegWriteDword(key, L"ReadAheadBlocks", blocks);
        ZwClose(key);
    }
}

static BOOLEAN PcLoadVolumeConfig(
    pc_u32 volume_id,
    pc_u32 *out_bs,
    pc_u32 *out_cap_blocks,
    pc_u32 *out_mode,
    pc_u32 *out_defer_ms,
    pc_u32 *out_ra_blocks,
    pc_u32 *out_flush_mode,
    pc_u32 *out_write_quota_pct,
    BOOLEAN *out_released
) {
    WCHAR sub[32];
    HANDLE key = NULL;
    pc_u32 bs = PC_DEFAULT_BLOCK_SIZE;
    pc_u32 mb = (PC_DEFAULT_CAPACITY_BLOCKS * PC_DEFAULT_BLOCK_SIZE) / (1024u * 1024u);
    pc_u32 mode = PC_MODE_READ_ONLY;
    pc_u32 defer_ms = PC_DEFER_DEFAULT_LATENCY_MS;
    pc_u32 ra = 0u;
    pc_u32 flush_mode = PC_FLUSH_NATIVE;
    pc_u32 write_quota = 30u;
    pc_u32 released = 0u;
    BOOLEAN loaded = FALSE;

    if (out_released != NULL) {
        *out_released = FALSE;
    }
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return FALSE;
    }
    PcFormatVolSubkeyName(volume_id, sub);
    if (NT_SUCCESS(PcRegOpenSubkey(sub, FALSE, &key))) {
        loaded = TRUE;
        (void)PcRegReadDword(key, L"BlockSize", &bs);
        (void)PcRegReadDword(key, L"L1SizeMB", &mb);
        (void)PcRegReadDword(key, L"Mode", &mode);
        (void)PcRegReadDword(key, L"DeferLatencyMs", &defer_ms);
        (void)PcRegReadDword(key, L"ReadAheadBlocks", &ra);
        (void)PcRegReadDword(key, L"FlushMode", &flush_mode);
        (void)PcRegReadDword(key, L"WriteQuotaPct", &write_quota);
        (void)PcRegReadDword(key, L"Released", &released);
        ZwClose(key);
    }
    if (out_released != NULL) {
        *out_released = (released != 0u);
    }

    if (bs < 4096u || bs > 524288u || (bs & (bs - 1u)) != 0) {
        bs = PC_DEFAULT_BLOCK_SIZE;
    }
    if (mb < 4u || mb > 4096u) {
        mb = (PC_DEFAULT_CAPACITY_BLOCKS * PC_DEFAULT_BLOCK_SIZE) / (1024u * 1024u);
    }
    if (mode > PC_MODE_DEFER_WRITE) {
        mode = PC_MODE_READ_ONLY;
    }
    if (flush_mode != PC_FLUSH_AVERAGING) {
        flush_mode = PC_FLUSH_NATIVE;
    }
    if (write_quota < 10u || write_quota > 100u) {
        write_quota = 30u;
    }
    /* Fail-safe: roll back Defer-Write to safe Write-Through after unclean shutdown. */
    if (g_dirty_boot_detected && mode == PC_MODE_DEFER_WRITE) {
        mode = PC_MODE_READ_WRITE;
        g_fail_safe_triggered = TRUE;
        PcSaveVolumeConfig(volume_id, bs, mb, mode, defer_ms, flush_mode, write_quota);
    }
    if (ra > 16u) {
        ra = 16u;
    }

    pc_u64 cap64 = ((pc_u64)mb * 1024ULL * 1024ULL) / (pc_u64)bs;
    if (cap64 == 0 || cap64 > 0x100000ULL) {
        bs = PC_DEFAULT_BLOCK_SIZE;
        cap64 = PC_DEFAULT_CAPACITY_BLOCKS;
    }

    *out_bs = bs;
    *out_cap_blocks = (pc_u32)cap64;
    *out_mode = mode;
    *out_defer_ms = defer_ms;
    *out_ra_blocks = ra;
    if (out_flush_mode != NULL) {
        *out_flush_mode = flush_mode;
    }
    if (out_write_quota_pct != NULL) {
        *out_write_quota_pct = write_quota;
    }
    return loaded;
}

static VOID PcSetDirtyBootFlag(pc_u32 dirty_val) {
    HANDLE key = NULL;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return;
    }
    if (NT_SUCCESS(PcRegOpenSubkey(NULL, TRUE, &key))) {
        (void)PcRegWriteDword(key, L"DirtyBoot", dirty_val);
        ZwClose(key);
    }
}

static BOOLEAN PcCheckAndArmDirtyBoot(VOID) {
    HANDLE key = NULL;
    pc_u32 prev_dirty = 0u;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return FALSE;
    }
    if (NT_SUCCESS(PcRegOpenSubkey(NULL, TRUE, &key))) {
        (void)PcRegReadDword(key, L"DirtyBoot", &prev_dirty);
        (void)PcRegWriteDword(key, L"DirtyBoot", 1u);
        ZwClose(key);
    }
    return prev_dirty != 0u;
}

static VOID PcSaveVolumeL2(pc_u32 volume_id, PCWSTR nt_path, pc_u32 capacity_mb) {
    WCHAR sub[32];
    HANDLE key = NULL;
    UNICODE_STRING val_name;
    ULONG byte_len = 0;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return;
    }
    PcFormatVolSubkeyName(volume_id, sub);
    if (NT_SUCCESS(PcRegOpenSubkey(sub, TRUE, &key))) {
        if (nt_path != NULL && nt_path[0] != L'\0' && capacity_mb >= 4u) {
            while (nt_path[byte_len] != L'\0' && byte_len < (PC_MAX_L2_PATH - 1)) {
                byte_len++;
            }
            RtlInitUnicodeString(&val_name, L"L2Path");
            (void)ZwSetValueKey(key, &val_name, 0, REG_SZ, (PVOID)nt_path, (byte_len + 1) * sizeof(WCHAR));
            (void)PcRegWriteDword(key, L"L2CapacityMB", capacity_mb);
        } else {
            RtlInitUnicodeString(&val_name, L"L2Path");
            (void)ZwDeleteValueKey(key, &val_name);
            (void)PcRegWriteDword(key, L"L2CapacityMB", 0u);
        }
        ZwClose(key);
    }
}

static BOOLEAN PcLoadVolumeL2(pc_u32 volume_id, WCHAR out_path[PC_MAX_L2_PATH], pc_u32 *out_cap_mb) {
    WCHAR sub[32];
    HANDLE key = NULL;
    UCHAR buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + (PC_MAX_L2_PATH * sizeof(WCHAR))];
    PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)buf;
    UNICODE_STRING val_name;
    ULONG result_len = 0;
    pc_u32 cap_mb = 0u;
    BOOLEAN ok = FALSE;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL || out_path == NULL || out_cap_mb == NULL) {
        return FALSE;
    }
    out_path[0] = L'\0';
    *out_cap_mb = 0u;
    PcFormatVolSubkeyName(volume_id, sub);
    if (!NT_SUCCESS(PcRegOpenSubkey(sub, FALSE, &key))) {
        return FALSE;
    }
    if (PcRegReadDword(key, L"L2CapacityMB", &cap_mb) && cap_mb >= 4u && cap_mb <= 16384u) {
        RtlInitUnicodeString(&val_name, L"L2Path");
        if (NT_SUCCESS(ZwQueryValueKey(key, &val_name, KeyValuePartialInformation, buf, sizeof(buf), &result_len)) &&
            info->Type == REG_SZ && info->DataLength >= sizeof(WCHAR)) {
            ULONG chars = info->DataLength / sizeof(WCHAR);
            if (chars >= PC_MAX_L2_PATH) {
                chars = PC_MAX_L2_PATH - 1;
            }
            RtlCopyMemory(out_path, info->Data, chars * sizeof(WCHAR));
            out_path[chars] = L'\0';
            if (out_path[0] != L'\0') {
                *out_cap_mb = cap_mb;
                ok = TRUE;
            }
        }
    }
    ZwClose(key);
    return ok;
}

static pc_u32 PcQueryDriveLetter(PPC_DEVICE_EXT ext) {
    UNICODE_STRING dos_name;
    pc_u32 letter = 0u;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL || ext == NULL || ext->pdo == NULL) {
        return 0u;
    }
    RtlZeroMemory(&dos_name, sizeof(dos_name));
    if (NT_SUCCESS(IoVolumeDeviceToDosName(ext->pdo, &dos_name))) {
        if (dos_name.Buffer != NULL && dos_name.Length >= 2 * sizeof(WCHAR) && dos_name.Buffer[1] == L':') {
            WCHAR ch = dos_name.Buffer[0];
            if (ch >= L'a' && ch <= L'z') {
                ch = (WCHAR)(ch - L'a' + L'A');
            }
            if (ch >= L'A' && ch <= L'Z') {
                letter = (pc_u32)ch;
            }
        }
        if (dos_name.Buffer != NULL) {
            ExFreePool(dos_name.Buffer);
        }
    }
    return letter;
}

static VOID PcTryAutoAttachL2(PPC_DEVICE_EXT ext) {
    WCHAR l2_path[PC_MAX_L2_PATH];
    pc_u32 l2_mb = 0u;
    UNICODE_STRING nt_path;
    ULONG bs;
    pc_u64 cap_blocks_64;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL || ext == NULL || !ext->cache_initialized || ext->l2_store.attached) {
        return;
    }
    if (!PcLoadVolumeL2(ext->volume_id, l2_path, &l2_mb)) {
        return;
    }
    bs = ext->l1_cache.block_size;
    if (bs == 0u) {
        return;
    }
    cap_blocks_64 = ((pc_u64)l2_mb * 1024ULL * 1024ULL) / (pc_u64)bs;
    if (cap_blocks_64 == 0u || cap_blocks_64 > 0x400000ULL) {
        return;
    }
    RtlInitUnicodeString(&nt_path, l2_path);
    if (NT_SUCCESS(pc_l2_store_open(&ext->l2_store, &nt_path, bs, (pc_u32)cap_blocks_64))) {
        ext->l2_autoload_attempted = TRUE;
    }
}

DRIVER_INITIALIZE DriverEntry;
DRIVER_ADD_DEVICE PcAddDevice;
DRIVER_UNLOAD PcUnload;
_Dispatch_type_(IRP_MJ_CREATE)
_Dispatch_type_(IRP_MJ_CLOSE)
DRIVER_DISPATCH PcDispatchCreateClose;
_Dispatch_type_(IRP_MJ_READ)
DRIVER_DISPATCH PcDispatchRead;
_Dispatch_type_(IRP_MJ_WRITE)
DRIVER_DISPATCH PcDispatchWrite;
_Dispatch_type_(IRP_MJ_FLUSH_BUFFERS)
DRIVER_DISPATCH PcDispatchFlushBuffers;
_Dispatch_type_(IRP_MJ_SHUTDOWN)
DRIVER_DISPATCH PcDispatchShutdown;
_Dispatch_type_(IRP_MJ_DEVICE_CONTROL)
DRIVER_DISPATCH PcDispatchDeviceControl;
_Dispatch_type_(IRP_MJ_PNP)
DRIVER_DISPATCH PcDispatchPnp;
_Dispatch_type_(IRP_MJ_POWER)
DRIVER_DISPATCH PcDispatchPower;
DRIVER_DISPATCH PcDispatchPassThrough;

typedef struct _PC_READ_CTX {
    PPC_DEVICE_EXT ext;
    ULONGLONG offset;
    ULONG length;
} PC_READ_CTX, *PPC_READ_CTX;

static pc_u64 PcNowMs(VOID) {
    LARGE_INTEGER ticks;
    ULONG inc;
    KeQueryTickCount(&ticks);
    inc = KeQueryTimeIncrement();
    return ((pc_u64)ticks.QuadPart * (pc_u64)inc) / 10000ULL;
}

static NTSTATUS PcSyncWriteLower(
    PPC_DEVICE_EXT ext,
    pc_u64 offset,
    PVOID data,
    ULONG len
) {
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || ext->lower_dev == NULL) {
        return STATUS_INVALID_DEVICE_STATE;
    }

    KEVENT done;
    IO_STATUS_BLOCK iosb;
    LARGE_INTEGER byte_off;
    PIRP write_irp;

    KeInitializeEvent(&done, NotificationEvent, FALSE);
    byte_off.QuadPart = (LONGLONG)offset;

    write_irp = IoBuildSynchronousFsdRequest(
        IRP_MJ_WRITE,
        ext->lower_dev,
        data,
        len,
        &byte_off,
        &done,
        &iosb
    );
    if (write_irp == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    NTSTATUS st = IoCallDriver(ext->lower_dev, write_irp);
    if (st == STATUS_PENDING) {
        KeWaitForSingleObject(&done, Executive, KernelMode, FALSE, NULL);
        st = iosb.Status;
    }
    return st;
}

static VOID PcDrainDirtyBlocks(PPC_DEVICE_EXT ext, BOOLEAN force_all) {
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || !ext->cache_initialized) {
        return;
    }

    KIRQL old_irql;
    ULONG bs;
    pc_u32 latency_ms;
    pc_u32 max_batch;

    KeAcquireSpinLock(&ext->cache_lock, &old_irql);
    bs = ext->l1_cache.block_size;
    latency_ms = ext->defer_cfg.defer_latency_ms;
    max_batch = force_all ? 0xFFFFFFFFu : ext->defer_cfg.max_flush_batch_blocks;
    if (!pc_l1_has_dirty(&ext->l1_cache)) {
        KeReleaseSpinLock(&ext->cache_lock, old_irql);
        return;
    }
    if (!force_all && InterlockedCompareExchange(&ext->flush_mode, 0, 0) == (LONG)PC_FLUSH_AVERAGING) {
        pc_u32 dirty_now = pc_l1_dirty_count(&ext->l1_cache);
        pc_u32 cap_now = ext->l1_cache.capacity_blocks;
        pc_u32 quota_pct = (pc_u32)InterlockedCompareExchange(&ext->write_quota_pct, 0, 0);
        BOOLEAN urgent = (quota_pct >= 10u && quota_pct < 100u &&
                          dirty_now >= (pc_u32)(((pc_u64)cap_now * (pc_u64)quota_pct) / 100ULL));
        if (!urgent) {
            pc_u32 avg_batch = dirty_now / 4u;
            if (avg_batch < 16u) {
                avg_batch = 16u;
            }
            if (avg_batch > 256u) {
                avg_batch = 256u;
            }
            max_batch = avg_batch;
        }
    }
    KeReleaseSpinLock(&ext->cache_lock, old_irql);

    if (bs == 0) {
        return;
    }

    PVOID bounce = ExAllocatePoolWithTag(NonPagedPoolNx, bs, PC_POOL_TAG);
    if (bounce == NULL) {
        return;
    }

    pc_u32 flushed = 0;
    pc_u32 consecutive_errors = 0;
    while (flushed < max_batch && consecutive_errors < 4u) {
        pc_u64 block_id = 0;
        pc_u32 write_seq = 0;
        int got;

        KeAcquireSpinLock(&ext->cache_lock, &old_irql);
        if (!ext->cache_initialized || ext->l1_cache.block_size != bs) {
            KeReleaseSpinLock(&ext->cache_lock, old_irql);
            break;
        }
        got = pc_l1_claim_due_dirty(
            &ext->l1_cache,
            PcNowMs(),
            latency_ms,
            force_all ? 1 : 0,
            &block_id,
            &write_seq,
            bounce
        );
        KeReleaseSpinLock(&ext->cache_lock, old_irql);

        if (!got) {
            break;
        }

        NTSTATUS st = PcSyncWriteLower(ext, block_id * (pc_u64)bs, bounce, bs);
        int ok = NT_SUCCESS(st) ? 1 : 0;

        KeAcquireSpinLock(&ext->cache_lock, &old_irql);
        if (ext->cache_initialized && ext->l1_cache.block_size == bs) {
            pc_l1_complete_dirty_flush(&ext->l1_cache, block_id, write_seq, ok);
        }
        KeReleaseSpinLock(&ext->cache_lock, old_irql);

        if (ok) {
            flushed++;
            consecutive_errors = 0;
        } else {
            consecutive_errors++;
        }
    }

    ExFreePoolWithTag(bounce, PC_POOL_TAG);
}

static VOID PcFlusherThreadRoutine(PVOID context) {
    PPC_DEVICE_EXT ext = (PPC_DEVICE_EXT)context;
    LARGE_INTEGER timeout;

    while (InterlockedCompareExchange(&ext->flusher_stop, 0, 0) == 0) {
        LONGLONG wait_ms = 100LL;
        if (InterlockedCompareExchange(&ext->flush_mode, 0, 0) == (LONG)PC_FLUSH_AVERAGING) {
            LONGLONG avg_ms = (LONGLONG)ext->defer_cfg.defer_latency_ms / 4LL;
            wait_ms = (avg_ms < 100LL) ? 100LL : avg_ms;
        }
        timeout.QuadPart = -wait_ms * 10000LL;
        KeWaitForSingleObject(&ext->flush_event, Executive, KernelMode, FALSE, &timeout);
        BOOLEAN force = (InterlockedExchange(&ext->flush_force, 0) != 0);
        if (InterlockedCompareExchange(&ext->flusher_stop, 0, 0) != 0) {
            break;
        }
        PcDrainDirtyBlocks(ext, force);
    }

    /* Final drain on exit. */
    PcDrainDirtyBlocks(ext, TRUE);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static NTSTATUS PcEnsureFlusherStarted(PPC_DEVICE_EXT ext) {
    if (ext->flusher_thread != NULL) {
        return STATUS_SUCCESS;
    }
    HANDLE thread_handle = NULL;
    InterlockedExchange(&ext->flusher_stop, 0);
    NTSTATUS st = PsCreateSystemThread(
        &thread_handle,
        THREAD_ALL_ACCESS,
        NULL,
        NULL,
        NULL,
        PcFlusherThreadRoutine,
        ext
    );
    if (!NT_SUCCESS(st)) {
        return st;
    }
    st = ObReferenceObjectByHandle(
        thread_handle,
        THREAD_ALL_ACCESS,
        *PsThreadType,
        KernelMode,
        (PVOID *)&ext->flusher_thread,
        NULL
    );
    ZwClose(thread_handle);
    if (!NT_SUCCESS(st)) {
        ext->flusher_thread = NULL;
        return st;
    }
    return STATUS_SUCCESS;
}

static VOID PcStopFlusher(PPC_DEVICE_EXT ext) {
    if (ext->flusher_thread == NULL) {
        return;
    }
    InterlockedExchange(&ext->flusher_stop, 1);
    KeSetEvent(&ext->flush_event, IO_NO_INCREMENT, FALSE);
    KeWaitForSingleObject(ext->flusher_thread, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(ext->flusher_thread);
    ext->flusher_thread = NULL;
}

static NTSTATUS PcReadCompletion(
    PDEVICE_OBJECT dev_obj,
    PIRP irp,
    PVOID context
) {
    PPC_READ_CTX ctx = (PPC_READ_CTX)context;
    UNREFERENCED_PARAMETER(dev_obj);

    if (ctx != NULL) {
        ULONG bs = ctx->ext->l1_cache.block_size;
        if (NT_SUCCESS(irp->IoStatus.Status) &&
            InterlockedCompareExchange(&ctx->ext->enabled, 1, 1) != 0 &&
            bs > 0 &&
            ctx->length >= bs &&
            (ctx->length % bs) == 0 &&
            (ctx->offset % bs) == 0 &&
            irp->IoStatus.Information >= ctx->length &&
            irp->MdlAddress != NULL) {
            PUCHAR sys_buf = (PUCHAR)MmGetSystemAddressForMdlSafe(
                irp->MdlAddress,
                NormalPagePriority
            );
            if (sys_buf != NULL) {
                BOOLEAN can_demote = (KeGetCurrentIrql() == PASSIVE_LEVEL && ctx->ext->l2_store.attached);
                PVOID victim_buf = NULL;
                if (can_demote) {
                    victim_buf = ExAllocatePoolWithTag(NonPagedPoolNx, bs, PC_POOL_TAG);
                }

                ULONG num_blocks = ctx->length / bs;
                ULONGLONG start_block = ctx->offset / bs;
                for (ULONG i = 0; i < num_blocks; ++i) {
                    pc_u64 victim_id = 0;
                    int had_eviction = 0;
                    KIRQL old_irql;

                    KeAcquireSpinLock(&ctx->ext->cache_lock, &old_irql);
                    if (ctx->ext->cache_initialized && ctx->ext->l1_cache.block_size == bs) {
                        (void)pc_l1_insert_ex(
                            &ctx->ext->l1_cache,
                            start_block + i,
                            sys_buf + ((SIZE_T)i * (SIZE_T)bs),
                            0,
                            0,
                            &victim_id,
                            victim_buf,
                            &had_eviction
                        );
                    }
                    KeReleaseSpinLock(&ctx->ext->cache_lock, old_irql);

                    if (had_eviction && victim_buf != NULL && KeGetCurrentIrql() == PASSIVE_LEVEL) {
                        pc_l2_store_put_block(&ctx->ext->l2_store, victim_id, victim_buf);
                    }
                }

                if (victim_buf != NULL) {
                    ExFreePoolWithTag(victim_buf, PC_POOL_TAG);
                }
            }
        }
        ExFreePoolWithTag(ctx, PC_POOL_TAG);
    }

    if (irp->PendingReturned) {
        IoMarkIrpPending(irp);
    }
    return STATUS_SUCCESS;
}

NTSTATUS PcDispatchPassThrough(PDEVICE_OBJECT dev_obj, PIRP irp) {
    PPC_DEVICE_EXT ext = (PPC_DEVICE_EXT)dev_obj->DeviceExtension;
    if (ext->is_control_device) {
        irp->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
        irp->IoStatus.Information = 0;
        IoCompleteRequest(irp, IO_NO_INCREMENT);
        return STATUS_INVALID_DEVICE_REQUEST;
    }
    IoSkipCurrentIrpStackLocation(irp);
    return IoCallDriver(ext->lower_dev, irp);
}

NTSTATUS PcDispatchCreateClose(PDEVICE_OBJECT dev_obj, PIRP irp) {
    PPC_DEVICE_EXT ext = (PPC_DEVICE_EXT)dev_obj->DeviceExtension;
    if (ext->is_control_device) {
        irp->IoStatus.Status = STATUS_SUCCESS;
        irp->IoStatus.Information = 0;
        IoCompleteRequest(irp, IO_NO_INCREMENT);
        return STATUS_SUCCESS;
    }
    IoSkipCurrentIrpStackLocation(irp);
    return IoCallDriver(ext->lower_dev, irp);
}

static BOOLEAN PcIsExcludedLocked(PPC_DEVICE_EXT ext, ULONGLONG offset, ULONG len) {
    if (ext->exclude_count == 0u || len == 0u) {
        return FALSE;
    }
    ULONGLONG req_end = offset + (ULONGLONG)len;
    for (pc_u32 i = 0u; i < ext->exclude_count; ++i) {
        ULONGLONG ex_start = ext->exclude_ranges[i].offset;
        ULONGLONG ex_end = ex_start + ext->exclude_ranges[i].length;
        if (offset < ex_end && req_end > ex_start) {
            return TRUE;
        }
    }
    return FALSE;
}

static VOID PcMaybeReadAhead(PPC_DEVICE_EXT ext, ULONGLONG offset, ULONG len, ULONG bs) {
    LONG ra = InterlockedCompareExchange(&ext->readahead_blocks, 0, 0);
    if (ra <= 0 || KeGetCurrentIrql() != PASSIVE_LEVEL || ext->lower_dev == NULL || bs == 0u) {
        return;
    }

    BOOLEAN trigger = FALSE;
    ULONGLONG req_end = offset + (ULONGLONG)len;
    KIRQL old_irql;
    KeAcquireSpinLock(&ext->cache_lock, &old_irql);
    if (ext->last_read_end == offset) {
        ext->seq_read_streak++;
        if (ext->seq_read_streak >= 2u) {
            trigger = TRUE;
        }
    } else {
        ext->seq_read_streak = 0u;
    }
    ext->last_read_end = req_end;
    KeReleaseSpinLock(&ext->cache_lock, old_irql);

    if (!trigger) {
        return;
    }

    ULONG ra_blocks = (ULONG)ra;
    if (ra_blocks > 16u) {
        ra_blocks = 16u;
    }
    ULONG ra_len = ra_blocks * bs;

    KeAcquireSpinLock(&ext->cache_lock, &old_irql);
    if (PcIsExcludedLocked(ext, req_end, ra_len)) {
        KeReleaseSpinLock(&ext->cache_lock, old_irql);
        return;
    }
    KeReleaseSpinLock(&ext->cache_lock, old_irql);

    PVOID ra_buf = ExAllocatePoolWithTag(NonPagedPoolNx, ra_len, PC_POOL_TAG);
    if (ra_buf == NULL) {
        return;
    }

    KEVENT done;
    IO_STATUS_BLOCK iosb;
    LARGE_INTEGER byte_off;
    KeInitializeEvent(&done, NotificationEvent, FALSE);
    byte_off.QuadPart = (LONGLONG)req_end;

    PIRP ra_irp = IoBuildSynchronousFsdRequest(
        IRP_MJ_READ,
        ext->lower_dev,
        ra_buf,
        ra_len,
        &byte_off,
        &done,
        &iosb
    );
    if (ra_irp != NULL) {
        NTSTATUS st = IoCallDriver(ext->lower_dev, ra_irp);
        if (st == STATUS_PENDING) {
            KeWaitForSingleObject(&done, Executive, KernelMode, FALSE, NULL);
            st = iosb.Status;
        }
        if (NT_SUCCESS(st) && iosb.Information >= ra_len) {
            ULONGLONG start_block = req_end / bs;
            KeAcquireSpinLock(&ext->cache_lock, &old_irql);
            if (ext->cache_initialized && ext->l1_cache.block_size == bs) {
                for (ULONG i = 0; i < ra_blocks; ++i) {
                    (void)pc_l1_insert_ex(
                        &ext->l1_cache,
                        start_block + i,
                        ((PUCHAR)ra_buf) + ((SIZE_T)i * (SIZE_T)bs),
                        0,
                        0,
                        NULL,
                        NULL,
                        NULL
                    );
                }
            }
            KeReleaseSpinLock(&ext->cache_lock, old_irql);
        }
    }

    ExFreePoolWithTag(ra_buf, PC_POOL_TAG);
}

NTSTATUS PcDispatchRead(PDEVICE_OBJECT dev_obj, PIRP irp) {
    PPC_DEVICE_EXT ext = (PPC_DEVICE_EXT)dev_obj->DeviceExtension;
    if (ext->is_control_device ||
        !ext->cache_initialized ||
        InterlockedCompareExchange(&ext->enabled, 1, 1) == 0) {
        return PcDispatchPassThrough(dev_obj, irp);
    }

    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(irp);
    ULONGLONG offset = (ULONGLONG)sp->Parameters.Read.ByteOffset.QuadPart;
    ULONG len = sp->Parameters.Read.Length;
    ULONG bs;
    KIRQL old_irql;

    BOOLEAN excluded;
    KeAcquireSpinLock(&ext->cache_lock, &old_irql);
    bs = ext->l1_cache.block_size;
    excluded = PcIsExcludedLocked(ext, offset, len);
    KeReleaseSpinLock(&ext->cache_lock, old_irql);

    if (excluded) {
        IoSkipCurrentIrpStackLocation(irp);
        return IoCallDriver(ext->lower_dev, irp);
    }

    if (bs > 0 &&
        len >= bs &&
        (len % bs) == 0 &&
        (offset % bs) == 0 &&
        (len / bs) <= PC_MAX_CACHED_IRP_BLOCKS &&
        irp->MdlAddress != NULL) {
        ULONG num_blocks = len / bs;
        ULONGLONG start_block = offset / bs;
        PUCHAR sys_buf = (PUCHAR)MmGetSystemAddressForMdlSafe(
            irp->MdlAddress,
            NormalPagePriority
        );

        if (sys_buf != NULL) {
            BOOLEAN all_hit = TRUE;

            /* 1. Check L1 RAM (also serves dirty Defer-Write blocks). */
            KeAcquireSpinLock(&ext->cache_lock, &old_irql);
            if (ext->cache_initialized && ext->l1_cache.block_size == bs) {
                for (ULONG i = 0; i < num_blocks; ++i) {
                    int hit = pc_l1_lookup_copy(
                        &ext->l1_cache,
                        start_block + i,
                        0,
                        sys_buf + ((SIZE_T)i * (SIZE_T)bs),
                        bs
                    );
                    if (!hit) {
                        all_hit = FALSE;
                        break;
                    }
                }
            } else {
                all_hit = FALSE;
            }
            KeReleaseSpinLock(&ext->cache_lock, old_irql);

            if (all_hit) {
                irp->IoStatus.Status = STATUS_SUCCESS;
                irp->IoStatus.Information = len;
                IoCompleteRequest(irp, IO_NO_INCREMENT);
                PcMaybeReadAhead(ext, offset, len, bs);
                return STATUS_SUCCESS;
            }

            /* 2. Check persistent L2 tier (PASSIVE_LEVEL only). */
            if (KeGetCurrentIrql() == PASSIVE_LEVEL && ext->l2_store.attached) {
                BOOLEAN l2_all_hit = TRUE;
                for (ULONG i = 0; i < num_blocks; ++i) {
                    if (!pc_l2_store_read_block(
                            &ext->l2_store,
                            start_block + i,
                            sys_buf + ((SIZE_T)i * (SIZE_T)bs))) {
                        l2_all_hit = FALSE;
                        break;
                    }
                }
                if (l2_all_hit) {
                    /* Promote L2 hit back into L1. */
                    KeAcquireSpinLock(&ext->cache_lock, &old_irql);
                    if (ext->cache_initialized && ext->l1_cache.block_size == bs) {
                        for (ULONG i = 0; i < num_blocks; ++i) {
                            (void)pc_l1_insert_ex(
                                &ext->l1_cache,
                                start_block + i,
                                sys_buf + ((SIZE_T)i * (SIZE_T)bs),
                                0,
                                0,
                                NULL,
                                NULL,
                                NULL
                            );
                        }
                    }
                    KeReleaseSpinLock(&ext->cache_lock, old_irql);

                    irp->IoStatus.Status = STATUS_SUCCESS;
                    irp->IoStatus.Information = len;
                    IoCompleteRequest(irp, IO_NO_INCREMENT);
                    return STATUS_SUCCESS;
                }
            }
        }

        PPC_READ_CTX ctx = (PPC_READ_CTX)ExAllocatePoolWithTag(
            NonPagedPoolNx,
            sizeof(PC_READ_CTX),
            PC_POOL_TAG
        );
        if (ctx != NULL) {
            ctx->ext = ext;
            ctx->offset = offset;
            ctx->length = len;
            IoCopyCurrentIrpStackLocationToNext(irp);
            IoSetCompletionRoutine(irp, PcReadCompletion, ctx, TRUE, TRUE, TRUE);
            return IoCallDriver(ext->lower_dev, irp);
        }
    }

    IoSkipCurrentIrpStackLocation(irp);
    return IoCallDriver(ext->lower_dev, irp);
}

NTSTATUS PcDispatchWrite(PDEVICE_OBJECT dev_obj, PIRP irp) {
    PPC_DEVICE_EXT ext = (PPC_DEVICE_EXT)dev_obj->DeviceExtension;
    if (!ext->is_control_device && ext->cache_initialized) {
        PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(irp);
        ULONGLONG offset = (ULONGLONG)sp->Parameters.Write.ByteOffset.QuadPart;
        ULONG len = sp->Parameters.Write.Length;
        ULONG bs;
        KIRQL old_irql;
        LONG cur_mode = InterlockedCompareExchange(&ext->mode, 0, 0);
        LONG is_enabled = (InterlockedCompareExchange(&ext->enabled, 1, 1) != 0);

        /* Invariant: never leave stale data in L2. */
        if (ext->l2_store.attached && KeGetCurrentIrql() == PASSIVE_LEVEL) {
            pc_l2_store_invalidate_range(&ext->l2_store, offset, len);
        }

        KeAcquireSpinLock(&ext->cache_lock, &old_irql);
        bs = ext->l1_cache.block_size;
        KeReleaseSpinLock(&ext->cache_lock, old_irql);

        /* M5 Defer-Write fast path for full aligned single/multi-block writes. */
        if (cur_mode == (LONG)PC_MODE_DEFER_WRITE &&
            is_enabled &&
            bs > 0 &&
            len >= bs &&
            (len % bs) == 0 &&
            (offset % bs) == 0 &&
            (len / bs) <= PC_MAX_CACHED_IRP_BLOCKS &&
            irp->MdlAddress != NULL) {
            PUCHAR sys_buf = (PUCHAR)MmGetSystemAddressForMdlSafe(
                irp->MdlAddress,
                NormalPagePriority
            );
            if (sys_buf != NULL) {
                ULONG num_blocks = len / bs;
                ULONGLONG start_block = offset / bs;
                pc_u64 now_ms = PcNowMs();
                BOOLEAN buffered_all = TRUE;
                pc_u32 dirty_now = 0;
                pc_u32 cap_now = 0;
                pc_u32 quota_pct = (pc_u32)InterlockedCompareExchange(&ext->write_quota_pct, 0, 0);

                KeAcquireSpinLock(&ext->cache_lock, &old_irql);
                if (ext->cache_initialized && ext->l1_cache.block_size == bs) {
                    dirty_now = pc_l1_dirty_count(&ext->l1_cache);
                    cap_now = ext->l1_cache.capacity_blocks;
                    if (quota_pct >= 10u && quota_pct < 100u &&
                        dirty_now >= (pc_u32)(((pc_u64)cap_now * (pc_u64)quota_pct) / 100ULL)) {
                        buffered_all = FALSE;
                        pc_l1_invalidate_range(&ext->l1_cache, offset, len, 0);
                    } else {
                        ext->l1_cache.stats.write_requests++;
                        for (ULONG i = 0; i < num_blocks; ++i) {
                            int rc = pc_l1_insert_ex(
                                &ext->l1_cache,
                                start_block + i,
                                sys_buf + ((SIZE_T)i * (SIZE_T)bs),
                                1,
                                now_ms,
                                NULL,
                                NULL,
                                NULL
                            );
                            if (rc != 0) {
                                buffered_all = FALSE;
                                /* Invalidate blocks not buffered before falling through. */
                                for (ULONG j = i; j < num_blocks; ++j) {
                                    pc_l1_invalidate_range(
                                        &ext->l1_cache,
                                        (start_block + j) * (pc_u64)bs,
                                        bs,
                                        0
                                    );
                                }
                                break;
                            }
                        }
                        dirty_now = pc_l1_dirty_count(&ext->l1_cache);
                        cap_now = ext->l1_cache.capacity_blocks;
                    }
                } else {
                    buffered_all = FALSE;
                }
                KeReleaseSpinLock(&ext->cache_lock, old_irql);

                if (pc_defer_watermark_exceeded(
                        dirty_now,
                        cap_now,
                        ext->defer_cfg.dirty_high_watermark_pct)) {
                    KeSetEvent(&ext->flush_event, IO_NO_INCREMENT, FALSE);
                }

                if (buffered_all) {
                    irp->IoStatus.Status = STATUS_SUCCESS;
                    irp->IoStatus.Information = len;
                    IoCompleteRequest(irp, IO_NO_INCREMENT);
                    return STATUS_SUCCESS;
                }
                /* Cache full of dirty blocks: wake flusher and pass this write straight down. */
                InterlockedExchange(&ext->flush_force, 1);
                KeSetEvent(&ext->flush_event, IO_NO_INCREMENT, FALSE);
                return PcDispatchPassThrough(dev_obj, irp);
            }
        }

        /* Partial/unaligned write while Defer-Write holds dirty blocks: drain first for safety. */
        if (cur_mode == (LONG)PC_MODE_DEFER_WRITE &&
            pc_l1_has_dirty(&ext->l1_cache) &&
            KeGetCurrentIrql() == PASSIVE_LEVEL) {
            PcDrainDirtyBlocks(ext, TRUE);
        }

        /* Always invalidate before write so a failed write never leaves stale data in L1. */
        KeAcquireSpinLock(&ext->cache_lock, &old_irql);
        pc_l1_invalidate_range(&ext->l1_cache, offset, len, 0);
        KeReleaseSpinLock(&ext->cache_lock, old_irql);

        /* Write-Through (ReadWrite): populate L1 after the lower disk write succeeds. */
        if (cur_mode == (LONG)PC_MODE_READ_WRITE && is_enabled &&
            bs > 0 &&
            len >= bs &&
            (len % bs) == 0 &&
            (offset % bs) == 0 &&
            (len / bs) <= PC_MAX_CACHED_IRP_BLOCKS &&
            irp->MdlAddress != NULL) {
            PPC_READ_CTX ctx = (PPC_READ_CTX)ExAllocatePoolWithTag(
                NonPagedPoolNx,
                sizeof(PC_READ_CTX),
                PC_POOL_TAG
            );
            if (ctx != NULL) {
                ctx->ext = ext;
                ctx->offset = offset;
                ctx->length = len;
                IoCopyCurrentIrpStackLocationToNext(irp);
                IoSetCompletionRoutine(irp, PcReadCompletion, ctx, TRUE, TRUE, TRUE);
                return IoCallDriver(ext->lower_dev, irp);
            }
        }
    }
    return PcDispatchPassThrough(dev_obj, irp);
}

NTSTATUS PcDispatchFlushBuffers(PDEVICE_OBJECT dev_obj, PIRP irp) {
    PPC_DEVICE_EXT ext = (PPC_DEVICE_EXT)dev_obj->DeviceExtension;
    if (!ext->is_control_device && ext->cache_initialized) {
        if (KeGetCurrentIrql() == PASSIVE_LEVEL) {
            PcDrainDirtyBlocks(ext, TRUE);
            if (ext->l2_store.attached) {
                pc_l2_store_flush_metadata(&ext->l2_store);
            }
        }
    }
    return PcDispatchPassThrough(dev_obj, irp);
}

NTSTATUS PcDispatchShutdown(PDEVICE_OBJECT dev_obj, PIRP irp) {
    PPC_DEVICE_EXT ext = (PPC_DEVICE_EXT)dev_obj->DeviceExtension;
    if (!ext->is_control_device) {
        if (KeGetCurrentIrql() == PASSIVE_LEVEL) {
            if (ext->cache_initialized) {
                PcDrainDirtyBlocks(ext, TRUE);
                if (ext->l2_store.attached) {
                    pc_l2_store_flush_metadata(&ext->l2_store);
                }
            }
            /* Mark clean shutdown once dirty blocks are drained. */
            PcSetDirtyBootFlag(0u);
        }
    }
    return PcDispatchPassThrough(dev_obj, irp);
}

static VOID PcHandleTrimIoctl(PPC_DEVICE_EXT ext, PIRP irp, PIO_STACK_LOCATION sp) {
    ULONG in_len = sp->Parameters.DeviceIoControl.InputBufferLength;
    PVOID buf = irp->AssociatedIrp.SystemBuffer;
    BOOLEAN handled_ranges = FALSE;

    if (buf != NULL && in_len >= sizeof(DEVICE_MANAGE_DATA_SET_ATTRIBUTES)) {
        PDEVICE_MANAGE_DATA_SET_ATTRIBUTES attrs = (PDEVICE_MANAGE_DATA_SET_ATTRIBUTES)buf;
        if (attrs->Action == DeviceDsmAction_Trim &&
            attrs->DataSetRangesLength >= sizeof(DEVICE_DATA_SET_RANGE) &&
            attrs->DataSetRangesOffset >= sizeof(DEVICE_MANAGE_DATA_SET_ATTRIBUTES) &&
            attrs->DataSetRangesOffset <= in_len &&
            attrs->DataSetRangesLength <= (in_len - attrs->DataSetRangesOffset)) {
            ULONG count = attrs->DataSetRangesLength / sizeof(DEVICE_DATA_SET_RANGE);
            PDEVICE_DATA_SET_RANGE ranges = (PDEVICE_DATA_SET_RANGE)(
                ((PUCHAR)buf) + attrs->DataSetRangesOffset
            );
            for (ULONG i = 0; i < count; ++i) {
                ULONGLONG start = (ULONGLONG)ranges[i].StartingOffset;
                ULONGLONG len = (ULONGLONG)ranges[i].LengthInBytes;
                if (len > 0) {
                    KIRQL old_irql;
                    KeAcquireSpinLock(&ext->cache_lock, &old_irql);
                    pc_l1_invalidate_range(&ext->l1_cache, start, len, 1);
                    KeReleaseSpinLock(&ext->cache_lock, old_irql);
                    if (ext->l2_store.attached && KeGetCurrentIrql() == PASSIVE_LEVEL) {
                        pc_l2_store_invalidate_range(&ext->l2_store, start, len);
                    }
                }
            }
            handled_ranges = TRUE;
        } else if (attrs->Action != DeviceDsmAction_Trim) {
            handled_ranges = TRUE;
        }
    }

    if (!handled_ranges) {
        if (KeGetCurrentIrql() == PASSIVE_LEVEL) {
            PcDrainDirtyBlocks(ext, TRUE);
        }
        KIRQL old_irql;
        KeAcquireSpinLock(&ext->cache_lock, &old_irql);
        pc_l1_flush_all(&ext->l1_cache);
        ext->l1_cache.stats.trim_invalidations++;
        KeReleaseSpinLock(&ext->cache_lock, old_irql);
    }
}

static VOID PcFillVolumeStats(PPC_DEVICE_EXT vol_ext, PPC_CACHE_STATS out) {
    KIRQL cache_irql;
    RtlZeroMemory(out, sizeof(*out));
    if (vol_ext->cache_initialized) {
        KeAcquireSpinLock(&vol_ext->cache_lock, &cache_irql);
        pc_l1_get_stats(&vol_ext->l1_cache, out);
        KeReleaseSpinLock(&vol_ext->cache_lock, cache_irql);
    }
    pc_l2_store_get_stats(
        &vol_ext->l2_store,
        &out->l2_attached,
        &out->l2_read_hits,
        &out->l2_demotions,
        &out->l2_valid_blocks,
        &out->l2_capacity_blocks
    );
    out->defer_latency_ms = vol_ext->defer_cfg.defer_latency_ms;
}

static ULONG PcCollectTargets(pc_u32 volume_id, PPC_DEVICE_EXT targets[PC_MAX_VOLUMES]) {
    KIRQL list_irql;
    PLIST_ENTRY entry;
    ULONG count = 0;

    KeAcquireSpinLock(&g_volume_list_lock, &list_irql);
    for (entry = g_volume_list.Flink;
         entry != &g_volume_list && count < PC_MAX_VOLUMES;
         entry = entry->Flink) {
        PPC_DEVICE_EXT vol_ext = CONTAINING_RECORD(entry, PC_DEVICE_EXT, list_entry);
        if (volume_id == 0xFFFFFFFFu || vol_ext->volume_id == volume_id) {
            targets[count++] = vol_ext;
        }
    }
    KeReleaseSpinLock(&g_volume_list_lock, list_irql);
    return count;
}

NTSTATUS PcDispatchDeviceControl(PDEVICE_OBJECT dev_obj, PIRP irp) {
    PPC_DEVICE_EXT ext = (PPC_DEVICE_EXT)dev_obj->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(irp);
    ULONG code = sp->Parameters.DeviceIoControl.IoControlCode;

    if (ext->is_control_device) {
        NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
        ULONG info = 0;

        switch (code) {
        case IOCTL_PC_GET_STATS:
            if (sp->Parameters.DeviceIoControl.OutputBufferLength >= sizeof(PC_CACHE_STATS) &&
                irp->AssociatedIrp.SystemBuffer != NULL) {
                PC_CACHE_STATS total;
                PPC_DEVICE_EXT targets[PC_MAX_VOLUMES];
                ULONG count = PcCollectTargets(0xFFFFFFFFu, targets);

                RtlZeroMemory(&total, sizeof(total));
                for (ULONG i = 0; i < count; ++i) {
                    PC_CACHE_STATS v;
                    PcFillVolumeStats(targets[i], &v);
                    total.read_requests += v.read_requests;
                    total.write_requests += v.write_requests;
                    total.l1_read_hits += v.l1_read_hits;
                    total.read_misses += v.read_misses;
                    total.write_invalidations += v.write_invalidations;
                    total.trim_invalidations += v.trim_invalidations;
                    total.evictions += v.evictions;
                    total.valid_blocks += v.valid_blocks;
                    total.capacity_blocks += v.capacity_blocks;
                    total.block_size = v.block_size;
                    total.l2_read_hits += v.l2_read_hits;
                    total.l2_demotions += v.l2_demotions;
                    total.l2_valid_blocks += v.l2_valid_blocks;
                    total.l2_capacity_blocks += v.l2_capacity_blocks;
                    total.dirty_blocks += v.dirty_blocks;
                    total.deferred_flushes += v.deferred_flushes;
                    total.coalesced_write_blocks += v.coalesced_write_blocks;
                    if (v.l2_attached) total.l2_attached = 1u;
                    total.defer_latency_ms = v.defer_latency_ms;
                }

                RtlCopyMemory(irp->AssociatedIrp.SystemBuffer, &total, sizeof(total));
                status = STATUS_SUCCESS;
                info = sizeof(PC_CACHE_STATS);
            } else {
                status = STATUS_BUFFER_TOO_SMALL;
            }
            break;

        case IOCTL_PC_LIST_VOLUMES:
            if (sp->Parameters.DeviceIoControl.OutputBufferLength >= sizeof(PC_VOLUME_LIST) &&
                irp->AssociatedIrp.SystemBuffer != NULL) {
                PPC_VOLUME_LIST list_out = (PPC_VOLUME_LIST)irp->AssociatedIrp.SystemBuffer;
                PPC_DEVICE_EXT targets[PC_MAX_VOLUMES];
                ULONG count = PcCollectTargets(0xFFFFFFFFu, targets);

                RtlZeroMemory(list_out, sizeof(PC_VOLUME_LIST));
                for (ULONG i = 0; i < count; ++i) {
                    if (targets[i]->drive_letter == 0u && KeGetCurrentIrql() == PASSIVE_LEVEL) {
                        targets[i]->drive_letter = PcQueryDriveLetter(targets[i]);
                    }
                    if (!targets[i]->l2_store.attached &&
                        !targets[i]->l2_autoload_attempted &&
                        targets[i]->cache_initialized &&
                        KeGetCurrentIrql() == PASSIVE_LEVEL) {
                        PcTryAutoAttachL2(targets[i]);
                    }
                    list_out->volumes[i].volume_id = targets[i]->volume_id;
                    list_out->volumes[i].enabled =
                        (InterlockedCompareExchange(&targets[i]->enabled, 1, 1) != 0) ? 1u : 0u;
                    list_out->volumes[i].mode =
                        (pc_u32)InterlockedCompareExchange(&targets[i]->mode, 0, 0);
                    list_out->volumes[i].drive_letter = targets[i]->drive_letter;
                    PcFillVolumeStats(targets[i], &list_out->volumes[i].stats);
                }

                list_out->count = count;
                list_out->fail_safe_triggered = g_fail_safe_triggered ? 1u : 0u;
                status = STATUS_SUCCESS;
                info = sizeof(PC_VOLUME_LIST);
            } else {
                status = STATUS_BUFFER_TOO_SMALL;
            }
            break;

        case IOCTL_PC_SET_ENABLED:
            if (sp->Parameters.DeviceIoControl.InputBufferLength >= sizeof(PC_ENABLE_REQUEST) &&
                irp->AssociatedIrp.SystemBuffer != NULL) {
                PPC_ENABLE_REQUEST req = (PPC_ENABLE_REQUEST)irp->AssociatedIrp.SystemBuffer;
                LONG new_val = req->enabled ? 1 : 0;
                PPC_DEVICE_EXT targets[PC_MAX_VOLUMES];
                ULONG count = PcCollectTargets(req->volume_id, targets);

                for (ULONG i = 0; i < count; ++i) {
                    if (!new_val && KeGetCurrentIrql() == PASSIVE_LEVEL) {
                        PcDrainDirtyBlocks(targets[i], TRUE);
                    }
                    InterlockedExchange(&targets[i]->enabled, new_val);
                }
                status = STATUS_SUCCESS;
            } else {
                status = STATUS_BUFFER_TOO_SMALL;
            }
            break;

        case IOCTL_PC_CONFIGURE:
            if (sp->Parameters.DeviceIoControl.InputBufferLength >= 24u &&
                irp->AssociatedIrp.SystemBuffer != NULL) {
                PPC_CONFIG_REQUEST req = (PPC_CONFIG_REQUEST)irp->AssociatedIrp.SystemBuffer;
                pc_u32 bs = req->block_size;
                pc_u32 mb = req->l1_size_mb;
                pc_u32 mode = req->mode;
                pc_u32 flush_mode = PC_FLUSH_NATIVE;
                pc_u32 write_quota = 30u;

                if (sp->Parameters.DeviceIoControl.InputBufferLength >= sizeof(PC_CONFIG_REQUEST)) {
                    flush_mode = (req->flush_mode == PC_FLUSH_AVERAGING) ? PC_FLUSH_AVERAGING : PC_FLUSH_NATIVE;
                    if (req->write_quota_pct == 0u) {
                        write_quota = 100u;
                    } else if (req->write_quota_pct >= 10u && req->write_quota_pct <= 100u) {
                        write_quota = req->write_quota_pct;
                    } else {
                        status = STATUS_INVALID_PARAMETER;
                        break;
                    }
                }

                if (bs < 4096u || bs > 524288u || (bs & (bs - 1u)) != 0 || mb < 4u || mb > 4096u ||
                    (mode != PC_MODE_READ_ONLY &&
                     mode != PC_MODE_READ_WRITE &&
                     mode != PC_MODE_DEFER_WRITE)) {
                    status = STATUS_INVALID_PARAMETER;
                    break;
                }
                if (mode == PC_MODE_DEFER_WRITE && req->acknowledge_defer_risk != 1u) {
                    status = STATUS_ACCESS_DENIED;
                    break;
                }

                pc_u64 cap_blocks_64 = ((pc_u64)mb * 1024ULL * 1024ULL) / (pc_u64)bs;
                if (cap_blocks_64 == 0 || cap_blocks_64 > 0x100000ULL) {
                    status = STATUS_INVALID_PARAMETER;
                    break;
                }
                pc_u32 cap_blocks = (pc_u32)cap_blocks_64;

                PPC_DEVICE_EXT targets[PC_MAX_VOLUMES];
                ULONG target_count = PcCollectTargets(req->volume_id, targets);

                status = STATUS_SUCCESS;
                for (ULONG i = 0; i < target_count; ++i) {
                    PC_L1_CACHE new_cache;
                    PC_L1_CACHE old_cache;
                    BOOLEAN had_old = FALSE;
                    KIRQL cache_irql;

                    /* Drain dirty blocks before swapping pools or changing mode. */
                    PcDrainDirtyBlocks(targets[i], TRUE);

                    if (mode == PC_MODE_DEFER_WRITE) {
                        targets[i]->defer_cfg.policy = PcDeferWrite;
                        targets[i]->defer_cfg.defer_latency_ms = req->defer_latency_ms;
                        pc_defer_normalize_config(&targets[i]->defer_cfg);
                        NTSTATUS t_st = PcEnsureFlusherStarted(targets[i]);
                        if (!NT_SUCCESS(t_st)) {
                            status = t_st;
                            break;
                        }
                    } else {
                        targets[i]->defer_cfg.policy = PcWriteThrough;
                    }

                    RtlZeroMemory(&new_cache, sizeof(new_cache));
                    RtlZeroMemory(&old_cache, sizeof(old_cache));
                    if (pc_l1_init(&new_cache, bs, cap_blocks) != 0) {
                        status = STATUS_INSUFFICIENT_RESOURCES;
                        break;
                    }

                    KeAcquireSpinLock(&targets[i]->cache_lock, &cache_irql);
                    if (targets[i]->cache_initialized) {
                        old_cache = targets[i]->l1_cache;
                        had_old = TRUE;
                    }
                    targets[i]->l1_cache = new_cache;
                    targets[i]->cache_initialized = TRUE;
                    InterlockedExchange(&targets[i]->mode, (LONG)mode);
                    InterlockedExchange(&targets[i]->flush_mode, (LONG)flush_mode);
                    InterlockedExchange(&targets[i]->write_quota_pct, (LONG)write_quota);
                    InterlockedExchange(&targets[i]->enabled, 1);
                    KeReleaseSpinLock(&targets[i]->cache_lock, cache_irql);

                    if (had_old) {
                        pc_l1_destroy(&old_cache);
                    }
                    PcSaveVolumeConfig(
                        targets[i]->volume_id,
                        bs,
                        mb,
                        mode,
                        targets[i]->defer_cfg.defer_latency_ms,
                        flush_mode,
                        write_quota
                    );
                }
            } else {
                status = STATUS_BUFFER_TOO_SMALL;
            }
            break;

        case IOCTL_PC_ATTACH_L2:
            if (sp->Parameters.DeviceIoControl.InputBufferLength >= sizeof(PC_L2_ATTACH_REQUEST) &&
                irp->AssociatedIrp.SystemBuffer != NULL) {
                PPC_L2_ATTACH_REQUEST req = (PPC_L2_ATTACH_REQUEST)irp->AssociatedIrp.SystemBuffer;
                req->path[PC_MAX_L2_PATH - 1] = L'\0';
                if (req->capacity_mb < 4u || req->capacity_mb > 16384u || req->path[0] == L'\0') {
                    status = STATUS_INVALID_PARAMETER;
                    break;
                }

                PPC_DEVICE_EXT targets[PC_MAX_VOLUMES];
                ULONG count = PcCollectTargets(req->volume_id, targets);
                if (count == 0) {
                    status = STATUS_NOT_FOUND;
                    break;
                }

                if (!targets[0]->cache_initialized || targets[0]->l1_cache.block_size == 0) {
                    status = STATUS_INVALID_DEVICE_STATE;
                    break;
                }
                UNICODE_STRING nt_path;
                RtlInitUnicodeString(&nt_path, req->path);
                ULONG bs = targets[0]->l1_cache.block_size;
                pc_u64 cap_blocks_64 = ((pc_u64)req->capacity_mb * 1024ULL * 1024ULL) / (pc_u64)bs;
                if (cap_blocks_64 == 0 || cap_blocks_64 > 0x400000ULL) {
                    status = STATUS_INVALID_PARAMETER;
                    break;
                }

                status = pc_l2_store_open(&targets[0]->l2_store, &nt_path, bs, (pc_u32)cap_blocks_64);
                if (NT_SUCCESS(status)) {
                    targets[0]->l2_autoload_attempted = TRUE;
                    PcSaveVolumeL2(targets[0]->volume_id, req->path, req->capacity_mb);
                }
            } else {
                status = STATUS_BUFFER_TOO_SMALL;
            }
            break;

        case IOCTL_PC_DETACH_L2:
            if (sp->Parameters.DeviceIoControl.InputBufferLength >= sizeof(PC_L2_DETACH_REQUEST) &&
                irp->AssociatedIrp.SystemBuffer != NULL) {
                PPC_L2_DETACH_REQUEST req = (PPC_L2_DETACH_REQUEST)irp->AssociatedIrp.SystemBuffer;
                PPC_DEVICE_EXT targets[PC_MAX_VOLUMES];
                ULONG count = PcCollectTargets(req->volume_id, targets);
                for (ULONG i = 0; i < count; ++i) {
                    pc_l2_store_close(&targets[i]->l2_store);
                    PcSaveVolumeL2(targets[i]->volume_id, NULL, 0u);
                }
                status = STATUS_SUCCESS;
            } else {
                status = STATUS_BUFFER_TOO_SMALL;
            }
            break;

        case IOCTL_PC_DUMP_L1_INDEX:
            if (sp->Parameters.DeviceIoControl.InputBufferLength >= sizeof(PC_DUMP_REQUEST) &&
                sp->Parameters.DeviceIoControl.OutputBufferLength >= sizeof(PC_DUMP_RESPONSE) &&
                irp->AssociatedIrp.SystemBuffer != NULL) {
                PPC_DUMP_REQUEST req = (PPC_DUMP_REQUEST)irp->AssociatedIrp.SystemBuffer;
                pc_u32 target_vol = req->volume_id;
                PPC_DEVICE_EXT targets[PC_MAX_VOLUMES];
                ULONG count = PcCollectTargets(target_vol, targets);
                if (count == 0) {
                    status = STATUS_NOT_FOUND;
                    break;
                }
                PPC_DUMP_RESPONSE resp = (PPC_DUMP_RESPONSE)irp->AssociatedIrp.SystemBuffer;
                KIRQL cache_irql;
                RtlZeroMemory(resp, sizeof(PC_DUMP_RESPONSE));
                resp->volume_id = targets[0]->volume_id;
                if (targets[0]->cache_initialized) {
                    KeAcquireSpinLock(&targets[0]->cache_lock, &cache_irql);
                    resp->block_size = targets[0]->l1_cache.block_size;
                    resp->total_valid = targets[0]->l1_cache.valid_count;
                    resp->returned_count = pc_l1_dump_entries(
                        &targets[0]->l1_cache,
                        resp->entries,
                        PC_MAX_DUMP_ENTRIES
                    );
                    KeReleaseSpinLock(&targets[0]->cache_lock, cache_irql);
                }
                status = STATUS_SUCCESS;
                info = sizeof(PC_DUMP_RESPONSE);
            } else {
                status = STATUS_BUFFER_TOO_SMALL;
            }
            break;

        case IOCTL_PC_SET_READAHEAD:
            if (sp->Parameters.DeviceIoControl.InputBufferLength >= sizeof(PC_READAHEAD_REQUEST) &&
                irp->AssociatedIrp.SystemBuffer != NULL) {
                PPC_READAHEAD_REQUEST req = (PPC_READAHEAD_REQUEST)irp->AssociatedIrp.SystemBuffer;
                pc_u32 blocks = req->blocks > 16u ? 16u : req->blocks;
                PPC_DEVICE_EXT targets[PC_MAX_VOLUMES];
                ULONG count = PcCollectTargets(req->volume_id, targets);
                for (ULONG i = 0; i < count; ++i) {
                    InterlockedExchange(&targets[i]->readahead_blocks, (LONG)blocks);
                    PcSaveVolumeReadAhead(targets[i]->volume_id, blocks);
                }
                status = STATUS_SUCCESS;
            } else {
                status = STATUS_BUFFER_TOO_SMALL;
            }
            break;

        case IOCTL_PC_SET_EXCLUDES:
            if (sp->Parameters.DeviceIoControl.InputBufferLength >= sizeof(PC_EXCLUDES_REQUEST) &&
                irp->AssociatedIrp.SystemBuffer != NULL) {
                PPC_EXCLUDES_REQUEST req = (PPC_EXCLUDES_REQUEST)irp->AssociatedIrp.SystemBuffer;
                pc_u32 n = req->count > PC_MAX_EXCLUDES ? PC_MAX_EXCLUDES : req->count;
                PPC_DEVICE_EXT targets[PC_MAX_VOLUMES];
                ULONG count = PcCollectTargets(req->volume_id, targets);
                for (ULONG i = 0; i < count; ++i) {
                    KIRQL cache_irql;
                    KeAcquireSpinLock(&targets[i]->cache_lock, &cache_irql);
                    targets[i]->exclude_count = n;
                    for (pc_u32 r = 0; r < n; ++r) {
                        targets[i]->exclude_ranges[r] = req->ranges[r];
                        if (req->ranges[r].length > 0 && targets[i]->cache_initialized) {
                            pc_l1_invalidate_range(
                                &targets[i]->l1_cache,
                                req->ranges[r].offset,
                                req->ranges[r].length,
                                0
                            );
                        }
                    }
                    KeReleaseSpinLock(&targets[i]->cache_lock, cache_irql);
                }
                status = STATUS_SUCCESS;
            } else {
                status = STATUS_BUFFER_TOO_SMALL;
            }
            break;

        case IOCTL_PC_RELEASE_L1:
            if (sp->Parameters.DeviceIoControl.InputBufferLength >= sizeof(PC_L2_DETACH_REQUEST) &&
                irp->AssociatedIrp.SystemBuffer != NULL) {
                PPC_L2_DETACH_REQUEST req = (PPC_L2_DETACH_REQUEST)irp->AssociatedIrp.SystemBuffer;
                PPC_DEVICE_EXT targets[PC_MAX_VOLUMES];
                ULONG count = PcCollectTargets(req->volume_id, targets);

                for (ULONG i = 0; i < count; ++i) {
                    PC_L1_CACHE old_cache;
                    BOOLEAN had_old = FALSE;
                    KIRQL cache_irql;

                    /* Disable bypass first so no new I/O touches L1 while draining. */
                    InterlockedExchange(&targets[i]->enabled, 0);
                    PcDrainDirtyBlocks(targets[i], TRUE);
                    PcStopFlusher(targets[i]);
                    pc_l2_store_close(&targets[i]->l2_store);

                    RtlZeroMemory(&old_cache, sizeof(old_cache));
                    KeAcquireSpinLock(&targets[i]->cache_lock, &cache_irql);
                    if (targets[i]->cache_initialized) {
                        old_cache = targets[i]->l1_cache;
                        RtlZeroMemory(&targets[i]->l1_cache, sizeof(PC_L1_CACHE));
                        targets[i]->cache_initialized = FALSE;
                        had_old = TRUE;
                    }
                    targets[i]->defer_cfg.policy = PcWriteThrough;
                    InterlockedExchange(&targets[i]->mode, (LONG)PC_MODE_READ_ONLY);
                    KeReleaseSpinLock(&targets[i]->cache_lock, cache_irql);

                    if (had_old) {
                        pc_l1_destroy(&old_cache);
                    }
                    PcSaveVolumeReleased(targets[i]->volume_id, 1u);
                    PcSaveVolumeL2(targets[i]->volume_id, NULL, 0u);
                }
                status = STATUS_SUCCESS;
            } else {
                status = STATUS_BUFFER_TOO_SMALL;
            }
            break;

        case IOCTL_PC_RESET_STATS: {
            PPC_DEVICE_EXT targets[PC_MAX_VOLUMES];
            ULONG count = PcCollectTargets(0xFFFFFFFFu, targets);
            for (ULONG i = 0; i < count; ++i) {
                if (targets[i]->cache_initialized) {
                    KIRQL cache_irql;
                    KeAcquireSpinLock(&targets[i]->cache_lock, &cache_irql);
                    pc_l1_reset_stats(&targets[i]->l1_cache);
                    KeReleaseSpinLock(&targets[i]->cache_lock, cache_irql);
                }
                pc_l2_store_reset_counters(&targets[i]->l2_store);
            }
            status = STATUS_SUCCESS;
            break;
        }

        case IOCTL_PC_FLUSH_DIRTY: {
            if (sp->Parameters.DeviceIoControl.InputBufferLength >= sizeof(PC_FLUSH_DIRTY_REQUEST) &&
                irp->AssociatedIrp.SystemBuffer != NULL) {
                PPC_FLUSH_DIRTY_REQUEST req = (PPC_FLUSH_DIRTY_REQUEST)irp->AssociatedIrp.SystemBuffer;
                PPC_DEVICE_EXT targets[PC_MAX_VOLUMES];
                ULONG count = PcCollectTargets(req->volume_id, targets);
                for (ULONG i = 0; i < count; ++i) {
                    PcDrainDirtyBlocks(targets[i], TRUE);
                }
                status = STATUS_SUCCESS;
            } else {
                status = STATUS_BUFFER_TOO_SMALL;
            }
            break;
        }

        case IOCTL_PC_FLUSH_CACHE: {
            PPC_DEVICE_EXT targets[PC_MAX_VOLUMES];
            ULONG count = PcCollectTargets(0xFFFFFFFFu, targets);
            for (ULONG i = 0; i < count; ++i) {
                PcDrainDirtyBlocks(targets[i], TRUE);
                if (targets[i]->cache_initialized) {
                    KIRQL cache_irql;
                    KeAcquireSpinLock(&targets[i]->cache_lock, &cache_irql);
                    pc_l1_flush_all(&targets[i]->l1_cache);
                    KeReleaseSpinLock(&targets[i]->cache_lock, cache_irql);
                }
                if (targets[i]->l2_store.attached) {
                    pc_l2_store_flush_metadata(&targets[i]->l2_store);
                }
            }
            status = STATUS_SUCCESS;
            break;
        }

        default:
            break;
        }

        irp->IoStatus.Status = status;
        irp->IoStatus.Information = info;
        IoCompleteRequest(irp, IO_NO_INCREMENT);
        return status;
    }

    if (code == IOCTL_STORAGE_MANAGE_DATA_SET_ATTRIBUTES && ext->cache_initialized) {
        PcHandleTrimIoctl(ext, irp, sp);
    }

    return PcDispatchPassThrough(dev_obj, irp);
}

NTSTATUS PcDispatchPower(PDEVICE_OBJECT dev_obj, PIRP irp) {
    PPC_DEVICE_EXT ext = (PPC_DEVICE_EXT)dev_obj->DeviceExtension;
    if (ext->is_control_device) {
        irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
        irp->IoStatus.Information = 0;
        IoCompleteRequest(irp, IO_NO_INCREMENT);
        return STATUS_NOT_SUPPORTED;
    }

    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(irp);
    if (sp->MinorFunction == IRP_MN_SET_POWER &&
        sp->Parameters.Power.Type == SystemPowerState &&
        sp->Parameters.Power.State.SystemState >= PowerSystemSleeping1 &&
        KeGetCurrentIrql() == PASSIVE_LEVEL) {
        PcDrainDirtyBlocks(ext, TRUE);
        if (ext->l2_store.attached) {
            pc_l2_store_flush_metadata(&ext->l2_store);
        }
    }

    PoStartNextPowerIrp(irp);
    IoSkipCurrentIrpStackLocation(irp);
    return PoCallDriver(ext->lower_dev, irp);
}

static NTSTATUS PcQueryVolumeLength(PPC_DEVICE_EXT ext, PULONGLONG out_len) {
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || ext->lower_dev == NULL || out_len == NULL) {
        return STATUS_INVALID_DEVICE_STATE;
    }

    KEVENT done;
    IO_STATUS_BLOCK iosb;
    GET_LENGTH_INFORMATION info;
    PIRP req_irp;

    *out_len = 0;
    RtlZeroMemory(&info, sizeof(info));
    KeInitializeEvent(&done, NotificationEvent, FALSE);

    req_irp = IoBuildDeviceIoControlRequest(
        IOCTL_DISK_GET_LENGTH_INFO,
        ext->lower_dev,
        NULL,
        0,
        &info,
        sizeof(info),
        FALSE,
        &done,
        &iosb
    );
    if (req_irp == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    NTSTATUS st = IoCallDriver(ext->lower_dev, req_irp);
    if (st == STATUS_PENDING) {
        KeWaitForSingleObject(&done, Executive, KernelMode, FALSE, NULL);
        st = iosb.Status;
    }
    if (NT_SUCCESS(st) && info.Length.QuadPart > 0) {
        *out_len = (ULONGLONG)info.Length.QuadPart;
    }
    return st;
}

static NTSTATUS PcStartDeviceCompletion(PDEVICE_OBJECT dev_obj, PIRP irp, PVOID ctx) {
    UNREFERENCED_PARAMETER(dev_obj);
    UNREFERENCED_PARAMETER(irp);
    KeSetEvent((PKEVENT)ctx, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

NTSTATUS PcDispatchPnp(PDEVICE_OBJECT dev_obj, PIRP irp) {
    PPC_DEVICE_EXT ext = (PPC_DEVICE_EXT)dev_obj->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(irp);
    if (ext->is_control_device) {
        irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
        IoCompleteRequest(irp, IO_NO_INCREMENT);
        return STATUS_NOT_SUPPORTED;
    }

    if (sp->MinorFunction == IRP_MN_START_DEVICE) {
        KEVENT done;
        NTSTATUS status;

        KeInitializeEvent(&done, NotificationEvent, FALSE);
        IoCopyCurrentIrpStackLocationToNext(irp);
        IoSetCompletionRoutine(irp, PcStartDeviceCompletion, &done, TRUE, TRUE, TRUE);
        status = IoCallDriver(ext->lower_dev, irp);
        if (status == STATUS_PENDING) {
            KeWaitForSingleObject(&done, Executive, KernelMode, FALSE, NULL);
            status = irp->IoStatus.Status;
        }

        if (NT_SUCCESS(status) && !ext->cache_initialized) {
            ULONGLONG vol_len = 0;
            NTSTATUS len_st = PcQueryVolumeLength(ext, &vol_len);
            pc_u32 cfg_bs = PC_DEFAULT_BLOCK_SIZE;
            pc_u32 cfg_cap = PC_DEFAULT_CAPACITY_BLOCKS;
            pc_u32 cfg_mode = PC_MODE_READ_ONLY;
            pc_u32 cfg_defer_ms = PC_DEFER_DEFAULT_LATENCY_MS;
            pc_u32 cfg_ra = 0u;
            pc_u32 cfg_flush_mode = PC_FLUSH_NATIVE;
            pc_u32 cfg_write_quota = 30u;
            BOOLEAN saved_released = FALSE;
            BOOLEAN has_saved = PcLoadVolumeConfig(
                ext->volume_id,
                &cfg_bs,
                &cfg_cap,
                &cfg_mode,
                &cfg_defer_ms,
                &cfg_ra,
                &cfg_flush_mode,
                &cfg_write_quota,
                &saved_released
            );
            BOOLEAN skip_auto = saved_released ||
                (!has_saved && NT_SUCCESS(len_st) && vol_len > 0 && vol_len < PC_MIN_AUTO_CACHE_BYTES);
            if (!skip_auto) {
                PC_L1_CACHE init_cache;
                RtlZeroMemory(&init_cache, sizeof(init_cache));
                if (cfg_mode == PC_MODE_DEFER_WRITE) {
                    ext->defer_cfg.policy = PcDeferWrite;
                    ext->defer_cfg.defer_latency_ms = cfg_defer_ms;
                    pc_defer_normalize_config(&ext->defer_cfg);
                    if (!NT_SUCCESS(PcEnsureFlusherStarted(ext))) {
                        cfg_mode = PC_MODE_READ_WRITE;
                        ext->defer_cfg.policy = PcWriteThrough;
                    }
                } else {
                    ext->defer_cfg.policy = PcWriteThrough;
                }
                if (pc_l1_init(&init_cache, cfg_bs, cfg_cap) == 0) {
                    KIRQL old_irql;
                    KeAcquireSpinLock(&ext->cache_lock, &old_irql);
                    if (!ext->cache_initialized) {
                        ext->l1_cache = init_cache;
                        ext->cache_initialized = TRUE;
                        InterlockedExchange(&ext->mode, (LONG)cfg_mode);
                        InterlockedExchange(&ext->readahead_blocks, (LONG)cfg_ra);
                        InterlockedExchange(&ext->flush_mode, (LONG)cfg_flush_mode);
                        InterlockedExchange(&ext->write_quota_pct, (LONG)cfg_write_quota);
                        InterlockedExchange(&ext->enabled, 1);
                    } else {
                        pc_l1_destroy(&init_cache);
                    }
                    KeReleaseSpinLock(&ext->cache_lock, old_irql);
                }
            }
        }

        IoCompleteRequest(irp, IO_NO_INCREMENT);
        return status;
    }

    if (sp->MinorFunction == IRP_MN_REMOVE_DEVICE) {
        NTSTATUS status;

        if (ext->shutdown_registered) {
            IoUnregisterShutdownNotification(dev_obj);
            ext->shutdown_registered = FALSE;
        }

        PcStopFlusher(ext);
        PcDrainDirtyBlocks(ext, TRUE);
        pc_l2_store_close(&ext->l2_store);

        IoSkipCurrentIrpStackLocation(irp);
        status = IoCallDriver(ext->lower_dev, irp);

        if (ext->in_volume_list) {
            KIRQL list_irql;
            KeAcquireSpinLock(&g_volume_list_lock, &list_irql);
            RemoveEntryList(&ext->list_entry);
            ext->in_volume_list = FALSE;
            KeReleaseSpinLock(&g_volume_list_lock, list_irql);
        }

        if (ext->cache_initialized) {
            KIRQL old_irql;
            KeAcquireSpinLock(&ext->cache_lock, &old_irql);
            pc_l1_destroy(&ext->l1_cache);
            ext->cache_initialized = FALSE;
            KeReleaseSpinLock(&ext->cache_lock, old_irql);
        }
        IoDetachDevice(ext->lower_dev);
        IoDeleteDevice(dev_obj);
        return status;
    }

    IoSkipCurrentIrpStackLocation(irp);
    return IoCallDriver(ext->lower_dev, irp);
}

NTSTATUS PcAddDevice(PDRIVER_OBJECT drv_obj, PDEVICE_OBJECT pdo) {
    PDEVICE_OBJECT filter_dev = NULL;
    NTSTATUS status;

    status = IoCreateDevice(
        drv_obj,
        sizeof(PC_DEVICE_EXT),
        NULL,
        FILE_DEVICE_DISK,
        FILE_DEVICE_SECURE_OPEN,
        FALSE,
        &filter_dev
    );
    if (!NT_SUCCESS(status)) {
        return status;
    }

    PPC_DEVICE_EXT ext = (PPC_DEVICE_EXT)filter_dev->DeviceExtension;
    RtlZeroMemory(ext, sizeof(PC_DEVICE_EXT));
    ext->is_control_device = FALSE;
    ext->self_dev = filter_dev;
    ext->pdo = pdo;
    ext->volume_id = (pc_u32)(InterlockedIncrement(&g_next_volume_id) - 1);
    ext->enabled = 0;
    ext->mode = (LONG)PC_MODE_READ_ONLY;
    ext->defer_cfg.policy = PcWriteThrough;
    ext->defer_cfg.defer_latency_ms = PC_DEFER_DEFAULT_LATENCY_MS;
    ext->defer_cfg.dirty_high_watermark_pct = PC_DEFER_DEFAULT_WATERMARK;
    ext->defer_cfg.max_flush_batch_blocks = PC_DEFER_DEFAULT_BATCH;
    ext->flush_mode = (LONG)PC_FLUSH_NATIVE;
    ext->write_quota_pct = 30L;
    KeInitializeSpinLock(&ext->cache_lock);
    KeInitializeEvent(&ext->flush_event, SynchronizationEvent, FALSE);
    pc_l2_store_init_empty(&ext->l2_store);
    ext->cache_initialized = FALSE;

    ext->lower_dev = IoAttachDeviceToDeviceStack(filter_dev, pdo);
    if (ext->lower_dev == NULL) {
        if (ext->cache_initialized) {
            pc_l1_destroy(&ext->l1_cache);
        }
        IoDeleteDevice(filter_dev);
        return STATUS_NO_SUCH_DEVICE;
    }

    filter_dev->Flags |= ext->lower_dev->Flags & (DO_BUFFERED_IO | DO_DIRECT_IO | DO_POWER_PAGABLE);
    filter_dev->DeviceType = ext->lower_dev->DeviceType;
    filter_dev->Characteristics = ext->lower_dev->Characteristics;

    if (NT_SUCCESS(IoRegisterShutdownNotification(filter_dev))) {
        ext->shutdown_registered = TRUE;
    }

    {
        KIRQL list_irql;
        KeAcquireSpinLock(&g_volume_list_lock, &list_irql);
        InsertTailList(&g_volume_list, &ext->list_entry);
        ext->in_volume_list = TRUE;
        KeReleaseSpinLock(&g_volume_list_lock, list_irql);
    }

    filter_dev->Flags &= ~DO_DEVICE_INITIALIZING;

    return STATUS_SUCCESS;
}

VOID PcUnload(PDRIVER_OBJECT drv_obj) {
    UNICODE_STRING dos_name;
    UNREFERENCED_PARAMETER(drv_obj);

    RtlInitUnicodeString(&dos_name, PC_DOS_DEVICE_NAME);
    IoDeleteSymbolicLink(&dos_name);
    PcSetDirtyBootFlag(0u);
    if (g_ctl_device != NULL) {
        IoDeleteDevice(g_ctl_device);
        g_ctl_device = NULL;
    }
}

NTSTATUS DriverEntry(PDRIVER_OBJECT drv_obj, PUNICODE_STRING reg_path) {
    UNICODE_STRING dev_name;
    UNICODE_STRING dos_name;
    NTSTATUS status;
    UNREFERENCED_PARAMETER(reg_path);

    InitializeListHead(&g_volume_list);
    KeInitializeSpinLock(&g_volume_list_lock);
    g_dirty_boot_detected = PcCheckAndArmDirtyBoot();

    for (ULONG i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; ++i) {
        drv_obj->MajorFunction[i] = PcDispatchPassThrough;
    }
    drv_obj->MajorFunction[IRP_MJ_CREATE] = PcDispatchCreateClose;
    drv_obj->MajorFunction[IRP_MJ_CLOSE] = PcDispatchCreateClose;
    drv_obj->MajorFunction[IRP_MJ_READ] = PcDispatchRead;
    drv_obj->MajorFunction[IRP_MJ_WRITE] = PcDispatchWrite;
    drv_obj->MajorFunction[IRP_MJ_FLUSH_BUFFERS] = PcDispatchFlushBuffers;
    drv_obj->MajorFunction[IRP_MJ_SHUTDOWN] = PcDispatchShutdown;
    drv_obj->MajorFunction[IRP_MJ_DEVICE_CONTROL] = PcDispatchDeviceControl;
    drv_obj->MajorFunction[IRP_MJ_PNP] = PcDispatchPnp;
    drv_obj->MajorFunction[IRP_MJ_POWER] = PcDispatchPower;
    drv_obj->DriverExtension->AddDevice = PcAddDevice;
    drv_obj->DriverUnload = PcUnload;

    RtlInitUnicodeString(&dev_name, PC_DEVICE_NAME);
    RtlInitUnicodeString(&dos_name, PC_DOS_DEVICE_NAME);

    status = IoCreateDevice(
        drv_obj,
        sizeof(PC_DEVICE_EXT),
        &dev_name,
        FILE_DEVICE_UNKNOWN,
        FILE_DEVICE_SECURE_OPEN,
        FALSE,
        &g_ctl_device
    );
    if (!NT_SUCCESS(status)) {
        return status;
    }

    PPC_DEVICE_EXT ext = (PPC_DEVICE_EXT)g_ctl_device->DeviceExtension;
    RtlZeroMemory(ext, sizeof(PC_DEVICE_EXT));
    ext->is_control_device = TRUE;
    ext->self_dev = g_ctl_device;
    g_ctl_device->Flags &= ~DO_DEVICE_INITIALIZING;

    status = IoCreateSymbolicLink(&dos_name, &dev_name);
    if (!NT_SUCCESS(status)) {
        IoDeleteDevice(g_ctl_device);
        g_ctl_device = NULL;
        return status;
    }

    return STATUS_SUCCESS;
}
