# Handoff — PrimoCache Clone

## 1. Project Overview & References
Clean-room, personal-use Windows block-level storage cache analog of PrimoCache (no disassembly/decompilation of proprietary software).

Existing docs (not duplicated here):
- `spec.md` — architecture, modes, invariants, roadmap (M0–M6)
- `BENCHMARK_REPORT.md` — verified Windows 10 VM benchmark results (M3.5 `0.2.0.0`, 5.4x–5.6x direct read speedup)
- `driver/README.md` — driver build & VM test-signing workflow
- `driver/M4_M5_DESIGN.md` — M4 L2 (`PCL2CACH`) and M5 Defer-Write design contract

## 2. Current State (2026-12-23, v0.4.0.0)

### Rust User-Mode Prototype (`engine/`)
- Complete (M1–M2): `Lru`, `Clock`, `TwoQ`; `ReadOnly`, `WriteOnly`, `ReadWrite`; `WriteThrough`, `DeferWrite`; TRIM; persistent `PCL2CACH` L2 with IEEE CRC32; `FileDevice`.
- Tests: 10/10 `cargo test` passing (`std` only, zero external crates).

### Windows Kernel Driver (`driver/`, v0.4.0.0)
- Built cleanly with **0 errors, 0 warnings** (`/W4 /kernel`, WDK `10.0.19041.5738` + VS 2019 BuildTools).
- INF valid (`infverif.exe`, `DriverVer = 12/23/2026,0.4.0.0`).
- Signed with self-signed test cert `CN=PrimoCacheCloneTest` (SHA1 `E47E1288424DA26C8A6451D30293BF776EA59995`).
- Key files:
  - `driver/include/pc_ioctl.h` — shared kernel/user-mode IOCTL contract (`0x800`–`0x80A`)
  - `driver/src/driver.c` — WDM Volume Upper Filter driver
  - `driver/src/l1_cache.{h,c}` — L1 RAM cache (`Clock`, `dirty` slots, `write_seq`, L2 victim export, `pc_l1_dump_entries`)
  - `driver/src/l2_store.{h,c}` — IEEE CRC32, `PCL2CACH` header/index helpers, kernel `ZwCreateFile`/`ZwReadFile`/`ZwWriteFile` runtime (`PASSIVE_LEVEL`, `KMUTEX`, LRU)
  - `driver/src/defer_write.{h,c}` — Defer-Write config normalization, watermark, due-latency helpers
  - `driver/primocache_filter.inf`, `driver/build_driver.ps1`, `driver/sign_and_verify.ps1`, `driver/tools/pcctl.c`
- Implemented features:
  - Per-volume L1 RAM cache (default `32 MiB`, `4 KB` blocks, `Clock` eviction)
  - Multi-block aligned read fast path (up to 128 blocks / 512 KB per IRP)
  - Range-based TRIM invalidation (`DEVICE_MANAGE_DATA_SET_ATTRIBUTES`)
  - Modes: `ReadOnly`, `ReadWrite` (Write-Through), `Defer-Write` (M5 Write-Back gated by `acknowledge_defer_risk == 1`, background `PsCreateSystemThread` flusher, `IRP_MJ_FLUSH_BUFFERS` / `IRP_MJ_SHUTDOWN` / `IRP_MJ_POWER` / `IRP_MN_REMOVE_DEVICE` barriers)
  - Runtime reconfigure (`IOCTL_PC_CONFIGURE`: L1 `4–4096 MB`, block `4–512 KB`, mode, defer latency)
  - Persistent clean-only L2 (`IOCTL_PC_ATTACH_L2` / `IOCTL_PC_DETACH_L2`)
  - Cache Explorer dump (`IOCTL_PC_DUMP_L1_INDEX`, up to 512 entries)
  - Streaming Read-Ahead (`IOCTL_PC_SET_READAHEAD`, 0–16 blocks ahead)
  - LBA Blacklist (`IOCTL_PC_SET_EXCLUDES`, up to 64 ranges)
- C unit tests passing under `gcc -Wall -Wextra -std=c11`:
  - `driver/tests/test_l1_cache.c`
  - `driver/tests/test_l2_store.c`
  - `driver/tests/test_defer_write.c`

### Desktop UI (`gui/PrimoCacheCloneUI.cs` + `gui/app.ico`)
- Argus-inspired dark WinForms app (.NET Framework 4.x via `csc.exe`, zero external runtime dependencies in Windows 10 VM).
- Russian UI, embedded `gui/app.ico`, System Tray (`NotifyIcon` minimize/close-to-tray, live Hit Rate tooltip, context menu).
- 5 KPI sparkline cards (`Попадания L1`, `Занято L1 RAM`, `L2 / Dirty`, `Чтение`, `Запись`).
- Top bar with fixed `DockStyle.Right` action buttons (`Пауза`, `Настроить L1…`, `В трей`) so buttons stay visible when maximized.
- Right inspector panel (`AutoScroll = true`) with dismissible tips, stats, drives, and buttons (`Настроить L1 / Режим…`, `Подкл. L2…`, `Откл. L2`, `Сбросить кэш`, `Сброс стат.`).
- Double-click on a volume row opens `ConfigDialog`.
- Cache Explorer tab: real colored legend swatches, heatmap (512 blocks), and NTFS filename resolver (`FSCTL_LOOKUP_STREAM_FROM_CLUSTER`, up to 128 blocks).
- Prefetch / Stream tab: multi-folder `ListBox` (`prefetch_folders.txt`, `+ Добавить…`, `Убрать`, `Очистить`, `Прогреть все`, `Стоп`, `FILE_SHARE_DELETE` + `FileStream` fallback), Read-Ahead slider, LBA Blacklist scanner (`FSCTL_GET_RETRIEVAL_POINTERS`).

### VM Deployment Package (`D:\pc_test\`)
Contains latest `v0.4.0.0` signed package:
- `primocache_filter.sys`, `primocache_filter.cat`, `primocache_filter.inf`
- `PrimoCacheCloneUI.exe` (`65536` bytes), `pcctl.exe`, `PrimoCacheCloneTest.cer`
- Verified live in VirtualBox Windows 10 Pro x64 (`10.0.19041.572`) with `testsigning on`.

## 3. Host Environment & Build Commands
Host tools: `rustc 1.100.1`, `gcc` (TDM-GCC-64 10.3.0), VS 2019 BuildTools (`vcvars64.bat`), Windows SDK/WDK `10.0.19041.0` (`10.0.19041.5738`), `.NET Framework 4.x csc.exe` (`C:\Windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe`). `winget` is not installed.

- **Rust tests**:
  `cargo test --manifest-path engine/Cargo.toml`
- **C unit tests & `pcctl`**:
  ```powershell
  gcc -Wall -Wextra -std=c11 driver/src/l1_cache.c driver/tests/test_l1_cache.c -o driver/tests/test_l1_cache.exe
  gcc -Wall -Wextra -std=c11 driver/src/l2_store.c driver/tests/test_l2_store.c -o driver/tests/test_l2_store.exe
  gcc -Wall -Wextra -std=c11 driver/src/defer_write.c driver/tests/test_defer_write.c -o driver/tests/test_defer_write.exe
  gcc -Wall -Wextra -std=c11 driver/tools/pcctl.c -o driver/build/pcctl.exe
  ```
- **Kernel driver build, INF check, sign, and catalog**:
  ```powershell
  .\driver\build_driver.ps1 -Config Release
  .\driver\sign_and_verify.ps1
  & 'C:\Program Files (x86)\Windows Kits\10\bin\10.0.19041.0\x86\Inf2Cat.exe' /driver:driver\build\pkg /os:10_X64
  & 'C:\Program Files (x86)\Windows Kits\10\bin\10.0.19041.0\x64\signtool.exe' sign /fd SHA256 /sha1 E47E1288424DA26C8A6451D30293BF776EA59995 /s My driver\build\pkg\primocache_filter.cat
  ```
  (Copy `driver\build\primocache_filter.sys` and `driver\primocache_filter.inf` into `driver\build\pkg` before running `Inf2Cat.exe`.)
- **GUI build**:
  ```powershell
  & 'C:\Windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe' /nologo /target:winexe /optimize+ /win32icon:gui\app.ico /out:driver\build\PrimoCacheCloneUI.exe gui\PrimoCacheCloneUI.cs /r:System.dll /r:System.Drawing.dll /r:System.Windows.Forms.dll
  ```

## 4. Known Pitfalls & Safety Rules
- **Never install `primocache_filter.inf` on the host OS.** Use an isolated VM with a snapshot and `bcdedit /set testsigning on`.
- **Updating a running boot-start `.sys` in VM**: Windows locks the active `primocache_filter.sys` against overwrite and rename. Copy the new binary under a versioned filename (e.g. `primocache_filter_v5.sys`), confirm `Test-Path` returns `True`, then run `sc.exe config primocache_filter binPath= \SystemRoot\System32\drivers\primocache_filter_v5.sys` and `Restart-Computer`.
- **VirtualBox shared folder in Admin PowerShell**: Drive `Y:` may not be mapped in an elevated session; copy from `C:\pc_test\` or verify existence before running `sc.exe config`.
- **VirtualBox Hyper-V/NEM conflict**: If VirtualBox falls back to `native API`, disable host hypervisor (`bcdedit /set hypervisorlaunchtype off` + Memory Integrity off) and reboot host, or use Hyper-V directly.
- **L2 target rule**: L2 cache file must be on a **separate** disk/volume (never the same filtered volume, never a USB flash drive).
- **M5 Defer-Write rule**: Only test on a secondary virtual volume, never on `C:`.
- **User communication preference**: Caveman Mode is active — respond in Russian, terse, exact technical facts, no fluff.

## 5. Open Next Steps
1. Live VM test of **M4**: attach a second virtual `.vdi` disk in VirtualBox, test `L2-кэш…` attach, hit promotion, and persistence across reboot.
2. Live VM stress-test of **M5**: enable `Defer-Write` on a secondary test volume only; verify `FLUSH` / shutdown / dirty draining.
3. Optional: persist per-volume settings (L1 size, block size, mode, Read-Ahead, L2 path) in `HKLM\SYSTEM\CurrentControlSet\Services\primocache_filter\Parameters` so config survives VM reboots.
4. Optional: follow up if user reports the exact Windows error when launching `Dism++` from the prefetched folder in VM.

## 6. Suggested Skills for Next Session
- `systematic-debugging` — if any BSOD, WinDbg crash dump, or IRP edge case occurs in VM.
- `verification-before-completion` — before claiming any kernel or UI change verified.
- `source-driven-development` — when extending `driver.c` or `PrimoCacheCloneUI.cs`.
- `llm-wiki` — optional, if the user wants a persistent WDK/WinDbg knowledge base.
