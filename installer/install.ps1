#Requires -RunAsAdministrator
<#
.SYNOPSIS
    Safe installer for PrimoCache Clone (v0.7.0.0) kernel driver + GUI/CLI.
    WARNING: Only install on an isolated VM or a dedicated test Windows installation!
#>
param(
    [switch]$Force
)

$ErrorActionPreference = "Stop"
$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$InstallDir = Join-Path $env:ProgramFiles "PrimoCacheClone"
$ClassKey = "HKLM:\SYSTEM\CurrentControlSet\Control\Class\{71a27cdd-812a-11d0-bec7-08002be2092f}"

Write-Host "=== PrimoCache Clone Installer (v0.7.0.0) ===" -ForegroundColor Cyan
Write-Host "WARNING: Installs a WDM Volume Upper Filter kernel driver (SERVICE_BOOT_START)." -ForegroundColor Yellow
Write-Host "Install ONLY on an isolated VM (with Snapshot) or a dedicated test Windows SSD." -ForegroundColor Yellow

$RequiredFiles = @(
    "primocache_filter.sys",
    "primocache_filter.cat",
    "primocache_filter.inf",
    "PrimoCacheCloneTest.cer",
    "PrimoCacheCloneUI.exe",
    "pcctl.exe"
)
foreach ($f in $RequiredFiles) {
    $p = Join-Path $ScriptDir $f
    if (-not (Test-Path $p)) {
        Write-Error "Missing required file: $p"
        exit 1
    }
}

$bcd = bcdedit /enum "{current}" 2>&1 | Out-String
if ($bcd -notmatch "testsigning\s+Yes") {
    Write-Host "`n[!] Test signing is NOT enabled on this Windows installation." -ForegroundColor Red
    Write-Host "Run 'bcdedit /set testsigning on' and reboot first (on a TEST system only)." -ForegroundColor Yellow
    exit 1
}

if (-not $Force) {
    $ans = Read-Host "`nType YES to install primocache_filter onto this Windows installation"
    if ($ans -ne "YES") {
        Write-Host "Cancelled." -ForegroundColor Gray
        exit 0
    }
}

Write-Host "`n[1/4] Importing test certificate into LocalMachine Root + TrustedPublisher..." -ForegroundColor Green
$cerPath = Join-Path $ScriptDir "PrimoCacheCloneTest.cer"
Import-Certificate -FilePath $cerPath -CertStoreLocation "Cert:\LocalMachine\Root" | Out-Null
Import-Certificate -FilePath $cerPath -CertStoreLocation "Cert:\LocalMachine\TrustedPublisher" | Out-Null

Write-Host "[2/4] Copying files to $InstallDir..." -ForegroundColor Green
New-Item -ItemType Directory -Force -Path $InstallDir | Out-Null
Copy-Item -Force (Join-Path $ScriptDir "PrimoCacheCloneUI.exe") $InstallDir
Copy-Item -Force (Join-Path $ScriptDir "pcctl.exe") $InstallDir
Copy-Item -Force (Join-Path $ScriptDir "uninstall.ps1") $InstallDir

Write-Host "[3/4] Installing driver package via pnputil..." -ForegroundColor Green
$infPath = Join-Path $ScriptDir "primocache_filter.inf"
pnputil.exe /add-driver $infPath /install
if ($LASTEXITCODE -ne 0) {
    Write-Error "pnputil failed with exit code $LASTEXITCODE"
    exit $LASTEXITCODE
}

Write-Host "[4/4] Creating Desktop shortcut..." -ForegroundColor Green
$ws = New-Object -ComObject WScript.Shell
$lnkPath = Join-Path ([Environment]::GetFolderPath("Desktop")) "PrimoCache Clone.lnk"
$lnk = $ws.CreateShortcut($lnkPath)
$lnk.TargetPath = Join-Path $InstallDir "PrimoCacheCloneUI.exe"
$lnk.WorkingDirectory = $InstallDir
$lnk.Description = "PrimoCache Clone Control Panel"
$lnk.Save()

Write-Host "`nDone! Reboot Windows to activate the Volume Upper Filter driver." -ForegroundColor Cyan
Write-Host "To uninstall safely later: run '$InstallDir\uninstall.ps1' as Administrator." -ForegroundColor Gray
