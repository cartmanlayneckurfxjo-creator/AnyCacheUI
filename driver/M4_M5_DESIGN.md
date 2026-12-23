# M4 (L2 SSD) and M5 (Defer-Write) Design Notes

This document bridges the verified Rust prototype (`engine/`) and the C kernel driver (`driver/`).

## M4: Persistent L2 Tier (`src/l2_store.h`)
- **On-disk format**: identical to `engine/src/l2.rs` (`PCL2CACH`, version `1`, 64-byte header, IEEE CRC32, `clean_shutdown` flag, `generation`).
- **Kernel target**: dedicated raw SSD/NVMe partition opened via `ZwCreateFile` / `IoGetDeviceObjectPointer` with non-cached aligned I/O.
- **Safety**: L2 is strictly **clean-only** in M4. On unclean shutdown, wrong geometry, or CRC mismatch, discard the index and start empty.
- **Invalidation**: every `IRP_MJ_WRITE` and `IOCTL_STORAGE_MANAGE_DATA_SET_ATTRIBUTES` (TRIM) invalidates overlapping L2 entries before completing.

## M5: Defer-Write (`src/defer_write.h`)
- **Disabled by default** in M3 (`ReadOnly`). Enable only in an isolated VM after M3 and M4 pass verification.
- **Triggers** (matching `engine/src/cache.rs`):
  1. Dirty block age >= `defer_latency_ms`
  2. Dirty ratio >= `dirty_high_watermark_pct`
  3. Explicit `IOCTL_PC_FLUSH_CACHE` / `IRP_MJ_FLUSH_BUFFERS`
  4. `IRP_MJ_SHUTDOWN` / `IRP_MJ_POWER` (sleep/hibernate) / `IRP_MN_REMOVE_DEVICE`
- **Threading**: background flusher thread at `PASSIVE_LEVEL` drains dirty blocks in ascending `block_id` order to reduce random seek/write amplification.
- **Crash recovery**: until write-ahead journaling is added, sudden power loss during `DeferWrite` can lose un-flushed writes; document clearly in UI/CLI before enabling.
