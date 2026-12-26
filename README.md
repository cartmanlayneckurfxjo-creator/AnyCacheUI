# AnyCache (`v0.8.0.0`)

Clean-room, personal-use Windows block-level storage cache inspired by PrimoCache — **no** disassembly or decompilation of proprietary binaries.

> **Safety Warning:** Never install `driver/primocache_filter.inf` on your main host OS without a backup. Test kernel changes only inside an isolated VirtualBox VM (with a snapshot and `bcdedit /set testsigning on`) or a dedicated test Windows SSD. Never enable `Defer-Write` on `C:`, never place an L2 cache file on the same filtered volume or a USB flash drive, and do not combine `AnyCache` with Crucial Momentum Cache / Samsung RAPID on the same disk.

## Features

- **`driver/` (`v0.8.0.0`)** — Windows 10 x64 WDM Volume Upper Filter kernel driver:
  - Per-volume **L1 RAM cache** (`Clock` eviction, zero dynamic allocation on hot path)
  - Auto-skip of hidden/service partitions `< 1 GiB` (`0 MB RAM`) after `IRP_MN_START_DEVICE`
  - **1 MiB** aligned read/write fast path (`PC_MAX_CACHED_IRP_BLOCKS = 256` at 4 KB blocks)
  - Modes: `ReadOnly`, `ReadWrite` (Write-Through), `Defer-Write` (Write-Back, gated by `acknowledge_defer_risk == 1`)
  - **`Averaging` flush mode** (`PC_FLUSH_NATIVE` / `PC_FLUSH_AVERAGING`) & **L1 write quota** (`30%` / `50%` / `70%` / `100%`)
  - **`Flush Dirty`** (`IOCTL_PC_FLUSH_DIRTY`, `0x80C`) — drains dirty blocks while keeping clean read cache warm
  - **`Release L1`** (`IOCTL_PC_RELEASE_L1`, `0x80B`) — frees RAM back to `0 MB` cleanly
  - **Persistent `PCL2CACH` L2 cache** (`IOCTL_PC_ATTACH_L2` / `IOCTL_PC_DETACH_L2`, auto-reattached from registry)
  - **DirtyBoot Fail-Safe** — rolls `Defer-Write` back to safe `ReadWrite (Write-Through)` after an unclean shutdown
  - **`TBW` wear-savings counter** (`coalesced_write_blocks`)
  - **Streaming Read-Ahead** (`0–16` blocks), **LBA Blacklist** (up to `64` ranges), **Cache Explorer dump** (`512` entries)
  - **Per-volume DOS drive letter resolution** (`C:`, `D:`, ...) & registry persistence
- **`driver/tools/pcctl.c`** — CLI utility (`stats`, `reset`, `flush`, `flush-dirty`, `l2-attach`, `l2-detach`).
- **`gui/PrimoCacheCloneUI.cs`** — **AnyCache** dark Argus-inspired WinForms desktop UI (.NET Framework 4.x, `csc.exe`, zero external dependencies):
  - **RU / EN language toggle** in the custom dark title bar (persisted in `settings.txt`)
  - Borderless dark title bar with Pin (`TopMost`), Minimize to Tray, Maximize/Restore, Close, and resize edges
  - Thin rounded dark scrollbar (`DarkSlimScrollHost`) + native dark scrollbars on tables
  - 5 KPI sparkline cards with gradient fills, owner-drawn hover tables, NTFS Cache Explorer
  - Multi-folder **Prefetch** with max file size threshold (`MB`), **LBA Blacklist** scanner
  - **Battery Guard** (auto `Flush Dirty` + revert `Defer-Write` on AC unplug or battery `< 20%`)
  - **Prefetch at Boot** (`--prefetch --minimized` via `HKCU\...\Run`)
  - **SSD ReTrim** button (`Optimize-Volume -DriveLetter <X> -ReTrim`)
- **`engine/`** — User-mode Rust prototype (`std`-only, zero external crates).

## Возможности (RU)

- Блочный кэш уровня ядра для Windows 10 x64 (`L1 RAM` + опциональный `L2` на отдельном SSD).
- Режимы `ReadOnly`, `ReadWrite (Write-Through)`, `Defer-Write (Write-Back)` с защитой `DirtyBoot Fail-Safe`.
- Плавный сброс `Averaging`, квота записи L1 (`30–100%`), `Flush Dirty` без очистки кэша чтения, освобождение RAM в `0 МБ`.
- Интерфейс **AnyCache** в темном стиле Argus с переключением языка **`RU / EN`**, треем, картой кэша NTFS, прогревом папок (`Prefetch`), исключением по расширениям и размеру (`LBA Blacklist`), `Battery Guard`, авто-прогревом при старте и кнопкой **`SSD ReTrim`**.

## Docs

- [spec.md](spec.md) — Architecture, modes, invariants, roadmap (M0–M6)
- [BENCHMARK_REPORT.md](BENCHMARK_REPORT.md) — Live Windows 10 VM benchmark results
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

# Kernel driver (VS 2019 BuildTools + WDK 10.0.19041.0)
.\driver\build_driver.ps1 -Config Release
.\driver\sign_and_verify.ps1

# WinForms GUI (.NET Framework 4.x)
& 'C:\Windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe' /nologo /target:winexe /optimize+ /win32icon:gui\app.ico /out:driver\build\PrimoCacheCloneUI.exe gui\PrimoCacheCloneUI.cs /r:System.dll /r:System.Drawing.dll /r:System.Windows.Forms.dll

# Portable & Setup ZIP archives into D:\pc_test\
.\installer\build_packages.ps1
```
