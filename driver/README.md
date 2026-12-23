# M3 Windows Volume Filter Driver (Scaffold)

## Current Host Status
- Visual Studio 2019 BuildTools: installed (`C:\Program Files (x86)\Microsoft Visual Studio\2019\BuildTools\VC\Auxiliary\Build\vcvars64.bat`)
- Windows SDK: `10.0.19041.0` installed
- **WDK (`km\ntddk.h`)**: NOT installed yet — install Windows 10 WDK matching SDK `10.0.19041.0` from Microsoft Docs ("Download the Windows Driver Kit (WDK)"), then run `driver\build_driver.ps1`.
- `winget`: not installed on this machine.

## Contents
- `include/pc_ioctl.h` — shared kernel/user-mode IOCTL contract (`GET_STATS`, `RESET_STATS`, `FLUSH_CACHE`).
- `src/l1_cache.h`, `src/l1_cache.c` — zero-allocation hot-path L1 `ReadOnly` block cache with Clock eviction and open-addressed hash table (dual-compiles in kernel mode and user mode).
- `src/driver.c` — WDM volume upper filter driver skeleton (`DriverEntry`, `PcAddDevice`, `Read`/`Write`/`DeviceControl`/`PnP`/`Power`/`Unload`).
- `tools/pcctl.c` — user-mode CLI client sharing `pc_ioctl.h` (`stats`, `reset`, `flush`, `help`).
- `build_driver.ps1` — PowerShell build script for `primocache_filter.sys` (uses VS 2019 BuildTools + WDK `10.0.19041.0`).
- `primocache_filter.inf` — VM-only Volume UpperFilters INF template.
- `tests/test_l1_cache.c` — user-mode C unit test for `l1_cache.c`.

## Local User-Mode Verification (No WDK Needed)
```powershell
gcc -Wall -Wextra -std=c11 driver/src/l1_cache.c driver/tests/test_l1_cache.c -o driver/tests/test_l1_cache.exe
.\driver\tests\test_l1_cache.exe

gcc -Wall -Wextra -std=c11 driver/tools/pcctl.c -o driver/build/pcctl.exe
.\driver\build\pcctl.exe help
```

## Build Kernel Driver (After Installing WDK 10.0.19041.0)
```powershell
.\driver\build_driver.ps1 -Config Debug
```
Output: `driver\build\primocache_filter.sys` and `driver\build\primocache_filter.pdb`.

## VM Test Workflow
1. **Never install directly on your host OS.** Use Hyper-V / VMware / VirtualBox with a clean snapshot.
2. Inside the VM (Admin PowerShell):
   ```powershell
   bcdedit /set testsigning on
   bcdedit /debug on
   ```
   Reboot VM and attach WinDbg.
3. Sign `primocache_filter.sys` with a test certificate (`New-SelfSignedCertificate` + `SignTool`).
4. Install `primocache_filter.inf` on the VM snapshot, test on a secondary volume first, query with `pcctl.exe stats`, and roll back via snapshot if anything faults.
