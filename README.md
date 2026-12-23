# PrimoCache Clone

Clean-room, personal-use Windows block-level storage cache inspired by PrimoCache (no disassembly or decompilation of proprietary binaries).

> **Safety Warning:** Never install `driver/primocache_filter.inf` on your host OS. Test kernel changes only inside an isolated VirtualBox VM with a snapshot and `bcdedit /set testsigning on`. Never enable `Defer-Write` on `C:` or place an L2 cache file on the same filtered volume or a USB flash drive.

## Components

- **`engine/`** — User-mode Rust prototype (`std`-only, zero external crates). Implements `Lru`, `Clock`, and `TwoQ` policies, `ReadOnly` / `WriteOnly` / `ReadWrite`, `WriteThrough` / `DeferWrite`, TRIM invalidation, and persistent `PCL2CACH` L2 with IEEE CRC32.
- **`driver/`** — Windows 10 x64 WDM Volume Upper Filter kernel driver (`v0.5.0.0`):
  - Per-volume L1 RAM cache (`Clock` eviction, zero dynamic allocation on hot path)
  - Auto-skip of hidden/service partitions `< 1 GiB` (0 MB RAM) after `IRP_MN_START_DEVICE`
  - Multi-block aligned read fast path (up to 128 blocks / 512 KiB)
  - Range-based TRIM invalidation
  - Modes: `ReadOnly`, `ReadWrite` (Write-Through), `Defer-Write` (M5 Write-Back, gated by `acknowledge_defer_risk == 1`)
  - Persistent clean-only L2 cache (`PCL2CACH`, `IOCTL_PC_ATTACH_L2` / `IOCTL_PC_DETACH_L2`)
  - Streaming Read-Ahead (`IOCTL_PC_SET_READAHEAD`, 0–16 blocks)
  - LBA Blacklist (`IOCTL_PC_SET_EXCLUDES`, up to 64 ranges)
  - Cache Explorer index dump (`IOCTL_PC_DUMP_L1_INDEX`, up to 512 entries)
- **`driver/tools/pcctl.c`** — CLI control utility (`stats`, `reset`, `flush`, `l2-attach`, `l2-detach`).
- **`gui/PrimoCacheCloneUI.cs`** — Dark Russian WinForms desktop UI (.NET Framework 4.x, `csc.exe`, zero external dependencies) with System Tray, KPI sparklines, owner-drawn tables, NTFS Cache Explorer, multi-folder Prefetch, Read-Ahead slider, and LBA Blacklist scanner.

## Docs

- [spec.md](spec.md) — Architecture, modes, invariants, roadmap (M0–M6)
- [BENCHMARK_REPORT.md](BENCHMARK_REPORT.md) — Live Windows 10 VM benchmark results (5.4x–5.6x direct read speedup)
- [driver/README.md](driver/README.md) — Driver build & VM test-signing instructions
- [driver/M4_M5_DESIGN.md](driver/M4_M5_DESIGN.md) — M4 L2 (`PCL2CACH`) and M5 Defer-Write design contract
- [HANDOFF.md](HANDOFF.md) — Current project status and build commands

## Quick Build & Test

```powershell
# Rust prototype tests
cargo test --manifest-path engine/Cargo.toml

# C unit tests & pcctl CLI
gcc -Wall -Wextra -std=c11 driver/src/l1_cache.c driver/tests/test_l1_cache.c -o driver/tests/test_l1_cache.exe
gcc -Wall -Wextra -std=c11 driver/src/l2_store.c driver/tests/test_l2_store.c -o driver/tests/test_l2_store.exe
gcc -Wall -Wextra -std=c11 driver/src/defer_write.c driver/tests/test_defer_write.c -o driver/tests/test_defer_write.exe
gcc -Wall -Wextra -std=c11 driver/tools/pcctl.c -o driver/build/pcctl.exe

# Kernel driver (requires VS 2019 BuildTools + WDK 10.0.19041.0)
.\driver\build_driver.ps1 -Config Release
.\driver\sign_and_verify.ps1

# WinForms GUI (.NET Framework 4.x)
& 'C:\Windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe' /nologo /target:winexe /optimize+ /win32icon:gui\app.ico /out:driver\build\PrimoCacheCloneUI.exe gui\PrimoCacheCloneUI.cs /r:System.dll /r:System.Drawing.dll /r:System.Windows.Forms.dll
```
