# OpenAuto for RK3229 / Rockchip

Turn a cheap RK3229 TV box running Armbian into a wired Android Auto head unit.

This is a fork of [OpenAuto](https://github.com/opencardev/openauto) tuned for Rockchip RK3229-class hardware: hardware H.264 decode, EGLFS/DRM output, the stock IR remote, onboard WiFi and Bluetooth in a single process.

**Latest release:** [oark322x-3.3.0](https://github.com/Harleythetech/openauto-rk3229-armbian/releases/tag/oark322x-3.3.0) · *not an OS image — it is an installer bundle for a freshly flashed Armbian rk322x-box install.*

---

## What this is

- Android Auto over **USB** (wired). No wireless Android Auto.
- A self-contained QML UI built for a **1280×720** panel and a **d-pad IR remote**, with touch and USB keyboard support.
- H.264 decoded by **RKVDEC through `v4l2-request`**, handed to **FFmpeg DRM** for low-latency output on a 4-core Cortex-A7.
- **Bluetooth inside `autoapp`** — pairing agent, A2DP sink and the Android Auto RFCOMM service all live in one process. There is no separate `openauto-btservice` to manage.
- **Onboard WiFi** (ESP8089, 2.4 GHz) with a full settings page: scan, connect, forget, hidden networks.

It is not a certified product. It is a working reference build for this hardware.

## Tested setup

| | |
|---|---|
| Box | MXQ_RK3229_EMCP_V4.0 — RK3229, 1 GB RAM, 8 GB eMMC, Mali-400MP2 |
| OS | Armbian 24.2.5, board `rk322x-box`, branch `current` |
| Kernel | `6.6.22-current-rockchip` (lima, `v4l2-request`/RKVDEC, `gpio_ir_recv`) |
| Display | 1280×720 HDMI, EGLFS |
| Input | Stock RK322x IR remote (NEC) |
| WiFi | Onboard ESP8089, 2.4 GHz only, 26 MHz crystal |
| Bluetooth | TP-Link UB500 USB dongle (RTL8761BU) |

Other Rockchip SoCs with a stateless V4L2 H.264 decoder and KMS/DRM should work, but they are untested. See [Known limits](#known-limits).

## Features

**Video and audio**
- Hardware H.264 decode (RKVDEC via `v4l2-request`) with FFmpeg DRM output.
- 480p → 1080p, up to 60 FPS, depending on the phone and the source.
- Audio for the Media, System and Speech channels through RtAudio/ALSA (`dmix`).
- EGLFS on KMS/DRM — no compositor in the path.

**Bluetooth and media**
- Pair from the phone; the head unit runs the pairing agent.
- A2DP sink with the stream kept owned so playback does not cut out.
- The phone's own volume is honoured instead of being overdriven.
- Media controls drive phone playback; the music page detects the audio source.
- One-line system notifications for Bluetooth connections/media, USB drives and Android Auto.

**WiFi**
- Radio on/off, live adapter status and IP address.
- Scan with security, signal and saved state; the list re-polls every 15 s.
- Connect / Disconnect per network, two-tap **Forget** for saved profiles.
- **Hidden Network** join for SSIDs the scan cannot see.
- On-screen keyboard for passphrases, driven by the d-pad or touch.
- The status bar shows the connected SSID, hidden networks included.

**UI and boot**
- Full-screen QML UI scaled for 1280×720, car-sized buttons and sliders.
- LHD/RHD: the local UI mirrors for right-hand drive and the choice is sent to Android Auto.
- 12/24-hour clock, real debug category, volume and DPI sliders.
- `openauto-app.service` starts at boot with `Restart=always`.
- Automatic launch on Android device hotplug.

**Installer**
- One command for a freshly flashed board; idempotent, safe to re-run.
- Installs the runtime, Qt/QML/BlueZ/Mesa, aasdk/aap_protobuf, EGLFS/ALSA/IR config and the systemd units.
- Ships the ESP8089 WiFi power-sequencing overlay and the RTL8761BU firmware + initramfs hook.
- Runs a board preflight (`check-board.sh`) and names anything the image is missing.

## Install

Flash an Armbian image for **rk322x-box**, boot it and get it on the network. Then:

```bash
wget https://github.com/Harleythetech/openauto-rk3229-armbian/releases/download/oark322x-3.3.0/openauto-rk3229.tar.gz
tar -xzf openauto-rk3229.tar.gz
sudo bash openauto/install-openauto.sh
sudo reboot
```

The installer needs internet for `apt`. Reboot once at the end so the SDIO WiFi power sequencing takes effect.

Upgrading an existing 3.1.0 / 3.2.x install is the same command: binaries are replaced in place and your `openauto.ini` is left alone.

### Installer options

```
--gui-user USER    Account that owns the config and gets render/video groups
                   (default: the first regular user, i.e. the first-boot account)
--config-dir DIR   Where openauto.ini lives (default: that user's home)
```

If the config directory is not the path baked into the shipped unit, the installer writes a systemd drop-in with the right `WorkingDirectory`.

### After install

```bash
systemctl status openauto-app
journalctl -u openauto-app -f
```

The app runs as root from `/usr/bin/autoapp`, with `WorkingDirectory` pointing at the config directory so `openauto.ini` resolves next to it. Most settings are editable in the UI; `openauto.ini` holds the rest and is safe to edit while the unit is stopped.

## WiFi

Many RK322x boxes use an **ESP8089** SDIO WiFi chip. With the 6.6.x kernel the stock device tree powers it through only one of its three enable pins and with no power-on delay. Because the MMC host is non-removable, the kernel tries once and gives up:

```
mmc1: Failed to initialize a non-removable card
```

`wlan0` then never appears. This is a device-tree problem, not a driver or firmware problem — `esp8089.ko` and the `eagle_fw` blobs are already in `armbian-firmware`.

The installer adds `rk322x-wlan-pwrseq.dtbo`: the newer upstream sequencing (GPIO2 PD2, PD5, PD3 plus a 100 ms delay) as a U-Boot overlay, enabled in `/boot/armbianEnv.txt`, along with `esp8089 crystal=1` for the 26 MHz part.

After a reboot:

```bash
dmesg | grep -i mmc1
ip -br link show wlan0
```

### Standalone fix for other boards

If you only want the WiFi fix, or you run another RK322x box with the same ESP8089 wiring, use the standalone script instead of the full installer:

```bash
sudo bash scripts/rk322x-esp8089-wifi-fix.sh
sudo bash scripts/rk322x-esp8089-wifi-fix.sh --crystal 40   # 40 MHz board
sudo bash scripts/rk322x-esp8089-wifi-fix.sh --reboot
sudo bash scripts/rk322x-esp8089-wifi-fix.sh --remove       # undo
```

It is self-contained (embedded DTS plus a prebuilt `.dtbo` fallback), merge-tests the overlay before touching `/boot`, skips boards that already drive two or more power GPIOs, and is safe to re-run.

## Bluetooth

Bluetooth is handled **inside `autoapp`**. `openauto-btservice.service` ships disabled and should stay that way.

Pairing is phone-initiated: open the phone's Bluetooth settings and pair with the head unit. Settings → Bluetooth shows the adapter and paired devices.

The bundled **RTL8761BU** firmware and initramfs hook cover the TP-Link UB500. The installer deliberately does **not** install Debian's `firmware-realtek`, which conflicts with `armbian-firmware`.

Do not assume the box has working onboard Bluetooth. A supported USB dongle is the tested path.

## Controls

The stock RK322x IR remote works in both Android Auto and the local UI:

| Key | Action |
|---|---|
| D-pad | Move focus / navigate |
| OK | Activate the focused item |
| Back / Return | Pop the current page, dismiss an overlay |
| Erase | Backspace in the on-screen keyboard |
| Home | Go to the main page |
| Menu | Open Settings |
| Vol + / − / Mute | Volume |

Settings → WiFi and passphrase entry are fully reachable with the d-pad: **Menu → navigate down to the adapter section → Right**.

## Building

Full instructions live in **[BUILD.md](BUILD.md)** (dependencies, native build, Docker cross-build).

### Docker cross-build (recommended)

Builds armhf on an x86 host without QEMU slowness:

```powershell
./scripts/build-docker.ps1
```

Artefacts land in `dist/` (`autoapp`, `btservice`, runtime bundle, release tarball).

### Native build on the board

```bash
./build.sh release --auto-deps --package
```

### Cross-compilation

```bash
export CROSS_COMPILE=arm-linux-gnueabihf-
mkdir build && cd build
cmake -DCMAKE_BUILD_TYPE=Release -DNOPI=ON -DUSE_FFMPEG_DRM=ON ..
make -j$(nproc)
make package
```

## Deploy and release

| Script | Purpose |
|---|---|
| `scripts/build-docker.ps1` | Cross-build armhf binaries into `dist/` |
| `scripts/deploy-board.ps1` | Copy the build to a board and run the installer |
| `scripts/deploy-board-remote.sh` | Board-side installer (deps, libs, units, preflight) |
| `scripts/install-openauto.sh` | Entry point shipped in the release tarball |
| `scripts/make-release.ps1` | Assemble `openauto-rk3229.tar.gz` from `dist/` |
| `scripts/check-board.sh` | Preflight: binaries, aasdk SONAME, FFmpeg/v4l2request, DRM, EGLFS, IR |
| `scripts/rk322x-esp8089-wifi-fix.sh` | Standalone ESP8089 fix for other boards |

`check-board.sh` checks for the failure modes that are otherwise silent — the binary either refuses to start, or starts and decodes in software while looking fine.

## Troubleshooting

**`wlan0` missing**
Check `dmesg | grep -i mmc1`. If the card fails to initialise, the overlay is not active: confirm `wlan-pwrseq` is in `overlays=` in `/boot/armbianEnv.txt` and reboot.

**WiFi page is empty**
Confirm `nmcli -t -f WIFI general` reports `enabled`. The page re-polls every 15 s; Scan forces a fresh list.

**No video / black screen**
Check `journalctl -u openauto-app`. If EGLFS cannot get DRM master, a display manager may be holding it — the installer disables `lightdm`, `gdm3`, `sddm` and `ly` when present.

**Bluetooth does not pair**
`openauto-btservice.service` must be disabled; check that `bluetooth.service` is running and the dongle is present (`bluetoothctl list`, `bluetoothctl show`).

**App does not start at boot**
`systemctl status openauto-app` and `journalctl -u openauto-app -b`. The unit runs from `/usr/bin/autoapp` as root with `Restart=always`.

## Repository layout

```
assets/            QML UI, icons, resources.qrc
src/autoapp/       UI, services, Bluetooth, video, wifi (WifiManager)
include/           public headers
packaging/         systemd units, udev, IR keymap, DTS overlay, firmware
scripts/           build, deploy, install, release and preflight tooling
docs/              build and hardware notes
```

## Known limits

- **WiFi is 2.4 GHz only.** The ESP8089 has no 5 GHz radio.
- **Android Auto is wired USB.** There is no wireless AA.
- **Bluetooth needs a supported dongle.** UB500/RTL8761BU is the tested one.
- The WiFi overlay assumes the ESP8089 enable pins are wired as on the MXQ EMCP v4.0. The standalone script checks for that and refuses to modify a board that already drives the pins itself.
- 1 GB RAM is enough for the UI and projection, but this is a 2016-era Cortex-A7, not a phone.
- Other RK322x boards may need a different `led-conf` overlay, DDR configuration or power-pin mapping.

## License

GNU GPLv3. See [LICENSE](LICENSE).

_Android Auto is a registered trademark of Google Inc._

## Credits

- Original [OpenAuto](https://github.com/opencardev/openauto) by f1x.studio
- [aasdk](https://github.com/opencardev/aasdk) library
- Armbian `rk322x-box` target and its maintainers

## Disclaimer

This software is not certified by Google Inc. It is created for R&D purposes and may not work as expected. **Do not use while driving.** You use this software at your own risk.
