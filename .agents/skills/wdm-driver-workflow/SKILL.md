---
name: wdm-driver-workflow
description: >-
  Build, test, verify INF, generate and sign the CAT catalog, compile pcctl.exe and the WinForms GUI,
  and deploy versioned updates of primocache_filter.sys to a Windows 10 test-signing VM.
  Use when building, signing, packaging, or updating the driver, CLI, or GUI in Primocahe_Clone.
---

# WDM Driver Build, Sign & VM Deploy Workflow

## Verified Host Toolchain
- Rust: `rustc 1.100.1` (`cargo`)
- C compiler (unit tests & CLI): `gcc` (TDM-GCC-64 10.3.0)
- Kernel build: VS 2019 BuildTools (`vcvars64.bat`) + WDK `10.0.19041.0` (`10.0.19041.5738`)
- GUI compiler: `C:\Windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe`
- Test cert SHA1: `E47E1288424DA26C8A6451D30293BF776EA59995` (`CN=PrimoCacheCloneTest`, store `My`)

## 1. Run Unit Tests
```powershell
cargo test --manifest-path engine/Cargo.toml
gcc -Wall -Wextra -std=c11 driver/src/l1_cache.c driver/tests/test_l1_cache.c -o driver/tests/test_l1_cache.exe; .\driver\tests\test_l1_cache.exe
gcc -Wall -Wextra -std=c11 driver/src/l2_store.c driver/tests/test_l2_store.c -o driver/tests/test_l2_store.exe; .\driver\tests\test_l2_store.exe
gcc -Wall -Wextra -std=c11 driver/src/defer_write.c driver/tests/test_defer_write.c -o driver/tests/test_defer_write.exe; .\driver\tests\test_defer_write.exe
```

## 2. Build & Sign Kernel Driver
```powershell
# 1. Bump DriverVer in driver/primocache_filter.inf first if driver changed.
.\driver\build_driver.ps1 -Config Release
.\driver\sign_and_verify.ps1

# 2. Stage INF + SYS and build/sign CAT catalog
New-Item -ItemType Directory -Force driver\build\pkg | Out-Null
Copy-Item -Force driver\build\primocache_filter.sys, driver\primocache_filter.inf driver\build\pkg\
& 'C:\Program Files (x86)\Windows Kits\10\bin\10.0.19041.0\x86\Inf2Cat.exe' /driver:driver\build\pkg /os:10_X64
& 'C:\Program Files (x86)\Windows Kits\10\bin\10.0.19041.0\x64\signtool.exe' sign /fd SHA256 /sha1 E47E1288424DA26C8A6451D30293BF776EA59995 /s My driver\build\pkg\primocache_filter.cat
```

## 3. Build CLI & GUI
```powershell
gcc -Wall -Wextra -std=c11 driver/tools/pcctl.c -o driver/build/pcctl.exe
& 'C:\Windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe' /nologo /target:winexe /optimize+ /win32icon:gui\app.ico /out:driver\build\PrimoCacheCloneUI.exe gui\PrimoCacheCloneUI.cs /r:System.dll /r:System.Drawing.dll /r:System.Windows.Forms.dll
```

## 4. Stage VM Package
```powershell
Copy-Item -Force driver\build\primocache_filter.sys, driver\build\pkg\primocache_filter.cat, driver\primocache_filter.inf, driver\build\PrimoCacheCloneUI.exe, driver\build\pcctl.exe, driver\build\PrimoCacheCloneTest.cer D:\pc_test\
# Build Portable & Setup ZIP archives into D:\pc_test\
.\installer\build_packages.ps1
```

## 5. Update Running Boot-Start Driver in VM
Windows locks the active `SERVICE_BOOT_START` `.sys` against overwrite and rename.
Always deploy under a **new** versioned filename (`_v5.sys`, `_v6.sys`, ...).
Shared folder `Y:` may not be mapped inside an elevated PowerShell session; copy from `C:\pc_test\` first if needed.

```powershell
$dst = "C:\Windows\System32\drivers\primocache_filter_v5.sys"
Copy-Item -Force C:\pc_test\primocache_filter.sys $dst
if (Test-Path $dst) {
    sc.exe config primocache_filter binPath= \SystemRoot\System32\drivers\primocache_filter_v5.sys
    Restart-Computer
} else {
    Write-Error "Copy failed; aborting sc.exe config"
}
```

## Known Build Pitfalls
- **MSVC `C4117`**: `/kernel` defines `_KERNEL_MODE` automatically; do not pass `/D_KERNEL_MODE`.
- **MSVC `C4295`**: Do not initialize fixed `char magic[8]` with an 8-char string literal; use `{'P','C','L','2','C','A','C','H'}`.
- **`infverif` `1230`/`1322`/`1321`**: Keep `[SourceDisksNames]` and `[SourceDisksFiles]` in `primocache_filter.inf`; run `infverif.exe /v` (omit `/w` for desktop legacy Volume UpperFilters).
- **Missing signature error on VM install**: Always generate and SHA256-sign `primocache_filter.cat` via `Inf2Cat.exe` + `signtool.exe`.
- **`cmd /c` multiline failures**: In PowerShell build scripts, write a temporary `.cmd` file and clean it up in `finally`.
- **WDK undeclared APIs (`C4013`/`C4047`)**: Never ignore undeclared-function warnings in kernel C code; e.g. `IoGetDeviceAttachmentBaseRef` is undeclared in `<ntddk.h>` and truncates 64-bit `PDEVICE_OBJECT` to 32-bit `int` (BSOD). Save `ext->pdo = pdo;` in `PcAddDevice` instead.
- **`FSCTL_LOOKUP_STREAM_FROM_CLUSTER` header size**: `LOOKUP_STREAM_FROM_CLUSTER_OUTPUT` header is **8 bytes**, not 12 (`entryOff >= 8`), and requires `FILE_FLAG_BACKUP_SEMANTICS`.
- **Benchmark mismatch (`64 MiB` vs `1 GB`)**: `PC_MAX_CACHED_IRP_BLOCKS = 256` caps the L1 fast-path at `1 MiB` (4 KB blocks). Benchmarks larger than L1 (e.g. AS SSD `1 GB` on `128 MB` L1) overflow straight to disk.
