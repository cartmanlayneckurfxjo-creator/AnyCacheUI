# Benchmark & Status Report — PrimoCache Clone (Windows 10 x64)

Date: 2026-12-22  
Environment: VirtualBox VM, Windows 10 Pro x64 (`10.0.19041.572`), `testsigning on`, driver `primocache_filter_v2.sys` (`0.2.0.0`).

## Verified Results (64 MB Direct Read, `FILE_FLAG_NO_BUFFERING`, 512 KB buffer)

| Pass | Throughput (MB/s) | Source | Speedup vs Cold |
| --- | ---: | --- | ---: |
| 1 | 252.7 | Cold read from virtual disk (populates L1) | 1.0x |
| 2 | 1372.9 | L1 RAM cache hit | **5.4x** |
| 3 | 1361.5 | L1 RAM cache hit | **5.4x** |
| 4 | 1416.4 | L1 RAM cache hit | **5.6x** |
| 5 | 991.7 | L1 RAM cache hit | **3.9x** |

## Implemented Milestones
- **M0 (`spec.md`)**: Clean-room specification, invariants, and roadmap.
- **M1–M2 (`engine/`)**: User-mode Rust cache engine (`Lru`, `Clock`, `TwoQ`, `ReadOnly`/`WriteOnly`/`ReadWrite`, `WriteThrough`/`DeferWrite`, TRIM, persistent `PCL2CACH` L2 file with CRC32 recovery, `FileDevice`). Verified by 10/10 tests (15 differential matrices).
- **M3–M3.5 (`driver/`, `0.2.0.0`)**: Signed Windows 10 x64 WDM Volume Upper Filter driver:
  - Per-volume L1 RAM cache (`Clock` eviction, zero dynamic allocation on hot paths).
  - Multi-block aligned read fast path (up to 128 blocks / 512 KB per IRP).
  - Range-based TRIM invalidation (`DEVICE_MANAGE_DATA_SET_ATTRIBUTES`).
  - Safe `ReadWrite (Write-Through)` mode (invalidates before write, populates L1 only after successful lower-device write completion).
  - Runtime reconfiguration (`IOCTL_PC_CONFIGURE`: L1 size `4–4096 MB`, block size `4–512 KB`, mode `ReadOnly`/`ReadWrite`).
  - C unit tests (`test_l1_cache.exe`, `test_l2_store.exe`) and `infverif` clean (`INF is VALID`).
- **Control Plane (`gui/`, `driver/tools/`)**:
  - `PrimoCacheCloneUI.exe` — Russian WinForms dashboard (live volumes, `SSD/HDD/USB` + FS detection via `StorageDeviceSeekPenaltyProperty`, Hit Rate %, 60s scrolling chart, `Pause/Resume`, `Flush`, `Reset`, `Настроить L1…`).
  - `pcctl.exe` — CLI tool (`stats`, `reset`, `flush`, `help`).

## Next Steps (M4 & M5 in Isolated VM)
- **M4 (L2 SSD Tier)**: Attach a second small virtual disk (`.vdi`) to the VM, open it as a raw target using the already-tested `PCL2CACH` header/CRC32 format (`driver/src/l2_store.c`), and demote evicted clean L1 blocks to L2.
- **M5 (Defer-Write / Write-Back)**: Add a background `PsCreateSystemThread` flusher implementing `driver/src/defer_write.h` strictly on a **secondary test volume** (never on `C:` until stress-tested with flush/shutdown/power barriers).
