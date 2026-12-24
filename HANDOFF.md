# Handoff — PrimoCache Clone

## 1. Project Overview & References
Clean-room, personal-use Windows block-level storage cache analog of PrimoCache (no disassembly/decompilation of proprietary software).

Existing docs and customizations (not duplicated here):
- `README.md` — repo overview, safety warning, quick build/test commands
- `spec.md` — architecture, modes, invariants, roadmap (M0–M6)
- `BENCHMARK_REPORT.md` — earlier M3.5 (`0.2.0.0`) VM benchmark results (5.4x–5.6x direct read speedup)
- `driver/README.md` — driver build & VM test-signing workflow
- `driver/M4_M5_DESIGN.md` — M4 L2 (`PCL2CACH`) and M5 `Defer-Write` design contract
- `AGENTS.md` — workspace safety boundaries & build scope rules (always-on)
- `.agents/skills/wdm-driver-workflow/SKILL.md` — verified build, INF/CAT signing, CLI/GUI compile, and versioned VM deploy runbook

## 2. Current State (2026-12-23, v0.5.1.0)

### Kernel Driver (`driver/`, `v0.5.1.0`)
- Built cleanly (**0 errors, 0 warnings**, `/W4 /kernel`), `INF is VALID` (`DriverVer = 12/23/2026,0.5.1.0`).
- Signed `primocache_filter.sys` (`39304` bytes) and `primocache_filter.cat` (`2383` bytes) with test cert `CN=PrimoCacheCloneTest` (SHA1 `E47E1288424DA26C8A6451D30293BF776EA59995`).
- Key changes since `v0.4.0.0`:
  - **`v0.5.0.0` (`driver/src/driver.c`)**: `PcAddDevice` no longer allocates L1 RAM unconditionally (`0 MB`). After `IRP_MN_START_DEVICE` completes, `PcQueryVolumeLength` (`IOCTL_DISK_GET_LENGTH_INFO`) skips auto-allocation for partitions `< 1 GiB` (`PC_MIN_AUTO_CACHE_BYTES`, e.g. System Reserved & Recovery -> `0 MB RAM`). Manual `IOCTL_PC_CONFIGURE` can still opt-in any skipped volume (such as a small USB flash drive) and sets `enabled = 1`. Guarded `IOCTL_PC_ATTACH_L2` against uninitialized `cache_initialized == FALSE`.
  - **`v0.5.1.0` (`driver/src/driver.c`)**: Raised `PC_MAX_CACHED_IRP_BLOCKS` from `128u` to `256u` (**1 MiB** max multi-block aligned fast path at 4 KB blocks) so CrystalDiskMark `SEQ1M` hits L1 RAM.

### Desktop GUI (`gui/PrimoCacheCloneUI.cs` -> `71680` bytes)
- Compiled with .NET Framework 4.x `csc.exe` (0 errors, 0 warnings), **no** driver rebuild needed for GUI-only changes.
- Updates completed:
  - Dark **OwnerDraw** tables for `_volList`, `_diskList`, `_dumpList` (colored header accent lines, alternating stripes, left selection bar, colored status/mode/L2/Dirty cells, inline hit-rate progress bar, 26 px row height, auto-expanding last column to eliminate white header strip).
  - Fixed **disappearing text on hover** in `StyleListView` (moved row background, selection bar, and bottom line drawing from `DrawItem` into `DrawSubItem`).
  - Fixed **top-bar overlap** when window is not maximized (`searchWrap` width `196`, tabs at `x = 402 / 476 / 584`).
  - Added **`Скрыть служебные`** checkbox (checked by default) + **`Пауза скрытых`** button. Updated `isService` filter to hide only `capacity_blocks == 0` (or `!en && valid_blocks == 0`) so newly added empty drives like `D:` (`2.0 GB`) remain visible.
  - Changed `OnConfigure()` default target from `0xFFFFFFFFu` (`Все тома`) to selected/first visible volume to avoid accidentally allocating L1 to hidden partitions.
  - Added **`GetActiveVolumeId()`** helper and fixed **empty Cache Explorer** (`Карта кэша`) fallback when no volume row is selected (now defaults to first visible active volume instead of hidden `Том 0`), shows volume ID in summary line, and raised summary label height to `22 px`.
  - Version label bumped to `v0.5.1.0`.

### Deployment Package (`D:\pc_test\`)
Contains latest `v0.5.1.0` signed files:
- `primocache_filter.sys` (`39304`), `primocache_filter.cat` (`2383`), `primocache_filter.inf` (`1286`)
- `PrimoCacheCloneUI.exe` (`71680`), `pcctl.exe` (`372944`), `PrimoCacheCloneTest.cer` (`784`)

### Git & GitHub Status
- Local git repository initialized on branch **`main`** with clean `.gitignore` (excludes build artifacts, `.sys`, `.cat`, `.exe`, `.pdb`, `.cer`, `target/`, `driver/build/`).
- Initial commit **`102d2ab`** created (33 source/doc/config files — **note:** subsequent GUI edits and `v0.5.1.0` files since `102d2ab` are uncommitted in working tree; commit them before pushing).
- GitHub plugin (`antigravity-plugins-official/plugin/github` `v0.0.18`) is installed and listed as connected (`cartmanlayneckurfxjo-creator`), but `gh api user` returned **`HTTP 401 Bad credentials`** on Antigravity `2.43.0`. Push deferred by user until either Antigravity is updated / plugin reconnected or pushed directly with `git remote add origin` + `git push -u origin main`.

## 3. Verified Live VM Results (`v0.5.1.0`)
Verified in VirtualBox Windows 10 Pro x64 (`10.0.19041.572`) with `primocache_filter_v6.sys` loaded and secondary virtual disk `D:` (`2.0 GB NTFS`) attached:
- **CrystalDiskMark `64 MiB` on `C:` (`L1 = 128 MB`, `4 KB` block, `ReadWrite WT`)**:
  - `Hit Rate`: **`100.0%`** (`64 885 718` hits)
  - `SEQ1M Q8T1 Read`: **`6533.10 MB/s`** (vs `102.89 MB/s` before `PC_MAX_CACHED_IRP_BLOCKS = 256`)
  - `SEQ1M Q1T1 Read`: **`8877.58 MB/s`** (vs `105.44 MB/s`)
  - `RND4K Q32T1 Read`: **`1218.93 MB/s`** (vs `0.76 MB/s` at 16 KB block)
  - `RND4K Q1T1 Read`: **`1307.83 MB/s`** (vs `0.29 MB/s` at 16 KB block)
  - `Write` (`ReadWrite WT` sync to virtual disk at 89% full `C:`): `56.73 / 61.12 / 1.56 / 0.53 MB/s` (expected for Write-Through)
- **M5 `Defer-Write` on secondary volume `Том 3` (`D:`, `128 MB L1`, `4 KB` block)**:
  - Verified live draining: `Dirty / Flush: 0 / 74239`, **`100.0%`** hit rate, clean return to `0` dirty blocks.
- **Pending user check**: copy latest `D:\pc_test\PrimoCacheCloneUI.exe` (`71680` bytes, with `GetActiveVolumeId()` fix) into VM and verify `Карта кэша` displays `Том 1` (`C:`) blocks by default.

## 4. Key Architecture & Safety Reminders
- **Never install `primocache_filter.inf` on the host OS.** Test kernel changes only in an isolated VM with a snapshot and `testsigning on`, or on a separate dedicated test Windows SSD.
- **Never enable `Defer-Write` on `C:`.** Use only on secondary test volume (`D:`).
- **L2 cache file** must reside on a separate disk/volume (SSD/NVMe), never on the same filtered volume and never on a USB flash drive.
- **VM boot-start driver updates**: always deploy under a new filename (`primocache_filter_v7.sys`, etc.), verify `Test-Path`, then run `sc.exe config primocache_filter binPath= ...` and `Restart-Computer`.
- **Host/VM communication**: Caveman Mode is active (Russian, terse, exact technical facts, plain prose for safety/ordered steps).

## 5. Next Steps
1. Have user confirm updated `PrimoCacheCloneUI.exe` (`71680` bytes) `Карта кэша` fix (`GetActiveVolumeId()`) inside VM.
2. **Test M4 (L2)** live on secondary disk `D:`: select `Том 1` (`C:`) → `Подкл. L2…` → `D:\l2_cache.bin` (`512 MB` / `1 GB`), verify L2 demotions, L2 read hits, and persistence across VM reboot.
3. **Commit latest working tree changes** (GUI hover/filter/explorer fixes + `v0.5.1.0` docs) and push to GitHub once user updates Antigravity/plugin or creates an empty repo URL.
4. **Hardening toward reliable daily use** (if user chooses kernel path):
   - Persist per-volume config (`L1 size`, `block size`, `mode`, `Read-Ahead`, `L2 path`) in `HKLM\SYSTEM\CurrentControlSet\Services\primocache_filter\Parameters`.
   - Run **Driver Verifier** in VM (`verifier /standard /driver primocache_filter.sys`) under stress I/O, sleep/hibernate, and reboot cycles; inspect any crash dump in WinDbg.
   - Alternative zero-BSOD option discussed: user-mode caching virtual disk via WinFsp/Dokan for specific folders (`hermes`, etc.).
5. Optionally update `BENCHMARK_REPORT.md` with the verified `v0.5.1.0` CrystalDiskMark numbers (`8877.58 MB/s` SEQ1M, `1307.83 MB/s` RND4K).

## 6. Suggested Skills for Next Session
- `wdm-driver-workflow` (`.agents/skills/wdm-driver-workflow/SKILL.md`) — build, sign, CAT generation, GUI compile, VM deploy.
- `systematic-debugging` — if Driver Verifier triggers a BSOD or WinDbg analysis is needed.
- `verification-before-completion` — before claiming kernel/GUI/git changes verified.
- `github` — once plugin auth is working again.
