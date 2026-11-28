# Cross-compiling OpenAuto for the RK3229 in Docker

`Dockerfile.cross` builds an armhf `autoapp` for Debian bookworm running on an
x86_64 host. It exists because the original `Dockerfile` pins
`--platform=linux/arm/v7`, which puts the *entire* toolchain under QEMU: every
`g++` invocation is translated from ARM to x86 and back. That is the dominant
cost of a build, not the compilation itself.

Nothing in the cross image runs armhf code. The armhf packages are installed for
their headers and shared objects only, and the code generators are native:

| Tool | Architecture | Why it is safe |
| --- | --- | --- |
| `g++` / `gcc` | amd64, cross-compiling | `crossbuild-essential-armhf` |
| `moc`, `rcc`, `uic` | **amd64** | Debian marks `qtbase5-dev-tools` `Multi-Arch: foreign`, so the amd64 copy satisfies the armhf package's dependency |
| `protoc` | **amd64** | `protobuf-compiler` is also `Multi-Arch: foreign` |
| Qt / Boost / FFmpeg / protobuf libs | armhf | every `-dev` package is `Multi-Arch: same`, so amd64 and armhf copies co-exist |

Generated code from `moc` and `protoc` is architecture-independent, so using the
native tools produces identical output to running them under emulation.

---

## Quick start

```bash
# Release build -> ./dist/autoapp and ./dist/btservice
docker buildx build --platform linux/amd64 -f Dockerfile.cross \
    --output type=local,dest=dist .

# Debug build
docker buildx build --platform linux/amd64 -f Dockerfile.cross \
    --build-arg BUILD_TYPE=Debug --output type=local,dest=dist .
```

Or build an image and copy the binary out of it:

```bash
docker build -f Dockerfile.cross -t openauto-cross:rk3229 .
docker create --name oa openauto-cross:rk3229
docker cp oa:/autoapp ./autoapp
docker rm oa
```

The `export` stage is declared **last** in the file, so `--output type=local` and
`docker build` both target it by default. The `runtime` stage sits before it and
must be selected explicitly with `--target runtime`.

The first build pulls roughly 1.5 GB of packages and compiles `aasdk` (which
vendors `aap_protobuf`) and OpenAuto. Later builds only recompile what changed,
because:

- `aasdk` builds in its own stage and is rarely touched.
- `/src/build-release` is excluded from the build context (`.dockerignore`), so
  `COPY . /src` does not wipe it and CMake recompiles incrementally.
- `RUN --mount=type=cache,target=/ccache` keeps `ccache` across builds. Pass
  `--build-arg BUILD_TYPE=Debug` and `Release` alternately and you still pay for
  a rebuild, because the flags differ — clear the cache with
  `docker buildx prune` if it gets large.

---

## The FFmpeg dependency

The build asserts that `libavcodec-dev:armhf` resolves to Jock's v4l2-request
build. Without it the whole DRM PRIME path in `FFmpegDrmVideoOutput.cpp` is dead
code and every frame is decoded on the CPU.

**How that build exposes hardware decode.** Verified against the installed
5.1.8 library with a small `avcodec` probe, because guessing this from symbol
names produced the wrong answer twice:

- There is **no** `h264_v4l2request` *decoder*. The build ships the `*_v4l2m2m`
  decoders plus the plain `h264` decoder.
- Hardware decode is reached through the **generic `h264` decoder**, whose
  `AVCodecHWConfig` advertises `AV_PIX_FMT_DRM_PRIME` with
  `AV_HWDEVICE_TYPE_DRM`. Attach a DRM `hw_device_ctx` and FFmpeg routes
  decoding through the v4l2-request hwaccel.
- `AV_PIX_FMT_DRM_PRIME` appears in `hw_configs`, **not** in `codec->pix_fmts`.
  Code that scans `pix_fmts` (as this project did) reports every hwaccel-capable
  decoder as software-only and silently falls back to CPU decode.

The `h264_v4l2request` string does exist in the `.so`, but only as part of the
v4l2-request HEVC/H.264 support code — grepping for it proves nothing, which is
why the preflight check no longer relies on it.

Two things make this work:

**Priority beats version, but the pin must be an origin pin.** Bookworm ships
FFmpeg `7:5.1.9-0+deb12u1`; the v4l2-request repo has
`7:5.1.8-0+deb12u1-v4l2request1`. On raw version comparison bookworm wins, so
5.1.8 needs a higher pin priority — and priority > 1000 is also what authorises
the "downgrade".

The obvious pin does **not** work:

```
Pin: version *v4l2request*     # parsed fine, matches NOTHING on apt 2.6.2
Pin-Priority: 1001
```

apt accepts it without a single warning, but every candidate stays at priority
500 and Debian 5.1.9 is chosen. Verified with `apt-cache policy`, which showed
`500` for all four `libavcodec-dev` candidates. The same is true of a regex pin
(`Pin: version /v4l2request/`) and of an exact version pin. Pinning by origin
does work:

```
Package: libavcodec* libavdevice* libavfilter* libavformat* libavutil* libpostproc* libswresample* libswscale*
Pin: origin "apt.undo.it"
Pin-Priority: 1001
```

`origin` here is the source hostname, not the Release file's `Origin:` field, and
the port is not part of the match.

**The pin is not the real guarantee.** The `apt-get install` requests the libav
packages with `=7:5.1.8-0+deb12u1-v4l2request1` explicitly. Note the `7:` epoch
— apt requires it to match a version, while `.deb` *filenames* omit it (which is
why the filenames in `FFMPEG_DEBS` in `build.sh` read
`libavcodec59_5.1.8-0+deb12u1-v4l2request1_armhf.deb`). Passing the version
without the epoch fails immediately with `Version '...' for 'libavcodec59:armhf'
was not found`.

Versioning explicitly matters because a pin that stops matching degrades
silently — the build succeeds against 5.1.9 and only fails at runtime, on the
board, as "hardware decode never engages". An explicit version turns a missing
package into an immediate build failure. Both the `-dev` and runtime packages are
versioned: the `-dev` packages depend on the runtime libraries at
`(= exact version)`, so asking for only `-dev` lets apt pull 5.1.9 runtime libs
and the install aborts with held broken packages.

The stage then asserts the outcome: no non-`v4l2request` libav package is
installed, and `pkg-config --modversion libavcodec` resolves to the armhf copy.

**No sysroot relocation.** Because `dpkg --add-architecture armhf` installs the
packages at their real multiarch paths (`/usr/include/arm-linux-gnueabihf`,
`/usr/lib/arm-linux-gnueabihf`), the absolute paths inside `libavcodec.pc` are
already correct. Nothing needs `PKG_CONFIG_SYSROOT_DIR`; only
`PKG_CONFIG_LIBDIR` is set, so `pkg-config` reads armhf `.pc` files instead of
the amd64 ones.

If you would rather keep the repo list out of the image, `build.sh` still works
on a native armhf machine and downloads the same packages into
`/opt/rk322x-sysroot`. `scripts/fetch-ffmpeg-sysroot.ps1` fetches them on
Windows for inspection.

---

## Why `build.sh` is not used inside the image

`build.sh` is the on-device path. It probes for dependencies interactively,
re-downloads the FFmpeg sysroot into `/opt/rk322x-sysroot`, and then points
`CMAKE_PREFIX_PATH` at that sysroot. In this image the armhf packages are
already installed via apt, so running it would either re-download 18 MB per
build or shadow the apt-managed libraries with a second copy whose `.pc` files
point at `/usr`. The Dockerfile therefore calls CMake directly with the same
options `build.sh` would use:

```
-DNOPI=ON -DUSE_FFMPEG_DRM=ON -DCMAKE_BUILD_TYPE=Release
```

Keep the two in sync if you add a new CMake option.

---

## Deploying

`autoapp` links against `libavcodec.so.59` from Jock's repo. On the board:

```bash
ffmpeg -hide_banner -hwaccels | grep v4l2request   # must be present
ldd /usr/local/bin/autoapp | grep avcodec          # must be libavcodec.so.59
```

If `ldd` shows no `libavcodec`, the binary will not start at all, so a silent
failure at runtime almost always means the wrong FFmpeg is installed rather than
a decode problem.

Before launching, run the preflight check on the board. It verifies the aasdk
SONAME, the `v4l2request` hwaccel, DRM/V4L2/render-node access, the EGLFS config,
and full link resolution — each of which otherwise fails silently or as an
opaque startup error:

```bash
scp dist/autoapp dist/btservice root@<board>:/usr/local/bin/
scp scripts/check-board.sh root@<board>:/tmp/
ssh root@<board> sh /tmp/check-board.sh
```

It exits non-zero when anything is wrong, so it is safe to use in a deploy
script.

### Two settings that look harmless and are not

Both of these were found on real RK3229 hardware, where the UI came up either
on the CPU or not at all:

1. **The GUI user must be in the `render` group.** `/dev/dri/card0` is the
   display controller; it has no GPU. Mesa reaches the Mali-400 through kmsro,
   which opens the render node `/dev/dri/renderD128` — owned by
   `root:render`, mode `0660`. Without that group Mesa cannot open it and
   silently falls back to llvmpipe. The Qt log then says
   `Running on a software rasterizer (LLVMpipe)`, and everything still works,
   just on the CPU.

   ```bash
   sudo usermod -aG render <user>   # log out/in, or run through `sg render`
   ```

2. **`"pbuffers"` must be `false` in `eglfs.json`.** Qt EGLFS requests
   `EGL_PBUFFER_BIT` when pbuffers are enabled, but lima only advertises
   window configs. `eglChooseConfig()` then matches nothing and Qt prints
   `Cannot find EGLConfig, returning null config` — which reads like a driver
   fault. `packaging/eglfs.json` sets it to `false`; the `.deb` installs it as
   `/etc/eglfs.json`.

Together these take the board from CPU rasterisation to `rockchip_dri.so`
(kmsro → lima) driving the display.

**Watch the aasdk SONAME.** `autoapp` and `btservice` need `libaasdk.so.2026`
and `libaap_protobuf.so.2026`. That number is **not** derived from the git tag:
with no version override, aasdk's `CMakeLists.txt` falls back to date-based
versioning and sets `SOVERSION` to the **year at build time in UTC**. The
artefacts here read `libaasdk.so.2026.11.28+git.<sha>` precisely because they
were built on 2026-11-28 — the full version tracks the build day, the SONAME
only the year.

Consequences worth knowing before you deploy:

- An aasdk already on the board that was built in an earlier year has a
  different SONAME (`libaasdk.so.2025`, say). The new `autoapp` then fails to
  start with a missing `libaasdk.so.2026`, even though the source is identical.
- Rebuilding aasdk on the board with a plain `cmake ..` reproduces `2026` for
  the rest of this year, which is why building from source on the board is the
  safe move rather than copying only the binary.
- If you want this stable across year boundaries, pass the same
  `-DAASDK_VERSION_OVERRIDE=4.1.20260427` to both builds. The container accepts
  it as a build arg:

  ```bash
  docker buildx build -f Dockerfile.cross --target export \
      --build-arg AASDK_VERSION_OVERRIDE=4.1.20260427 \
      --output type=local,dest=dist .
  ```

  The SONAME then becomes `libaasdk.so.4` and stops moving. Pass the same flag
  to the `cmake` invocation when building aasdk on the board, or the two will
  disagree again.

Check what you actually have with:

```bash
ldd /usr/local/bin/autoapp | grep -E 'aasdk|aap_protobuf'
```

`libaasdk` and `libaap_protobuf` are produced by the same build, so their
SONAMEs always agree with each other — a mismatch can only be between the
binary and the board, never between those two.

For a deployable image including the armhf runtime dependencies:

```bash
docker buildx build -f Dockerfile.cross --target runtime \
    -t openauto-runtime:rk3229 --load .
```

## Building a .deb

The default target exports bare binaries. To produce a Debian package instead,
run `cpack` in the build stage and pass the release string — without it the
filename comes out as `openauto_<version>_unknown_armhf.deb`:

```bash
docker buildx build -f Dockerfile.cross --target build \
    --build-arg DISTRO_DEB_RELEASE=1+deb12u1 \
    --output type=cacheonly .
```

`DISTRO_DEB_RELEASE` is parsed by `cmake_modules/DebPackageFilename.cmake` to
derive both the suite version and the release: `1+deb12u1` yields
`deb12u1` in the filename. `DISTRO_DEB_SUITE` is set from `DEBIAN_SUITE`
automatically — it must be, because the module otherwise shells out to
`lsb_release`, which is absent from the image and calls `message(FATAL_ERROR)`.

That stage runs under `linux/arm/v7` and is only for `docker save`/`docker load`
onto the board; expect it to be slow if it ever needs to execute anything.

---

## Troubleshooting

**`qtbase5-dev-tools` conflict, or `moc` fails with "Exec format error"**
The image asserts `moc` and `protoc` are `X86-64` via `readelf` and fails the
build immediately with an explicit message if they are not. If that happens, the
multiarch dependency resolved to the armhf tool package; install
`qtbase5-dev-tools` explicitly as the native package and re-check
`/usr/lib/qt5/bin/moc`.

**`libx264.so.164, needed by libavcodec.so, not found`**
The transitive dependency path is missing. The toolchain file sets
`-Wl,-rpath-link,/usr/lib/arm-linux-gnueabihf` for exactly this.

**`libavcodec-dev:armhf` resolved to Debian's 5.1.9 / `E: held broken packages`**
The FFmpeg pin stopped matching. Check what apt actually sees:

```bash
docker run --rm -it openauto-cross:rk3229 bash -c \
  'apt-cache policy libavcodec-dev:armhf'
```

If the v4l2-request candidate shows `500` rather than `1001`, the origin pin is
not applying — remember `Pin: version ...` never works on apt 2.6.2, only
`Pin: origin` does. The build stage fails loudly rather than producing a binary
with a dead DRM PRIME path, so you will not get a silently broken artefact.

**`Could not find aasdk`**
`aasdk` is installed under `/usr` (`/usr/lib/libaasdk.so`, `/usr/include/aasdk`),
which is the first prefix `Findaasdk.cmake` searches. If you move the install
prefix, also pass `-DCMAKE_PREFIX_PATH=/your/prefix`. Note that
`Findaasdk.cmake` short-circuits to "cached" if `AASDK_LIB_DIRS` or
`AASDK_INCLUDE_DIRS` are set on the command line, and that branch skips the
`INTERFACE` target — pass `AASDK_LIB_DIR` and `AASDK_INCLUDE_DIR` instead if you
need to override it.

**`aap_protobuf/service/...: No such file or directory`**
The sources include `<aasdk/...>` and `<aap_protobuf/...>`, so the *parent* of
each package directory must be on the include path. `Findaasdk.cmake` and
`Findaap_protobuf.cmake` both return the package directory itself
(`/usr/include/aap_protobuf`, not `/usr/include`). That only works because gcc
searches `/usr/include` implicitly; installing to `/usr/local/include` fails.
This is why the `deps` stage installs with `--prefix /usr`. If you change it,
pass `-DAAP_PROTOBUF_INCLUDE_DIR=/your/prefix/include` and
`-DAASDK_INCLUDE_DIR=/your/prefix/include` to CMake.

**Linker errors mentioning x86-64**
A dependency project ignored `CMAKE_TOOLCHAIN_FILE` and produced a host library.
The `deps` stage verifies with `readelf` that every installed `.so` is an ARM
object, so the build stops at the actual culprit rather than at the final link.
