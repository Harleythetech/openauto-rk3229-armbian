# Downloads the Jock / apt.undo.it FFmpeg 5.1.8 v4l2request armhf packages and
# extracts them into a CMake-usable sysroot for cross-compiling OpenAuto.
#
# Usage:
#   .\scripts\fetch-ffmpeg-sysroot.ps1                # download + extract + verify
#   .\scripts\fetch-ffmpeg-sysroot.ps1 -Verify        # verify an existing sysroot
#   .\scripts\fetch-ffmpeg-sysroot.ps1 -OutDir D:\x   # custom destination

[CmdletBinding()]
param(
    [string]$Ver    = "5.1.8-0+deb12u1-v4l2request1",
    [string]$Base   = "http://apt.undo.it:7242/pool/main/f/ffmpeg",
    [string]$OutDir = (Join-Path $PSScriptRoot "..\sysroot\rk322x"),
    [switch]$Verify,
    [switch]$KeepDebs
)

$ErrorActionPreference = "Stop"
$Triple = "arm-linux-gnueabihf"

# -dev packages ship the .so symlink + headers; the plain packages ship the real
# .so.N object. BOTH are required or the linker fails with "cannot find -lavcodec".
$Pkgs = @(
    'libavcodec-dev', 'libavcodec59',
    'libavdevice-dev', 'libavdevice59',
    'libavfilter-dev', 'libavfilter8',
    'libavformat-dev', 'libavformat59',
    'libavutil-dev', 'libavutil57',
    'libpostproc-dev', 'libpostproc56',
    'libswresample-dev', 'libswresample4',
    'libswscale-dev', 'libswscale6'
)

function Test-Sysroot([string]$root) {
    $lib = Join-Path $root "usr\lib\$Triple"
    $inc = Join-Path $root "usr\include\$Triple"

    $checks = @(
        @{ Name = 'libavcodec.so';           Path = Join-Path $lib 'libavcodec.so' },
        @{ Name = 'libavcodec.so.59*';       Path = (Join-Path $lib 'libavcodec.so.59*') },
        @{ Name = 'libavformat.so';          Path = Join-Path $lib 'libavformat.so' },
        @{ Name = 'libavutil.so';            Path = Join-Path $lib 'libavutil.so' },
        @{ Name = 'libswscale.so';           Path = Join-Path $lib 'libswscale.so' },
        @{ Name = 'libswresample.so';        Path = Join-Path $lib 'libswresample.so' },
        @{ Name = 'libavcodec.pc';           Path = (Join-Path $lib 'pkgconfig\libavcodec.pc') },
        @{ Name = 'include/avcodec/avcodec.h'; Path = (Join-Path $inc 'libavcodec\avcodec.h') },
        @{ Name = 'include/avutil/hwcontext_drm.h'; Path = (Join-Path $inc 'libavutil\hwcontext_drm.h') }
    )

    $ok = $true
    foreach ($c in $checks) {
        $found = @(Get-ChildItem -Path $c.Path -ErrorAction SilentlyContinue).Count -gt 0
        if ($found) { Write-Host ("  [ok]   {0}" -f $c.Name) -ForegroundColor Green }
        else        { Write-Host ("  [MISS] {0}" -f $c.Name) -ForegroundColor Red; $ok = $false }
    }

    # The whole point of this fork: confirm the v4l2-request decoders are compiled in.
    $so = Get-ChildItem -Path (Join-Path $lib 'libavcodec.so.59.*') -ErrorAction SilentlyContinue |
          Sort-Object Length -Descending | Select-Object -First 1
    if ($so) {
        $bytes = [IO.File]::ReadAllBytes($so.FullName)
        $ascii = [Text.Encoding]::ASCII.GetString($bytes)
        foreach ($sym in 'h264_v4l2request', 'hevc_v4l2request', 'v4l2_request') {
            if ($ascii.Contains($sym)) { Write-Host ("  [ok]   symbol {0}" -f $sym) -ForegroundColor Green }
            else { Write-Host ("  [MISS] symbol {0}  <-- NOT the v4l2request build" -f $sym) -ForegroundColor Red; $ok = $false }
        }
    }

    # libavutil57 carries the DRM PRIME hwframe machinery.
    $ut = Get-ChildItem -Path (Join-Path $lib 'libavutil.so.57.*') -ErrorAction SilentlyContinue |
          Sort-Object Length -Descending | Select-Object -First 1
    if ($ut) {
        $ascii = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($ut.FullName))
        if ($ascii.Contains('drm_prime')) { Write-Host "  [ok]   symbol drm_prime" -ForegroundColor Green }
        else { Write-Host "  [MISS] symbol drm_prime" -ForegroundColor Red; $ok = $false }
    }

    return $ok
}

if ($Verify) {
    Write-Host "Verifying sysroot: $OutDir" -ForegroundColor Cyan
    $ok = Test-Sysroot $OutDir
    if (-not $ok) { Write-Host "`nSysroot is incomplete." -ForegroundColor Red; exit 1 }
    Write-Host "`nSysroot OK." -ForegroundColor Green
    exit 0
}

$OutDir   = [IO.Path]::GetFullPath($OutDir)
$DebDir   = Join-Path $OutDir "debs"
$StageDir = Join-Path $OutDir ".stage"

Write-Host "FFmpeg sysroot fetch" -ForegroundColor Cyan
Write-Host "  version : $Ver"
Write-Host "  source  : $Base"
Write-Host "  target  : $OutDir"
Write-Host ""

if (-not (Get-Command tar -ErrorAction SilentlyContinue)) {
    throw "tar.exe not found. Windows 10 1803+ ships bsdtar; it reads .deb (ar) archives."
}

New-Item -ItemType Directory -Force -Path $DebDir | Out-Null

# ---- download -------------------------------------------------------------
foreach ($p in $Pkgs) {
    $file = "${p}_${Ver}_armhf.deb"
    $dest = Join-Path $DebDir $file

    if ((Test-Path $dest) -and (Get-Item $dest).Length -gt 0) {
        Write-Host "  skip $file (cached)"
        continue
    }

    Write-Host "  get  $file" -NoNewline
    curl.exe -sSL --fail --retry 3 --retry-delay 2 --max-time 180 "$Base/$file" -o $dest
    if ($LASTEXITCODE -ne 0) { throw "download failed ($LASTEXITCODE): $Base/$file" }
    Write-Host ("  {0:N0} KB" -f ((Get-Item $dest).Length / 1KB)) -ForegroundColor DarkGray
}

# ---- extract --------------------------------------------------------------
Write-Host "`nExtracting..." -ForegroundColor Cyan
foreach ($deb in Get-ChildItem (Join-Path $DebDir '*.deb')) {
    # A .deb is an `ar` archive containing debian-binary, control.tar.*, data.tar.*
    # bsdtar reads the ar container directly, so no dpkg needed.
    Remove-Item -Recurse -Force $StageDir -ErrorAction SilentlyContinue
    New-Item -ItemType Directory -Force -Path $StageDir | Out-Null

    tar -xf $deb.FullName -C $StageDir data.tar.xz 2>$null
    if ($LASTEXITCODE -ne 0) {
        tar -xf $deb.FullName -C $StageDir data.tar.gz 2>$null
        if ($LASTEXITCODE -ne 0) { throw "cannot find data.tar.* in $($deb.Name)" }
        $payload = Join-Path $StageDir 'data.tar.gz'
    } else {
        $payload = Join-Path $StageDir 'data.tar.xz'
    }

    tar -xf $payload -C $OutDir
    if ($LASTEXITCODE -ne 0) { throw "extract failed: $($deb.Name)" }
    Write-Host "  ok   $($deb.Name)"
}
Remove-Item -Recurse -Force $StageDir -ErrorAction SilentlyContinue

# Runtime .so files are read-only after extraction; that breaks re-extraction.
Get-ChildItem -Path (Join-Path $OutDir "usr\lib\$Triple") -Filter "*.so*" -ErrorAction SilentlyContinue |
    ForEach-Object { $_.IsReadOnly = $false }

if (-not $KeepDebs) {
    Write-Host "`nRemoving cached .deb files (-KeepDebs to retain)"
    Remove-Item -Recurse -Force $DebDir
}

# ---- verify ---------------------------------------------------------------
Write-Host "`nVerifying..." -ForegroundColor Cyan
$ok = Test-Sysroot $OutDir

Write-Host ""
if ($ok) {
    Write-Host "Sysroot ready: $OutDir" -ForegroundColor Green
    Write-Host ""
    Write-Host "Point CMake at it with:" -ForegroundColor Yellow
    Write-Host "  `$env:RK322X_SYSROOT = '$OutDir'"
    Write-Host "  `$env:PKG_CONFIG_SYSROOT_DIR = '$OutDir'"
    Write-Host "  `$env:PKG_CONFIG_LIBDIR = '$OutDir\usr\lib\$Triple\pkgconfig'"
} else {
    Write-Host "Sysroot incomplete - see [MISS] lines above." -ForegroundColor Red
    exit 1
}
