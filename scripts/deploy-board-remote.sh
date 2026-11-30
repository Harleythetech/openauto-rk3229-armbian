#!/bin/bash
# Board-side half of the deploy: installs everything the cross-built binaries
# need at runtime. Idempotent - safe to re-run after every rebuild.
#
# Called by scripts/deploy-board.ps1 (over SSH) and by scripts/install-openauto.sh
# (fresh install from a release tarball).
#
# Run as root. Expects a staging directory (default /tmp/oa-deploy) containing:
#   autoapp  btservice  openauto-runtime.tar.gz  eglfs.json  check-board.sh
#   rk322x-01.toml  openauto-app.service  rtl8761bu-initramfs-firmware
#   rtl8761bu_fw.bin  rtl8761bu_config.bin  rk322x-wlan-pwrseq.dtbo
#   (rk322x-01.toml is the IR keymap for the stock remote)
#
# Usage: sudo bash deploy-board-remote.sh [STAGE_DIR] [GUI_USER]
#
# GUI_USER is the account that will run the GUI (default: the SSH login user,
# passed by the wrapper). It is added to the "render" group so Mesa can open
# /dev/dri/renderD128; without it EGLFS silently falls back to llvmpipe.

set -euo pipefail

STAGE="${1:-/tmp/oa-deploy}"
GUI_USER="${2:-}"
FFMPEG_VER="7:5.1.8-0+deb12u1-v4l2request1"
SUITE="$(. /etc/os-release && echo "$VERSION_CODENAME")"

[ "$(id -u)" -eq 0 ] || { echo "FATAL: run as root" >&2; exit 1; }
for f in autoapp btservice openauto-runtime.tar.gz eglfs.json check-board.sh rk322x-01.toml openauto-app.service; do
    [ -f "$STAGE/$f" ] || { echo "FATAL: $STAGE/$f missing" >&2; exit 1; }
done

# --------------------------------------------------------------------------
# 1. Jock's v4l2-request FFmpeg. Debian's own 5.1.9 has no h264_v4l2request,
#    so installing it by accident means software decode with no error.
# --------------------------------------------------------------------------
echo "== [1/6] FFmpeg v4l2request repository ($SUITE) =="
apt-get update -qq
apt-get install -y -qq --no-install-recommends ca-certificates curl gnupg

[ -f /usr/share/keyrings/apt.undo.it.asc ] || \
    curl -fsSL http://apt.undo.it:7242/apt.undo.it.asc \
        -o /usr/share/keyrings/apt.undo.it.asc

printf 'deb [signed-by=/usr/share/keyrings/apt.undo.it.asc] http://apt.undo.it:7242 %s main\n' \
    "$SUITE" > /etc/apt/sources.list.d/apt.undo.it.list

# "Pin: version" matches nothing on apt 2.6.2, so pin by origin with a priority
# above 1000 (bookworm's 5.1.9 otherwise wins). The explicit =VERSION on the
# install line is the real guarantee.
cat > /etc/apt/preferences.d/apt-undo-it.pref <<'EOF'
Package: libavcodec* libavdevice* libavfilter* libavformat* libavutil* libpostproc* libswresample* libswscale*
Pin: origin "apt.undo.it"
Pin-Priority: 1001
EOF

apt-get update -qq
cand="$(apt-cache policy libavcodec59 | awk '/Candidate:/{print $2}')"
case "$cand" in
    *v4l2request*) ;;
    *) echo "FATAL: libavcodec59 candidate '$cand' is not a v4l2request build" >&2; exit 1 ;;
esac
echo "   candidate: $cand"

# --------------------------------------------------------------------------
# 2. Runtime dependencies: one per NEEDED entry, plus the QML modules the UI
#    loads, BlueZ for btservice, and Mesa's DRI drivers (lima for Mali-400).
#    --no-install-recommends is kept, so libgl1-mesa-dri is explicit.
# --------------------------------------------------------------------------
echo "== [2/6] Runtime packages =="
apt-get install -y --no-install-recommends \
    "libavcodec59=$FFMPEG_VER" "libavformat59=$FFMPEG_VER" \
    "libavutil57=$FFMPEG_VER" "libswscale6=$FFMPEG_VER" \
    "libswresample4=$FFMPEG_VER" \
    libqt5core5a libqt5gui5 libqt5widgets5 libqt5network5 \
    libqt5qml5 libqt5quick5 libqt5quickcontrols2-5 \
    libqt5multimedia5 libqt5multimediawidgets5 libqt5bluetooth5 \
    qml-module-qtquick2 qml-module-qtquick-window2 \
    qml-module-qtquick-controls2 qml-module-qtquick-layouts \
    qml-module-qtgraphicaleffects \
    libdrm2 libasound2 libgps28 libprotobuf32 librtaudio6 \
    libtag1v5 libusb-1.0-0 libboost-log1.74.0 libboost-system1.74.0 \
    libgl1-mesa-dri libegl-mesa0 libgbm1 \
    bluez ir-keytable

if grep -qa h264_v4l2request /usr/lib/arm-linux-gnueabihf/libavcodec.so.59; then
    echo "   OK: h264_v4l2request present"
else
    echo "FATAL: libavcodec.so.59 lacks h264_v4l2request" >&2; exit 1
fi

# --------------------------------------------------------------------------
# 3. aasdk / aap_protobuf from the build image. Removed first so a stale
#    SONAME from an earlier year cannot linger next to the new one.
# --------------------------------------------------------------------------
echo "== [3/6] Install libaasdk / libaap_protobuf =="
rm -f /usr/local/lib/libaasdk.so* /usr/local/lib/libaap_protobuf.so*
tar -xzf "$STAGE/openauto-runtime.tar.gz" -C /
ldconfig

getent group aasdk >/dev/null 2>&1 || groupadd --system aasdk
chown root:aasdk /etc/aasdk/headunit.crt /etc/aasdk/headunit.key 2>/dev/null || true
chmod 644 /etc/aasdk/headunit.crt 2>/dev/null || true
chmod 640 /etc/aasdk/headunit.key 2>/dev/null || true

# --------------------------------------------------------------------------
# 4. Binaries + EGLFS config.
# --------------------------------------------------------------------------
echo "== [4/6] Install binaries =="
install -m 0755 "$STAGE/autoapp"       /usr/bin/autoapp
install -m 0755 "$STAGE/btservice"     /usr/bin/btservice
install -m 0755 "$STAGE/check-board.sh" /usr/local/bin/check-board.sh
install -m 0644 "$STAGE/eglfs.json"    /etc/eglfs.json

# A leftover copy in /usr/local/bin would shadow /usr/bin on PATH and silently
# keep running an older build.
rm -f /usr/local/bin/autoapp /usr/local/bin/btservice

if [ -f "$STAGE/openauto-btservice.service" ]; then
    install -m 0644 "$STAGE/openauto-btservice.service" \
        /lib/systemd/system/openauto-btservice.service
fi
if [ -f "$STAGE/openauto-app.service" ]; then
    install -m 0644 "$STAGE/openauto-app.service" \
        /lib/systemd/system/openauto-app.service
fi

# USB Bluetooth (TP-Link UB500 / RTL8761BU). btusb is built into this kernel,
# so it probes during initramfs, before /lib/firmware is mounted. Without the
# firmware inside the initramfs the adapter stays down with a zero BD address.
#
# The blobs come from the release, not from firmware-realtek: that package
# conflicts with Armbian's armbian-firmware and removes the Broadcom firmware
# this board's combo chip needs.
if [ -f "$STAGE/rtl8761bu_fw.bin" ] && [ -f "$STAGE/rtl8761bu_config.bin" ]; then
    install -d -m 0755 /lib/firmware/rtl_bt
    install -m 0644 "$STAGE/rtl8761bu_fw.bin"      /lib/firmware/rtl_bt/
    install -m 0644 "$STAGE/rtl8761bu_config.bin" /lib/firmware/rtl_bt/
fi

# This hook copies the blobs into the initramfs on every rebuild, and does
# nothing when they are absent (other boards). Only rebuild when the current
# initrd is missing them.
HOOK=/etc/initramfs-tools/hooks/rtl8761bu-initramfs-firmware
if [ -f "$STAGE/rtl8761bu-initramfs-firmware" ]; then
    install -m 0755 "$STAGE/rtl8761bu-initramfs-firmware" "$HOOK"
fi
if [ -f /lib/firmware/rtl_bt/rtl8761bu_fw.bin ]; then
    initrd="/boot/initrd.img-$(uname -r)"
    need=0
    if [ ! -f "$initrd" ]; then
        need=1
    elif command -v lsinitramfs >/dev/null 2>&1; then
        # grep must read to EOF: with pipefail, "grep -q" makes lsinitramfs die
        # of SIGPIPE and the pipeline reports failure even when it matched.
        lsinitramfs "$initrd" 2>/dev/null | grep 'rtl8761bu_fw.bin' >/dev/null || need=1
    elif [ "$initrd" -ot "$HOOK" ]; then
        need=1
    fi
    if [ "$need" -eq 1 ]; then
        echo "   rebuilding initramfs with the RTL8761BU firmware"
        update-initramfs -u -k "$(uname -r)" || \
            echo "   warning: update-initramfs failed; USB Bluetooth may not start at boot"
    fi
fi
systemctl daemon-reload

# SDIO WiFi (ESP8089, MXQ_RK3229_EMCP_V4.0). The rk322x-box.dtsi shipped with
# this 6.6.22 kernel drives only GPIO2_PD2 as the chip's power enable and has no
# power-on delay. The ESP8089 needs PD2 + PD5 + PD3 and about 100ms before it
# answers, so mmc1 otherwise gives up with
#   "mmc1: Failed to initialize a non-removable card"
# and there is no wlan0. This overlay backports the newer upstream power
# sequencing. It only takes effect after a reboot.
if [ -f "$STAGE/rk322x-wlan-pwrseq.dtbo" ]; then
    install -d -m 0755 /boot/dtb/overlay
    install -m 0644 "$STAGE/rk322x-wlan-pwrseq.dtbo" /boot/dtb/overlay/
    ENV=/boot/armbianEnv.txt
    if [ -f "$ENV" ] && \
       ! sed -n 's/^overlays=//p' "$ENV" | tr ' ' '\n' | grep -x 'wlan-pwrseq' >/dev/null; then
        cur="$(sed -n 's/^overlays=//p' "$ENV")"
        if [ -n "$cur" ]; then
            sed -i "s|^overlays=.*|overlays=$cur wlan-pwrseq|" "$ENV"
        elif grep -q '^overlays=' "$ENV"; then
            sed -i "s|^overlays=.*|overlays=wlan-pwrseq|" "$ENV"
        else
            printf 'overlays=wlan-pwrseq\n' >> "$ENV"
        fi
        echo "   added wlan-pwrseq to $ENV (WiFi starts after a reboot)"
    fi
fi

# The ESP8089 on this board uses a 26MHz crystal. The driver defaults to 40MHz,
# and with the wrong crystal the chip scans but cannot associate. 1 = 26MHz.
install -d -m 0755 /etc/modprobe.d /etc/modules-load.d
printf 'options esp8089 crystal=1\n' > /etc/modprobe.d/esp8089.conf
printf 'esp8089\n' > /etc/modules-load.d/esp8089.conf

# IR keymap. The kernel's rc-rk322x-tvbox table is built for remotes using NEC
# address 0x4040; the stock box remote uses 0x01, so rc-core decodes scancodes
# but emits no EV_KEY events. This table maps those 0x01xx scancodes onto the
# keys Qt and Android Auto expect. rc_maps.cfg makes the udev rule reapply it
# on every boot, after the built-in table has been loaded.
install -d -m 0755 /etc/rc_keymaps
install -m 0644 "$STAGE/rk322x-01.toml" /etc/rc_keymaps/rk322x-01.toml
if ! grep -q 'rk322x-01.toml' /etc/rc_maps.cfg 2>/dev/null; then
    printf 'gpio_ir_recv\t*\trk322x-01.toml\n' >> /etc/rc_maps.cfg
    echo "   added rk322x-01 keymap to /etc/rc_maps.cfg"
fi
# rc-core input devices carry INPUT_PROP_POINTING_STICK, so udev never tags the
# receiver as a keyboard and libinput silently drops every key. This rule forces
# the tags, which also keeps them intact when ir-keytable reloads the keymap.
if [ -f "$STAGE/99-ir-receiver-keyboard.rules" ]; then
    install -m 0644 "$STAGE/99-ir-receiver-keyboard.rules" \
        /etc/udev/rules.d/99-ir-receiver-keyboard.rules
    udevadm control --reload
fi
if [ -d /sys/class/rc/rc0 ]; then
    ir-keytable -a /etc/rc_maps.cfg -s rc0 >/dev/null 2>&1 || \
        echo "   warning: could not apply the IR keymap now (it will load on next boot)"
    # Re-run input_id after the keymap is in place, then apply the rule above.
    udevadm trigger --action=change --subsystem-match=input >/dev/null 2>&1 || true
    udevadm settle --timeout=10 >/dev/null 2>&1 || true
fi

# ALSA: make the playback device shareable, so the three Android Auto audio
# channels (media / guidance / system) do not contend for one hw: PCM.
# Appended, not overwritten - the distro ships its own /etc/asound.conf.
if [ -f "$STAGE/asound.conf" ] && ! grep -q 'pcm.oa_dmix' /etc/asound.conf 2>/dev/null; then
    cp -a /etc/asound.conf "/etc/asound.conf.openauto-backup" 2>/dev/null || true
    cat "$STAGE/asound.conf" >> /etc/asound.conf
    echo "   added dmix default to /etc/asound.conf"
fi

# --------------------------------------------------------------------------
# 5. GPU access. Mesa opens /dev/dri/renderD128 (root:render 0660) to reach
#    the Mali-400 via kmsro; without the group it silently uses llvmpipe.
# --------------------------------------------------------------------------
echo "== [5/6] Graphics permissions =="
if [ -n "$GUI_USER" ] && id "$GUI_USER" >/dev/null 2>&1; then
    usermod -aG render "$GUI_USER"
    usermod -aG video  "$GUI_USER"
    echo "   $GUI_USER added to render + video"
fi

systemctl enable openauto-app.service 2>/dev/null || true
# Bluetooth lives inside autoapp. The legacy standalone daemon must stay out
# of the way or it fights the app for the adapter.
systemctl disable --now openauto-btservice.service 2>/dev/null || true
systemctl restart bluetooth 2>/dev/null || true
systemctl restart openauto-app.service 2>/dev/null || true

# --------------------------------------------------------------------------
# 6. Preflight.
# --------------------------------------------------------------------------
echo "== [6/6] Preflight =="
/usr/local/bin/check-board.sh
