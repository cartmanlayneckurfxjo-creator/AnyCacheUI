param(
    [string]$KitVersion = "10.0.19041.0",
    [string]$CertSubject = "CN=PrimoCacheCloneTest",
    [switch]$CreateCert,
    [switch]$VerifyInfOnly
)

$ErrorActionPreference = "Stop"
$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$SysPath = Join-Path $ScriptDir "build\primocache_filter.sys"
$InfPath = Join-Path $ScriptDir "primocache_filter.inf"
$KitRoot = "C:\Program Files (x86)\Windows Kits\10"

$SignTool = Join-Path $KitRoot "bin\$KitVersion\x64\signtool.exe"
$InfVerif = Join-Path $KitRoot "Tools\x64\infverif.exe"
if (-not (Test-Path $InfVerif)) {
    $InfVerif = Join-Path $KitRoot "Tools\$KitVersion\x64\infverif.exe"
}

if (Test-Path $InfVerif) {
    Write-Host "Running infverif on $InfPath..."
    & $InfVerif /v $InfPath
    Write-Host "infverif exit code: $LASTEXITCODE"
} else {
    Write-Warning "infverif.exe not found under $KitRoot\Tools; skipping INF validation."
}

if ($VerifyInfOnly) {
    exit 0
}

if (-not (Test-Path $SysPath)) {
    Write-Error "Driver binary not found at $SysPath. Run .\driver\build_driver.ps1 first."
    exit 1
}

if (-not (Test-Path $SignTool)) {
    Write-Error "signtool.exe not found at $SignTool"
    exit 1
}

$Cert = Get-ChildItem -Path "Cert:\CurrentUser\My" -CodeSigningCert |
    Where-Object { $_.Subject -eq $CertSubject } |
    Sort-Object NotAfter -Descending |
    Select-Object -First 1

if (-not $Cert) {
    if ($CreateCert) {
        Write-Host "Creating self-signed test certificate ($CertSubject) in Cert:\CurrentUser\My..."
        $Cert = New-SelfSignedCertificate `
            -Type CodeSigningCert `
            -Subject $CertSubject `
            -CertStoreLocation "Cert:\CurrentUser\My" `
            -NotAfter (Get-Date).AddYears(2)
    } else {
        Write-Error "No test certificate matching '$CertSubject' found. Re-run with -CreateCert to generate one."
        exit 1
    }
}

Write-Host "Signing $SysPath with thumbprint $($Cert.Thumbprint)..."
& $SignTool sign /v /fd SHA256 /sha1 $Cert.Thumbprint /s My $SysPath
if ($LASTEXITCODE -ne 0) {
    Write-Error "signtool failed (exit code $LASTEXITCODE)."
    exit $LASTEXITCODE
}

Write-Host "Embedded signature check:"
Get-AuthenticodeSignature $SysPath | Select-Object Status, StatusMessage, @{Name="Signer";Expression={$_.SignerCertificate.Subject}} | Format-List
Write-Host "Note: Self-signed certs show UnknownError until imported into the VM's Trusted Root + Trusted Publishers stores with testsigning enabled."
