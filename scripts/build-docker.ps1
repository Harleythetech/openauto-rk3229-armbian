<#
.SYNOPSIS
    Cross-compile OpenAuto for the RK3229 (armhf, Debian bookworm) in Docker.

.DESCRIPTION
    Wrapper around `docker buildx build -f Dockerfile.cross`. The build runs
    entirely on the native x86_64 toolchain - no QEMU - so it is roughly an
    order of magnitude faster than the `--platform linux/arm/v7` Dockerfile.

    Artefacts are exported to ./dist: autoapp and btservice.

.PARAMETER DebugBuild
    Build with CMAKE_BUILD_TYPE=Debug (-g -O0). Uses a separate ccache entry,
    so switching between Release and Debug does not thrash the cache.
    (Named DebugBuild, not Debug: -Debug is a PowerShell common parameter.)

.PARAMETER OutDir
    Where to put the binaries. Default: ./dist

.PARAMETER NoCache
    Ignore all build cache and rebuild from scratch. This is *not* the same as
    clearing the ccache mount; add -ClearCcache for that.

.PARAMETER ClearCcache
    Delete the ccache volume before building.

.PARAMETER RuntimeImage
    Also build the deployable armhf runtime image (runs under QEMU, slow) and
    tag it. Requires a running binfmt registration for arm/v7.

.PARAMETER Tag
    Tag for the runtime image. Default: openauto-runtime:rk3229

.EXAMPLE
    ./scripts/build-docker.ps1

.EXAMPLE
    ./scripts/build-docker.ps1 -DebugBuild

.EXAMPLE
    ./scripts/build-docker.ps1 -ClearCcache -RuntimeImage
#>
[CmdletBinding()]
param(
    [switch] $DebugBuild,
    [string] $OutDir = "dist",
    [switch] $NoCache,
    [switch] $ClearCcache,
    [switch] $RuntimeImage,
    [string] $Tag = "openauto-runtime:rk3229"
)

$ErrorActionPreference = "Stop"

$repoRoot = Split-Path -Parent $PSScriptRoot
Set-Location $repoRoot

$dockerfile = Join-Path $repoRoot "Dockerfile.cross"
if (-not (Test-Path $dockerfile)) {
    throw "Dockerfile.cross not found at $dockerfile"
}

if (-not (Get-Command docker -ErrorAction SilentlyContinue)) {
    throw "docker is not on PATH. Start Docker Desktop and re-run."
}

docker info --format '{{.ServerVersion}}' 2>&1 | Out-Null
if ($LASTEXITCODE -ne 0) {
    throw "Docker daemon is not reachable. Start Docker Desktop and re-run."
}

$buildType = if ($DebugBuild) { "Debug" } else { "Release" }

# A local ccache volume would be faster than the BuildKit cache mount, but the
# mount needs no setup. `--no-cache` does NOT clear a cache mount, so clearing
# the compiler cache is a separate, explicit action.
if ($ClearCcache) {
    Write-Host "==> Clearing BuildKit exec cache mounts (ccache)" -ForegroundColor Cyan
    docker buildx prune -f --filter type=exec.cachemount
    if ($LASTEXITCODE -ne 0) { throw "ccache clear failed" }
}

$buildArgs = @(
    "buildx", "build",
    "--platform", "linux/amd64",
    "-f", $dockerfile,
    "--target", "export",
    "--output", "type=local,dest=$OutDir",
    "--build-arg", "BUILD_TYPE=$buildType",
    "--progress", "plain"
)

if ($NoCache) { $buildArgs += "--no-cache" }

Write-Host "==> Building OpenAuto ($buildType, armhf) -> $OutDir" -ForegroundColor Cyan
Write-Host "    docker $($buildArgs -join ' ') ." -ForegroundColor DarkGray

& docker @buildArgs .
if ($LASTEXITCODE -ne 0) { throw "build failed (exit $LASTEXITCODE)" }

$autoapp = Join-Path $OutDir "autoapp"
if (-not (Test-Path $autoapp)) {
    throw "build reported success but $autoapp is missing"
}

Write-Host ""
Write-Host "==> Artefacts" -ForegroundColor Green
Get-ChildItem $OutDir | ForEach-Object {
    "    {0,-12} {1,10:N0} bytes" -f $_.Name, $_.Length
}

if ($RuntimeImage) {
    Write-Host ""
    Write-Host "==> Building runtime image $Tag (QEMU, this is slow)" -ForegroundColor Cyan
    docker buildx build --platform linux/arm/v7 -f $dockerfile `
        --target runtime -t $Tag --load .
    if ($LASTEXITCODE -ne 0) { throw "runtime image build failed" }
    Write-Host "    docker run --rm --device /dev/dri -v /dev/video0:/dev/video0 $Tag" -ForegroundColor DarkGray
}

Write-Host ""
Write-Host "Deploy:" -ForegroundColor Green
Write-Host "    scp $OutDir/autoapp $OutDir/btservice root@<board>:/usr/local/bin/" -ForegroundColor DarkGray
Write-Host "    # autoapp needs libaasdk.so.2026 + libaap_protobuf.so.2026 on the board;" -ForegroundColor DarkGray
Write-Host "    # see docs/DOCKER-CROSS-BUILD.md if your aasdk SONAME differs." -ForegroundColor DarkGray
