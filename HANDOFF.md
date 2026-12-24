# Handoff — PrimoCache Clone (AnyCacheUI)

## 1. Project Overview & References
Clean-room, personal-use Windows block-level storage cache analog of PrimoCache (no disassembly/decompilation of proprietary software).

Repository: `https://github.com/cartmanlayneckurfxjo-creator/AnyCacheUI` (`main`, HEAD **`c4bd028`**).

Existing docs and customizations (not duplicated here):
- `README.md` — repo overview, safety warning, quick build/test commands
- `spec.md` — architecture, modes, invariants, roadmap (M0–M6)
- `BENCHMARK_REPORT.md` — verified live VM CrystalDiskMark results (`v0.5.1.0`–`v0.6.2.0`)
- `driver/README.md` — driver build & VM test-signing workflow
- `driver/M4_M5_DESIGN.md` — M4 L2 (`PCL2CACH`) and M5 `Defer-Write` design contract
- `AGENTS.md` — workspace safety boundaries & build scope rules (always-on)
- `.agents/skills/wdm-driver-workflow/SKILL.md` — verified build, INF/CAT signing, CLI/GUI compile, and versioned VM deploy runbook

## 2. Current State (2026-12-24, v0.7.0.0)

### Kernel Driver (`driver/`, `v0.7.0.0`)
- Built cleanly (**0 errors, 0 warnings**, `/W4 /kernel`), `INF is VALID` (`DriverVer = 12/24/2026,0.7.0.0`).
- Signed `primocache_filter.sys` (`49544` bytes) and `primocache_filter.cat` (`2383` bytes) with test cert `CN=PrimoCacheCloneTest` (SHA1 `E47E1288424DA26C8A6451D30293BF776EA59995`).
- All 3 C unit tests pass (`test_l1_cache`, `test_l2_store`, `test_defer_write`).
- Key features complete:
  - Per-volume L1 RAM cache (`Clock` eviction, `1 MiB` fast path via `PC_MAX_CACHED_IRP_BLOCKS = 256u`, TRIM invalidation).
  - Auto-skip service partitions `< 1 GiB` (`0 MB RAM`) after `IRP_MN_START_DEVICE`.
  - Full per-volume L1 RAM release down to `0 MB` (`IOCTL_PC_RELEASE_L1`, `0x80B`, persists `Released = 1`).
  - M4 persistent clean-only L2 (`PCL2CACH`, IEEE CRC32) with registry auto-attach (`L2Path`, `L2CapacityMB`).
  - M5 `Defer-Write` background flusher + `FLUSH`/`SHUTDOWN`/`POWER`/`REMOVE` barriers + TBW wear-savings counter (`coalesced_write_blocks`).
  - Per-volume registry persistence (`Parameters\Vol_<id>`) + `DirtyBoot` fail-safe rollback to `ReadWrite WT` (`fail_safe_triggered` flag).
  - DOS drive letter resolution (`IoVolumeDeviceToDosName(ext->pdo, ...)` -> `Том 1 (C:)`, `Том 3 (D:)`).

### Desktop GUI (`gui/PrimoCacheCloneUI.cs` -> `75264` bytes)
- .NET Framework 4.x WinForms (`csc.exe`, zero external deps), dark OwnerDraw tables, System Tray, KPI sparklines, TBW savings readout, Cache Explorer (fixed `FSCTL_LOOKUP_STREAM_FROM_CLUSTER` `entryOff >= 8` + `FILE_FLAG_BACKUP_SEMANTICS`), multi-folder Prefetch, Read-Ahead, LBA Blacklist.
- Hidden-volume filter keeps any volume with a real drive letter (`v.drive_letter != 0`) visible even when released to `0 MB`.

### Packaging & Installer (`installer/`)
- `installer/install.ps1` — requires Admin + `testsigning on` + `YES` confirmation; imports `.cer`, copies to `C:\Program Files\PrimoCacheClone`, installs driver via `pnputil`, creates Desktop shortcut.
- `installer/uninstall.ps1` — flushes cache via `pcctl.exe`, removes only `primocache_filter` from `UpperFilters`, deletes service + DriverStore entry + shortcut + install dir.
- `installer/build_packages.ps1` — built both archives in `D:\pc_test\`:
  - `PrimoCacheClone_v0.7.0.0_Portable.zip` (`166 498` bytes — GUI + CLI)
  - `PrimoCacheClone_v0.7.0.0_Setup.zip` (`198 313` bytes — full driver + cert + installer + GUI + CLI)

## 3. Verified Live VM Results
Tested in VirtualBox Windows 10 Pro x64 (`10.0.19041.572`) under **`Driver Verifier` (`0x001209bb`)** with **0 BSOD**:
- `L1 RAM` (`C:`, `64 MiB`): `SEQ1M` Read up to **`8877.58 MB/s`**, `RND4K` Read up to **`1307.83 MB/s`**, `100.0%` hits.
- `Defer-Write` (`D:`, `64 MiB`, 3 passes): Read **`3917.73 MB/s`**, Write **`3395.30 MB/s`**, **`TBW −225 705.4 MB` (~220 GB)**, `Dirty / Flush: 0 / 136309`.
- `M4 L2` (`C:` + `D:\l2_cache.bin`, `256 MB`): **`L2 ON`** verified live.
- `chkdsk D: /scan`: **no problems found**.
- Sleep/Hibernate (`S1/S2/S3/S0/Hibernate`): unsupported by VirtualBox ACPI (`powercfg /a`).

## 4. Safety & Environment Notes
- **Never install `primocache_filter.inf` on the host OS.** Test on real hardware only via a separate dedicated Windows 10 SSD installation (with `testsigning on`, full backup, WinRE USB).
- **Never enable `Defer-Write` on `C:`.**
- **L2 cache file** must be on a separate SSD/NVMe volume (never same filtered volume, never USB flash drive).
- **GitHub plugin** (`antigravity-plugins-official/plugin/github` `0.0.18`) returned `HTTP 401` on Antigravity `2.43.0`; standard `git push` works cleanly.

## 5. Next Steps
1. Test `S3 / S0 / Hibernate` and real OEM NVMe wear savings on a **dedicated second Windows 10 SSD** (not the main OS) using `PrimoCacheClone_v0.7.0.0_Setup.zip`.
2. Turn off `Driver Verifier` in VM if still active: `verifier /reset` + `Restart-Computer`.
3. Optionally create a GitHub Release (`v0.7.0.0`) attaching `Portable.zip` and `Setup.zip`.
4. Commit this updated `HANDOFF.md` if desired (`git add HANDOFF.md && git commit && git push`).

## 6. Suggested Skills for Next Session
- `wdm-driver-workflow` (`.agents/skills/wdm-driver-workflow/SKILL.md`) — build, sign, CAT generation, GUI compile, VM deploy.
- `systematic-debugging` — if any BSOD or WinDbg analysis is needed on real hardware.
- `verification-before-completion` — before claiming future changes verified.
