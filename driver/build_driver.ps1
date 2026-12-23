param(
    [string]$KitVersion = "10.0.19041.0",
    [string]$VcVars = "C:\Program Files (x86)\Microsoft Visual Studio\2019\BuildTools\VC\Auxiliary\Build\vcvars64.bat",
    [ValidateSet("Debug", "Release")]
    [string]$Config = "Debug"
)

$ErrorActionPreference = "Stop"
$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$OutDir = Join-Path $ScriptDir "build"
$KitRoot = "C:\Program Files (x86)\Windows Kits\10"
$KmInc = Join-Path $KitRoot "Include\$KitVersion\km"
$SharedInc = Join-Path $KitRoot "Include\$KitVersion\shared"
$CrtInc = Join-Path $KitRoot "Include\$KitVersion\km\crt"
$KmLib = Join-Path $KitRoot "Lib\$KitVersion\km\x64"

if (-not (Test-Path (Join-Path $KmInc "ntddk.h"))) {
    Write-Error "WDK headers not found at $KmInc. Install Windows 10 WDK matching SDK $KitVersion first."
    exit 1
}

if (-not (Test-Path $VcVars)) {
    Write-Error "vcvars64.bat not found at $VcVars"
    exit 1
}

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

$OptFlags = if ($Config -eq "Release") { "/O2" } else { "/Od /Zi /DDBG=1" }
$DriverSrc = Join-Path $ScriptDir "src\driver.c"
$CacheSrc = Join-Path $ScriptDir "src\l1_cache.c"
$L2Src = Join-Path $ScriptDir "src\l2_store.c"
$DeferSrc = Join-Path $ScriptDir "src\defer_write.c"
$IncludeDir = Join-Path $ScriptDir "include"
$OutSys = Join-Path $OutDir "primocache_filter.sys"
$OutPdb = Join-Path $OutDir "primocache_filter.pdb"
$TempBat = Join-Path $OutDir "_build_tmp.cmd"

$BatContent = @"
@echo off
call "$VcVars" >nul
if errorlevel 1 exit /b 1
cl /nologo /kernel /W4 /WX- /GS /Zl /c $OptFlags /D_AMD64_ /DAMD64 /D_WIN64 /I"$IncludeDir" /I"$KmInc" /I"$SharedInc" /I"$CrtInc" /Fo"$OutDir\\" "$DriverSrc" "$CacheSrc" "$L2Src" "$DeferSrc"
if errorlevel 1 exit /b 1
link /nologo /DRIVER /SUBSYSTEM:NATIVE /ENTRY:DriverEntry /NODEFAULTLIB /INTEGRITYCHECK /RELEASE /DEBUG /PDB:"$OutPdb" /LIBPATH:"$KmLib" /OUT:"$OutSys" "$OutDir\driver.obj" "$OutDir\l1_cache.obj" "$OutDir\l2_store.obj" "$OutDir\defer_write.obj" ntoskrnl.lib hal.lib BufferOverflowFastFailK.lib
if errorlevel 1 exit /b 1
"@

Set-Content -Path $TempBat -Value $BatContent -Encoding ASCII

Write-Host "Building primocache_filter.sys ($Config, WDK $KitVersion)..."
try {
    & cmd.exe /c "`"$TempBat`""
    if ($LASTEXITCODE -ne 0) {
        Write-Error "Driver build failed (exit code $LASTEXITCODE)."
        exit $LASTEXITCODE
    }
} finally {
    Remove-Item -Path $TempBat -ErrorAction SilentlyContinue
}

Write-Host "Build succeeded: $OutSys"
