#Requires -RunAsAdministrator
<#
.SYNOPSIS
    Safe uninstaller for AnyCache (v0.8.0.0).
    Flushes cache, removes ONLY 'anycache_filter' (and legacy 'primocache_filter')
    from Volume UpperFilters, deletes service and DriverStore entry, removes shortcut and files.
#>
param(
    [switch]$DeleteConfig
)

$ErrorActionPreference = "Continue"
$InstallDir = Join-Path $env:ProgramFiles "AnyCache"
$ClassKey = "HKLM:\SYSTEM\CurrentControlSet\Control\Class\{71a27cdd-812a-11d0-bec7-08002be2092f}"

Write-Host "=== AnyCache Uninstaller ===" -ForegroundColor Cyan

# 1. Flush cache before removing filter
$pcctl = Join-Path $InstallDir "pcctl.exe"
if (Test-Path $pcctl) {
    Write-Host "[1/5] Flushing active cache..." -ForegroundColor Green
    & $pcctl flush | Out-Null
}

# 2. Remove ONLY anycache_filter / legacy primocache_filter from UpperFilters (preserve partmgr / others!)
Write-Host "[2/5] Removing anycache_filter from Volume UpperFilters..." -ForegroundColor Green
try {
    $props = Get-ItemProperty -Path $ClassKey -Name UpperFilters -ErrorAction SilentlyContinue
    if ($null -ne $props -and $null -ne $props.UpperFilters) {
        $filtered = @($props.UpperFilters | Where-Object { $_ -and ($_ -ne "anycache_filter") -and ($_ -ne "primocache_filter") })
        Set-ItemProperty -Path $ClassKey -Name UpperFilters -Value $filtered -Type MultiString
        Write-Host "  Remaining UpperFilters: $($filtered -join ', ')" -ForegroundColor Gray
    }
} catch {
    Write-Warning "Could not update UpperFilters: $_"
}

# 3. Remove service entries
Write-Host "[3/5] Deleting service anycache_filter..." -ForegroundColor Green
sc.exe delete anycache_filter | Out-Null
sc.exe delete primocache_filter | Out-Null

# 4. Remove OEM driver package from DriverStore
Write-Host "[4/5] Removing driver package from DriverStore..." -ForegroundColor Green
$enumOut = pnputil.exe /enum-drivers | Out-String
$blocks = $enumOut -split "(?:\r?\n){2,}"
foreach ($b in $blocks) {
    if (($b -match "anycache_filter\.inf" -or $b -match "primocache_filter\.inf") -and $b -match "oem\d+\.inf") {
        $oem = $Matches[0]
        Write-Host "  Deleting $oem..." -ForegroundColor Gray
        pnputil.exe /delete-driver $oem /force | Out-Null
    }
}

# 5. Optional registry config cleanup & file removal
if ($DeleteConfig) {
    Remove-Item -Recurse -Force "HKLM:\SYSTEM\CurrentControlSet\Services\anycache_filter\Parameters" -ErrorAction SilentlyContinue
    Remove-Item -Recurse -Force "HKLM:\SYSTEM\CurrentControlSet\Services\primocache_filter\Parameters" -ErrorAction SilentlyContinue
}

Write-Host "[5/5] Removing shortcut and installed files..." -ForegroundColor Green
$lnkPath = Join-Path ([Environment]::GetFolderPath("Desktop")) "AnyCache.lnk"
Remove-Item -Force $lnkPath -ErrorAction SilentlyContinue
$oldLnkPath = Join-Path ([Environment]::GetFolderPath("Desktop")) "PrimoCache Clone.lnk"
Remove-Item -Force $oldLnkPath -ErrorAction SilentlyContinue

if (Test-Path $InstallDir) {
    Get-Process -Name "AnyCache", "PrimoCacheCloneUI" -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 300
    Remove-Item -Recurse -Force $InstallDir -ErrorAction SilentlyContinue
}

Write-Host "`nDone! Reboot Windows to fully unload the kernel filter." -ForegroundColor Cyan
