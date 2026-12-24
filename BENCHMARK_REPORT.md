# Benchmark & Status Report — PrimoCache Clone (Windows 10 x64)

Environment: VirtualBox VM, Windows 10 Pro x64 (`10.0.19041.572`), `testsigning on`.

## 1. Live VM CrystalDiskMark Results (`v0.5.1.0` – `v0.6.2.0`)

### A. L1 RAM Read (`C:`, `64 MiB`, `L1 = 128 MB`, `4 KB` block, `ReadWrite WT`, `v0.5.1.0`)
| Test | Read (MB/s) | Before `PC_MAX_CACHED_IRP_BLOCKS=256` | Speedup |
| --- | ---: | ---: | ---: |
| `SEQ1M Q8T1` | **6533.10** | 102.89 | **63.5x** |
| `SEQ1M Q1T1` | **8877.58** | 105.44 | **84.2x** |
| `RND4K Q32T1` | **1218.93** | 0.76 (16 KB block) | **>1600x** |
| `RND4K Q1T1` | **1307.83** | 0.29 (16 KB block) | **>4500x** |

Hit rate: **`100.0%`** (`64 885 718` hits).

### B. M5 `Defer-Write` + TBW Wear Savings under `Driver Verifier` (`D:`, `64 MiB`, `3 passes`, `v0.6.1.0`)
`verifier /standard /driver primocache_filter_v8.sys` (`0x001209bb` — Special Pool, Force IRQL, Pool Tracking, I/O Verification, Deadlock Detection, DMA, Security, DDI Compliance): **0 BSOD**.

| Test | Read (MB/s) | Write (MB/s) |
| --- | ---: | ---: |
| `SEQ1M Q8T1` | **3213.75** | **3395.30** |
| `SEQ1M Q1T1` | **3917.73** | **3386.55** |
| `RND4K Q32T1` | **57.29** | **56.93** |
| `RND4K Q1T1` | **57.16** | **54.18** |

- Coalesced TBW wear savings: **`225 705.4 MB` (~220 GB)** absorbed in L1 RAM before hitting disk.
- Clean drain: `Dirty / Flush: 0 / 136309`, `100.0%` hit rate.

### C. M4 Persistent L2 Active (`C:`, `L1 = 128 MB` + `L2 = 256 MB` at `D:\l2_cache.bin`, `v0.6.2.0`)
| Test | Read (MB/s) | Write (MB/s) |
| --- | ---: | ---: |
| `SEQ1M Q8T1` | **4787.63** | **1524.81** |
| `SEQ1M Q1T1` | **6231.14** | **1189.59** |
| `RND4K Q32T1` | **142.52** | **49.56** |
| `RND4K Q1T1` | **142.69** | **25.43** |

Hit rate: **`100.0%`** (`41 123 958` hits), `L2 ON (0/256 MB)`, **0 BSOD**.

### D. Earlier Baseline (`v0.2.0.0`, 64 MB Direct Read, `FILE_FLAG_NO_BUFFERING`, 512 KB buffer)
| Pass | Throughput (MB/s) | Source | Speedup vs Cold |
| --- | ---: | --- | ---: |
| 1 | 252.7 | Cold read from virtual disk | 1.0x |
| 2 | 1372.9 | L1 RAM cache hit | **5.4x** |
| 3 | 1361.5 | L1 RAM cache hit | **5.4x** |
| 4 | 1416.4 | L1 RAM cache hit | **5.6x** |
| 5 | 991.7 | L1 RAM cache hit | **3.9x** |

## 2. Implemented Milestones (`v0.7.0.0`)
- **M0 (`spec.md`)**: Clean-room specification, invariants, and roadmap.
- **M1–M2 (`engine/`)**: User-mode Rust cache engine (`10/10` tests).
- **M3–M3.5 (`driver/`)**: WDM Volume Upper Filter, `Clock` eviction, `1 MiB` fast path, TRIM invalidation, auto-skip `< 1 GiB` service partitions (`0 MB RAM`), manual opt-in via `IOCTL_PC_CONFIGURE`, full RAM release (`IOCTL_PC_RELEASE_L1`, `0 MB`).
- **M4 (`driver/src/l2_store.c`)**: Persistent clean-only L2 (`PCL2CACH`, IEEE CRC32), registry auto-attach on boot.
- **M5 (`driver/src/defer_write.c`)**: Background `Defer-Write` flusher, `FLUSH`/`SHUTDOWN`/`POWER`/`REMOVE` barriers, TBW wear-savings counter (`coalesced_write_blocks`).
- **Reliability & UX (`v0.6.0.0`–`v0.7.0.0`)**: Per-volume registry persistence (`Parameters\Vol_<id>`), `DirtyBoot` fail-safe rollback to `ReadWrite WT` with GUI warning, DOS drive letter labels (`Том 1 (C:)`, `Том 3 (D:)`) via `IoVolumeDeviceToDosName`, dark OwnerDraw Russian WinForms GUI with System Tray, NTFS Cache Explorer, multi-folder Prefetch, Read-Ahead, and LBA Blacklist.
