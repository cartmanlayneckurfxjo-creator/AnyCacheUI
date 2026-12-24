#pragma once

#ifdef _KERNEL_MODE
#include <ntddk.h>
typedef ULONG pc_u32;
typedef ULONGLONG pc_u64;
typedef WCHAR pc_wchar;
#else
#include <stdint.h>
#include <wchar.h>
typedef uint32_t pc_u32;
typedef uint64_t pc_u64;
typedef wchar_t pc_wchar;
#ifndef CTL_CODE
#define FILE_DEVICE_UNKNOWN 0x00000022
#define METHOD_BUFFERED 0
#define FILE_ANY_ACCESS 0
#define CTL_CODE(DeviceType, Function, Method, Access) \
    (((DeviceType) << 16) | ((Access) << 14) | ((Function) << 2) | (Method))
#endif
#endif

#define PC_DEVICE_NAME       L"\\Device\\PrimoCacheCloneCtl"
#define PC_DOS_DEVICE_NAME   L"\\DosDevices\\PrimoCacheCloneCtl"
#define PC_WIN32_PATH        L"\\\\.\\PrimoCacheCloneCtl"

#define PC_POOL_TAG          'cCoP'
#define PC_MAX_VOLUMES       32u
#define PC_MAX_L2_PATH       260u
#define PC_MAX_DUMP_ENTRIES  512u
#define PC_MAX_EXCLUDES      64u

#define PC_MODE_READ_ONLY    0u
#define PC_MODE_READ_WRITE   1u /* Write-Through: immediate disk write + L1 populate on success */
#define PC_MODE_DEFER_WRITE  2u /* M5 Write-Back: buffered in L1, flushed by worker thread */

#define PC_FLUSH_NATIVE      0u /* Burst flush due dirty blocks */
#define PC_FLUSH_AVERAGING   1u /* Smooth small-batch flush to avoid stalls */

#define IOCTL_PC_GET_STATS     CTL_CODE(FILE_DEVICE_UNKNOWN, 0x800, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_PC_RESET_STATS   CTL_CODE(FILE_DEVICE_UNKNOWN, 0x801, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_PC_FLUSH_CACHE   CTL_CODE(FILE_DEVICE_UNKNOWN, 0x802, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_PC_LIST_VOLUMES  CTL_CODE(FILE_DEVICE_UNKNOWN, 0x803, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_PC_SET_ENABLED   CTL_CODE(FILE_DEVICE_UNKNOWN, 0x804, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_PC_CONFIGURE     CTL_CODE(FILE_DEVICE_UNKNOWN, 0x805, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_PC_ATTACH_L2     CTL_CODE(FILE_DEVICE_UNKNOWN, 0x806, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_PC_DETACH_L2     CTL_CODE(FILE_DEVICE_UNKNOWN, 0x807, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_PC_DUMP_L1_INDEX CTL_CODE(FILE_DEVICE_UNKNOWN, 0x808, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_PC_SET_READAHEAD CTL_CODE(FILE_DEVICE_UNKNOWN, 0x809, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_PC_SET_EXCLUDES  CTL_CODE(FILE_DEVICE_UNKNOWN, 0x80A, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_PC_RELEASE_L1    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x80B, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_PC_FLUSH_DIRTY   CTL_CODE(FILE_DEVICE_UNKNOWN, 0x80C, METHOD_BUFFERED, FILE_ANY_ACCESS)

typedef struct _PC_CACHE_STATS {
    pc_u64 read_requests;
    pc_u64 write_requests;
    pc_u64 l1_read_hits;
    pc_u64 read_misses;
    pc_u64 write_invalidations;
    pc_u64 trim_invalidations;
    pc_u64 evictions;
    pc_u64 valid_blocks;
    pc_u64 capacity_blocks;
    pc_u32 block_size;
    pc_u32 reserved;
    /* M4 L2 telemetry */
    pc_u64 l2_read_hits;
    pc_u64 l2_demotions;
    pc_u64 l2_valid_blocks;
    pc_u64 l2_capacity_blocks;
    /* M5 Defer-Write telemetry */
    pc_u64 dirty_blocks;
    pc_u64 deferred_flushes;
    pc_u32 l2_attached;
    pc_u32 defer_latency_ms;
    /* v0.6.1.0: TBW wear savings (dirty overwrites absorbed in L1 before flush) */
    pc_u64 coalesced_write_blocks;
} PC_CACHE_STATS, *PPC_CACHE_STATS;

typedef struct _PC_VOLUME_INFO {
    pc_u32 volume_id;
    pc_u32 enabled;
    pc_u32 mode;         /* PC_MODE_READ_ONLY / PC_MODE_READ_WRITE / PC_MODE_DEFER_WRITE */
    pc_u32 drive_letter; /* v0.7.0.0: ASCII/Unicode uppercase letter ('C', 'D', ...) or 0 */
    PC_CACHE_STATS stats;
} PC_VOLUME_INFO, *PPC_VOLUME_INFO;

typedef struct _PC_VOLUME_LIST {
    pc_u32 count;
    pc_u32 fail_safe_triggered; /* v0.7.0.0: 1 if Defer-Write rolled back on dirty boot */
    PC_VOLUME_INFO volumes[PC_MAX_VOLUMES];
} PC_VOLUME_LIST, *PPC_VOLUME_LIST;

typedef struct _PC_ENABLE_REQUEST {
    pc_u32 volume_id; /* 0xFFFFFFFF = all volumes */
    pc_u32 enabled;   /* 0 = paused/bypass, 1 = active */
} PC_ENABLE_REQUEST, *PPC_ENABLE_REQUEST;

typedef struct _PC_CONFIG_REQUEST {
    pc_u32 volume_id;              /* 0xFFFFFFFF = all volumes */
    pc_u32 block_size;             /* 4096 .. 524288 (power of two) */
    pc_u32 l1_size_mb;             /* 4 .. 4096 MB */
    pc_u32 mode;                   /* PC_MODE_READ_ONLY / PC_MODE_READ_WRITE / PC_MODE_DEFER_WRITE */
    pc_u32 defer_latency_ms;       /* M5: 100 .. 60000 ms (0 = default 2000 ms) */
    pc_u32 acknowledge_defer_risk; /* M5: must be 1 to enable PC_MODE_DEFER_WRITE */
    pc_u32 flush_mode;             /* v0.8.0.0: PC_FLUSH_NATIVE / PC_FLUSH_AVERAGING */
    pc_u32 write_quota_pct;        /* v0.8.0.0: 0 = 100% (unlimited), else 10..100 */
} PC_CONFIG_REQUEST, *PPC_CONFIG_REQUEST;

/* v0.8.0.0: Drain dirty blocks without invalidating clean L1 read cache */
typedef struct _PC_FLUSH_DIRTY_REQUEST {
    pc_u32 volume_id;              /* 0xFFFFFFFF = all volumes */
    pc_u32 reserved;
} PC_FLUSH_DIRTY_REQUEST, *PPC_FLUSH_DIRTY_REQUEST;

typedef struct _PC_L2_ATTACH_REQUEST {
    pc_u32 volume_id;
    pc_u32 capacity_mb;            /* 4 .. 16384 MB */
    pc_wchar path[PC_MAX_L2_PATH]; /* NT path, e.g. L"\\??\\E:\\l2_cache.bin" */
} PC_L2_ATTACH_REQUEST, *PPC_L2_ATTACH_REQUEST;

typedef struct _PC_L2_DETACH_REQUEST {
    pc_u32 volume_id;              /* 0xFFFFFFFF = all volumes */
    pc_u32 reserved;
} PC_L2_DETACH_REQUEST, *PPC_L2_DETACH_REQUEST;

/* v0.4.0.0: Cache Explorer dump */
typedef struct _PC_DUMP_ENTRY {
    pc_u64 block_id;
    pc_u32 flags;                  /* bit0=referenced, bit1=dirty, bit2=in_flight */
    pc_u32 reserved;
} PC_DUMP_ENTRY, *PPC_DUMP_ENTRY;

typedef struct _PC_DUMP_RESPONSE {
    pc_u32 volume_id;
    pc_u32 block_size;
    pc_u32 total_valid;
    pc_u32 returned_count;
    PC_DUMP_ENTRY entries[PC_MAX_DUMP_ENTRIES];
} PC_DUMP_RESPONSE, *PPC_DUMP_RESPONSE;

typedef struct _PC_DUMP_REQUEST {
    pc_u32 volume_id;
    pc_u32 reserved;
} PC_DUMP_REQUEST, *PPC_DUMP_REQUEST;

/* v0.4.0.0: Streaming Read-Ahead (TorrServe-style sequential prefetch) */
typedef struct _PC_READAHEAD_REQUEST {
    pc_u32 volume_id;              /* 0xFFFFFFFF = all volumes */
    pc_u32 blocks;                 /* 0 = disabled, 1..16 blocks ahead */
} PC_READAHEAD_REQUEST, *PPC_READAHEAD_REQUEST;

/* v0.4.0.0: LBA Exclude Blacklist (e.g. skip *.mp3 / *.mp4 clusters) */
typedef struct _PC_EXCLUDE_RANGE {
    pc_u64 offset;
    pc_u64 length;
} PC_EXCLUDE_RANGE, *PPC_EXCLUDE_RANGE;

typedef struct _PC_EXCLUDES_REQUEST {
    pc_u32 volume_id;              /* 0xFFFFFFFF = all volumes */
    pc_u32 count;                  /* 0..PC_MAX_EXCLUDES */
    PC_EXCLUDE_RANGE ranges[PC_MAX_EXCLUDES];
} PC_EXCLUDES_REQUEST, *PPC_EXCLUDES_REQUEST;
