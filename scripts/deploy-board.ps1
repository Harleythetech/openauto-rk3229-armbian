<#
.SYNOPSIS
    Deploy the cross-built OpenAuto binaries to an RK3229 board over SSH.

.DESCRIPTION
    Uploads dist/autoapp, dist/btservice, the aasdk/aap_protobuf runtime bundle,
    the systemd units and scripts/deploy-board-remote.sh, then runs the remote
    installer as root. The remote installer is idempotent, so this is safe to
    re-run after every rebuild. openauto-app.service is enabled and restarted,
    so the UI comes back after a crash or reboot.

    It also performs the two steps that are easy to miss and fail silently on
    this hardware:
      * adds the GUI user to the "render" group, so Mesa can open
        /dev/dri/renderD128 and reach the Mali-400 instead of using llvmpipe;
      * installs eglfs.json with "pbuffers": false, because lima exposes no
        EGL pbuffer config and Qt otherwise fails with "Cannot find EGLConfig".

.PARAMETER Board
    user@host of the board. Default: harleyyyu@10.10.1.215

.PARAMETER SshPort
    SSH port. Default: 22

.PARAMETER Password
    SSH/sudo password. Defaults to $env:OPENOA_BOARD_PASSWORD. Omit it when the
    board has your key installed.

.PARAMETER HostKey
    Expected host key, e.g. SHA256:B0bTlw... . Strongly recommended: without it
    -batch refuses the connection rather than trusting an unknown key. Run
    `plink -v <board> exit` once to print the fingerprint.

.PARAMETER GuiUser
    Account that runs the GUI. Default: the SSH login user.

.PARAMETER RefreshLibs
    Rebuild dist/openauto-runtime.tar.gz from the deps image even if it exists.

.PARAMETER StageDir
    Local directory holding the artefacts. Default: ./dist

.EXAMPLE
    $env:OPENOA_BOARD_PASSWORD = 'secret'
    ./scripts/deploy-board.ps1 -HostKey SHA256:B0bTlwITCNCl6WNeyRD48dOWuIG5gHO5/S8xxK5E7wo

.EXAMPLE
    ./scripts/deploy-board.ps1 -Board root@10.10.1.215 -RefreshLibs -HostKey SHA256:...
#>
[CmdletBinding()]
param(
    [string] $Board     = "harleyyyu@10.10.1.215",
    [int]    $SshPort   = 22,
    [string] $Password  = $env:OPENOA_BOARD_PASSWORD,
    [string] $HostKey   = "",
    [string] $GuiUser   = "",
    [switch] $RefreshLibs,
    [string] $StageDir  = ""
)

$ErrorActionPreference = "Stop"

# $PSScriptRoot is not populated while evaluating param defaults in every host,
# so resolve the repo root here instead.
if (-not $PSScriptRoot) { $PSScriptRoot = Split-Path -Parent $MyInvocation.MyCommand.Path }
$repoRoot = Split-Path -Parent $PSScriptRoot
if (-not $StageDir) { $StageDir = Join-Path $repoRoot "dist" }

function Fail([string] $Message) {
    Write-Host "ERROR: $Message" -ForegroundColor Red
    exit 1
}

# --------------------------------------------------------------------------
# Locate the SSH tooling. plink is used when available because it is the only
# one of the two that can take a password non-interactively on Windows.
# --------------------------------------------------------------------------
$plink = (Get-Command plink.exe -ErrorAction SilentlyContinue).Source
$pscp  = (Get-Command pscp.exe  -ErrorAction SilentlyContinue).Source
if (-not $plink) {
    $plink = "C:\Program Files\PuTTY\plink.exe"
    $pscp  = "C:\Program Files\PuTTY\pscp.exe"
}
if (-not (Test-Path $plink)) { Fail "plink.exe not found. Install PuTTY or put it on PATH." }
if (-not (Test-Path $pscp))  { Fail "pscp.exe not found. Install PuTTY or put it on PATH." }

$StageDir = [IO.Path]::GetFullPath($StageDir)
foreach ($f in @("autoapp", "btservice")) {
    if (-not (Test-Path (Join-Path $StageDir $f))) {
        Fail "$StageDir\$f missing. Build first: ./scripts/build-docker.ps1"
    }
}

$remoteUser = if ($Board -match "@") { $Board.Split("@")[0] } else { "" }
if (-not $GuiUser) { $GuiUser = $remoteUser }
if (-not $GuiUser) { Fail "Cannot infer GUI user; pass -GuiUser." }

# --------------------------------------------------------------------------
# Runtime bundle: libaasdk + libaap_protobuf as built in the deps stage.
# Keeping the exact .so files avoids SONAME/ABI drift with a board-side build.
# --------------------------------------------------------------------------
$bundle = Join-Path $StageDir "openauto-runtime.tar.gz"
if ($RefreshLibs -or -not (Test-Path $bundle)) {
    Write-Host "==> Building aasdk runtime bundle" -ForegroundColor Cyan
    Push-Location $repoRoot
    try {
        docker buildx build --platform linux/amd64 -f Dockerfile.cross --target deps -t oa-deps:libs --load . | Out-Null
        if ($LASTEXITCODE -ne 0) { Fail "docker build (deps) failed" }
        $mount = "$StageDir`:/out"
        docker run --rm --platform linux/amd64 -v $mount oa-deps:libs sh -c @'
set -e
rm -rf /tmp/pkg
mkdir -p /tmp/pkg/usr/local/lib /tmp/pkg/etc
cp -a /usr/lib/libaasdk.so* /usr/lib/libaap_protobuf.so* /tmp/pkg/usr/local/lib/
cp -a /etc/aasdk /tmp/pkg/etc/
tar -C /tmp/pkg -czf /out/openauto-runtime.tar.gz .
'@
        if ($LASTEXITCODE -ne 0) { Fail "failed to build $bundle" }
    } finally {
        Pop-Location
    }
}

# --------------------------------------------------------------------------
# Upload
# --------------------------------------------------------------------------
$stage = "/tmp/oa-deploy"
$hostPart = if ($Board -match "@") { $Board } else { $Board }

$common = @("-ssh", "-batch", "-P", "$SshPort")
if ($HostKey) { $common += @("-hostkey", $HostKey) }
if ($Password) { $common += @("-pw", $Password) }

Write-Host "==> Preparing $stage on $hostPart" -ForegroundColor Cyan
& $plink @common $hostPart "rm -rf $stage && mkdir -p $stage"
if ($LASTEXITCODE -ne 0) {
    Write-Host ""
    Write-Host "Could not connect. If this is the first run, pin the key with:" -ForegroundColor Yellow
    Write-Host "  & '$plink' -ssh -batch -v $hostPart exit   # prints the SHA256 fingerprint" -ForegroundColor Yellow
    Write-Host "then pass it as -HostKey SHA256:..." -ForegroundColor Yellow
    exit 1
}

$uploads = @(
    (Join-Path $StageDir "autoapp"),
    (Join-Path $StageDir "btservice"),
    $bundle,
    (Join-Path $repoRoot "packaging\eglfs.json"),
    (Join-Path $repoRoot "packaging\asound.conf"),
    (Join-Path $repoRoot "packaging\ir\rk322x-01.toml"),
    (Join-Path $repoRoot "packaging\ir\99-ir-receiver-keyboard.rules"),
    (Join-Path $repoRoot "packaging\systemd\openauto-btservice.service"),
    (Join-Path $repoRoot "packaging\systemd\openauto-app.service"),
    (Join-Path $repoRoot "packaging\initramfs\rtl8761bu-initramfs-firmware"),
    (Join-Path $repoRoot "packaging\firmware\rtl_bt\rtl8761bu_fw.bin"),
    (Join-Path $repoRoot "packaging\firmware\rtl_bt\rtl8761bu_config.bin"),
    (Join-Path $repoRoot "packaging\dts\rk322x-wlan-pwrseq.dtbo"),
    (Join-Path $PSScriptRoot "check-board.sh"),
    (Join-Path $PSScriptRoot "deploy-board-remote.sh")
) | ForEach-Object { [IO.Path]::GetFullPath($_) }

foreach ($u in $uploads) {
    if (-not (Test-Path $u)) { Fail "missing $u" }
}

Write-Host "==> Uploading $($uploads.Count) files" -ForegroundColor Cyan
& $pscp @common @uploads "$hostPart`:$stage/"
if ($LASTEXITCODE -ne 0) { Fail "upload failed" }

# --------------------------------------------------------------------------
# Install (sudo). The password, when present, is piped to sudo -S so it never
# appears in the process list or in the remote command line.
# --------------------------------------------------------------------------
$remote = "sudo -S -p '' bash $stage/deploy-board-remote.sh $stage $GuiUser"
Write-Host "==> Running remote installer as root" -ForegroundColor Cyan
if ($Password) {
    $Password | & $plink @common $hostPart $remote
} else {
    & $plink @common $hostPart "sudo bash $stage/deploy-board-remote.sh $stage $GuiUser"
}
if ($LASTEXITCODE -ne 0) { Fail "remote install failed" }

Write-Host ""
Write-Host "Deployed. Check with:  ssh $hostPart systemctl status openauto-app" -ForegroundColor Green
