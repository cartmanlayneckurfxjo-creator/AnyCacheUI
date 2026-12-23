# Primocahe_Clone — Workspace Rules

## Safety Boundaries
- Never install `primocache_filter.inf` on the host OS. Test only in an isolated VirtualBox VM with a snapshot and `bcdedit /set testsigning on`.
- Never place an L2 cache file on the same filtered volume or on a USB flash drive; require a separate SSD/NVMe or secondary virtual disk.
- Never enable M5 `Defer-Write` on `C:`. Test only on a secondary virtual volume.
- Never run `sc.exe config primocache_filter binPath=...` in the VM until `Test-Path` confirms the target `.sys` file exists.

## Change & Build Scope
- Do not rebuild `primocache_filter.sys` when only editing `gui/PrimoCacheCloneUI.cs`.
- When modifying `driver/`, bump `DriverVer` in `driver/primocache_filter.inf`, rebuild Release, run `sign_and_verify.ps1`, regenerate/sign `primocache_filter.cat`, and copy the package to `D:\pc_test\`.
- When editing `gui/PrimoCacheCloneUI.cs`, keep WinForms compatible with .NET Framework 4.x (`csc.exe`, zero external dependencies). Place top-bar action buttons in a `DockStyle.Right` container so maximize never clips them. Use real colored controls/bitmaps for legend swatches instead of Unicode glyphs. Keep inspector panels `AutoScroll = true`.
- Clean-room only: never disassemble or decompile proprietary storage-cache binaries.
