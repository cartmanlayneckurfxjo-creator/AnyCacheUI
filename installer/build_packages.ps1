param(
    [string]$Version = "0.7.0.0",
    [string]$OutDir = "D:\pc_test"
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$PkgDir = Join-Path $Root "driver\build"
$StageRoot = Join-Path $Root "driver\build\dist"
$PortableDir = Join-Path $StageRoot "PrimoCacheClone_v${Version}_Portable"
$SetupDir = Join-Path $StageRoot "PrimoCacheClone_v${Version}_Setup"

if (Test-Path $StageRoot) { Remove-Item -Recurse -Force $StageRoot }
New-Item -ItemType Directory -Force $PortableDir | Out-Null
New-Item -ItemType Directory -Force $SetupDir | Out-Null
New-Item -ItemType Directory -Force $OutDir | Out-Null

# 1. Portable package (UI + CLI; zero external runtime deps on Windows 10/11)
Copy-Item -Force (Join-Path $PkgDir "PrimoCacheCloneUI.exe") $PortableDir
Copy-Item -Force (Join-Path $PkgDir "pcctl.exe") $PortableDir
@"
PrimoCache Clone v$Version — Portable (GUI + CLI)

Contains:
- PrimoCacheCloneUI.exe (WinForms UI, .NET Framework 4.x built into Windows 10/11)
- pcctl.exe (CLI control tool)

Note: A Windows kernel driver (primocache_filter.sys) cannot run without
installation and reboot. Use the Setup package to install the driver on an
isolated VM or dedicated test Windows SSD.
"@ | Set-Content -Encoding UTF8 (Join-Path $PortableDir "README_PORTABLE.txt")

# 2. Setup package (driver + cert + UI + CLI + install/uninstall scripts)
$SetupFiles = @(
    @{ Src = Join-Path $PkgDir "primocache_filter.sys"; Dst = "primocache_filter.sys" },
    @{ Src = Join-Path $PkgDir "pkg\primocache_filter.cat"; Dst = "primocache_filter.cat" },
    @{ Src = Join-Path $Root "driver\primocache_filter.inf"; Dst = "primocache_filter.inf" },
    @{ Src = Join-Path $PkgDir "PrimoCacheCloneTest.cer"; Dst = "PrimoCacheCloneTest.cer" },
    @{ Src = Join-Path $PkgDir "PrimoCacheCloneUI.exe"; Dst = "PrimoCacheCloneUI.exe" },
    @{ Src = Join-Path $PkgDir "pcctl.exe"; Dst = "pcctl.exe" },
    @{ Src = Join-Path $Root "installer\install.ps1"; Dst = "install.ps1" },
    @{ Src = Join-Path $Root "installer\uninstall.ps1"; Dst = "uninstall.ps1" }
)
foreach ($f in $SetupFiles) {
    Copy-Item -Force $f.Src (Join-Path $SetupDir $f.Dst)
}
@"
PrimoCache Clone v$Version — Setup Package

WARNING: Install ONLY inside an isolated VM (with Snapshot) or a dedicated
test Windows installation. NEVER install on your main production OS.

Install (elevated PowerShell):
  powershell -ExecutionPolicy Bypass -File .\install.ps1
  (requires testsigning enabled: bcdedit /set testsigning on + reboot)

Uninstall (elevated PowerShell):
  powershell -ExecutionPolicy Bypass -File "C:\Program Files\PrimoCacheClone\uninstall.ps1"
"@ | Set-Content -Encoding UTF8 (Join-Path $SetupDir "README_SETUP.txt")

# 3. Zip both packages into OutDir
$PortableZip = Join-Path $OutDir "PrimoCacheClone_v${Version}_Portable.zip"
$SetupZip = Join-Path $OutDir "PrimoCacheClone_v${Version}_Setup.zip"
if (Test-Path $PortableZip) { Remove-Item -Force $PortableZip }
if (Test-Path $SetupZip) { Remove-Item -Force $SetupZip }

Compress-Archive -Path "$PortableDir\*" -DestinationPath $PortableZip -CompressionLevel Optimal
Compress-Archive -Path "$SetupDir\*" -DestinationPath $SetupZip -CompressionLevel Optimal

Get-Item $PortableZip, $SetupZip | Select-Object Name, Length, LastWriteTime
