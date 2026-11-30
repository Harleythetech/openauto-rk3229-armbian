<#
.SYNOPSIS
    Build a self-contained release tarball for a freshly flashed RK3229 board.

.DESCRIPTION
    Collects the cross-built binaries from dist/ and the board-side packaging
    into openauto-rk3229.tar.gz. On the board:

        tar -xzf openauto-rk3229.tar.gz
        sudo bash openauto/install-openauto.sh

    The tarball is also the off-line backup of what a working board is running:
    it holds the exact binaries, aasdk/aap_protobuf bundle, QML/IR/ALSA config,
    systemd units and the installer scripts.

.PARAMETER StageDir
    Directory with autoapp, btservice and openauto-runtime.tar.gz.
    Default: ./dist

.PARAMETER OutFile
    Output tarball. Default: <StageDir>\openauto-rk3229.tar.gz
#>
[CmdletBinding()]
param(
    [string] $StageDir = "",
    [string] $OutFile  = ""
)

$ErrorActionPreference = "Stop"

if (-not $PSScriptRoot) { $PSScriptRoot = Split-Path -Parent $MyInvocation.MyCommand.Path }
$repoRoot = Split-Path -Parent $PSScriptRoot
if (-not $StageDir) { $StageDir = Join-Path $repoRoot "dist" }
if (-not $OutFile)  { $OutFile  = Join-Path $StageDir "openauto-rk3229.tar.gz" }

function Fail([string] $Message) {
    Write-Host "ERROR: $Message" -ForegroundColor Red
    exit 1
}

# Flat layout: the installer looks for these names next to itself.
$sources = @(
    (Join-Path $StageDir "autoapp"),
    (Join-Path $StageDir "btservice"),
    (Join-Path $StageDir "openauto-runtime.tar.gz"),
    (Join-Path $repoRoot "packaging\eglfs.json"),
    (Join-Path $repoRoot "packaging\asound.conf"),
    (Join-Path $repoRoot "packaging\ir\rk322x-01.toml"),
    (Join-Path $repoRoot "packaging\ir\99-ir-receiver-keyboard.rules"),
    (Join-Path $repoRoot "packaging\systemd\openauto-app.service"),
    (Join-Path $repoRoot "packaging\systemd\openauto-btservice.service"),
    (Join-Path $repoRoot "packaging\initramfs\rtl8761bu-initramfs-firmware"),
    (Join-Path $repoRoot "packaging\firmware\rtl_bt\rtl8761bu_fw.bin"),
    (Join-Path $repoRoot "packaging\firmware\rtl_bt\rtl8761bu_config.bin"),
    (Join-Path $repoRoot "packaging\dts\rk322x-wlan-pwrseq.dtbo"),
    (Join-Path $PSScriptRoot "check-board.sh"),
    (Join-Path $PSScriptRoot "deploy-board-remote.sh"),
    (Join-Path $PSScriptRoot "install-openauto.sh")
) | ForEach-Object { [IO.Path]::GetFullPath($_) }

foreach ($source in $sources) {
    if (-not (Test-Path -LiteralPath $source)) { Fail "missing $source" }
}

$tar = Get-Command tar.exe -ErrorAction SilentlyContinue
if (-not $tar) { Fail "tar.exe not found (Windows 10+ ships bsdtar)" }

$tmp = Join-Path ([IO.Path]::GetTempPath()) ("oa-release-" + [guid]::NewGuid().ToString("N"))
$root = Join-Path $tmp "openauto"
New-Item -ItemType Directory -Path $root -Force | Out-Null

try {
    Write-Host "==> Collecting release files" -ForegroundColor Cyan
    foreach ($source in $sources) {
        Copy-Item -LiteralPath $source -Destination $root
    }

    $outDir = Split-Path -Parent $OutFile
    if ($outDir -and -not (Test-Path -LiteralPath $outDir)) {
        New-Item -ItemType Directory -Path $outDir -Force | Out-Null
    }

    Write-Host "==> Writing $OutFile" -ForegroundColor Cyan
    & $tar.Source -czf $OutFile -C $tmp openauto
    if ($LASTEXITCODE -ne 0) { Fail "tar failed with exit code $LASTEXITCODE" }
}
finally {
    Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
}

$size = [math]::Round((Get-Item -LiteralPath $OutFile).Length / 1MB, 1)
Write-Host "Release ready: $OutFile ($size MB)" -ForegroundColor Green
Write-Host "Board: tar -xzf $(Split-Path -Leaf $OutFile); sudo bash openauto/install-openauto.sh"
