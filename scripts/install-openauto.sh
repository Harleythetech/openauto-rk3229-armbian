#!/bin/bash
# One-shot installer for a freshly flashed RK3229 Armbian board.
#
# Everything the head unit needs is in the release directory next to this
# script: the binaries, the aasdk / aap_protobuf bundle, the systemd units and
# the board-side installer. On the board:
#
#     tar -xzf openauto-rk3229.tar.gz
#     sudo bash openauto/install-openauto.sh
#
# It is idempotent. Re-running it upgrades the binaries in place and leaves an
# existing openauto.ini untouched.
#
# Options:
#   --gui-user USER    Account added to render/video (default: the first regular
#                      user, i.e. the Armbian first-boot account)
#   --config-dir DIR   Where openauto.ini lives (default: that user's home).
#                      A systemd drop-in points the unit's WorkingDirectory here.
#
# This targets the same Armbian image as the development board: one that
# already exposes lima, rkvdec/v4l2-request and gpio_ir_recv. check-board.sh
# runs at the end and reports anything the image is missing.

set -euo pipefail

STAGE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
GUI_USER=""
CONFIG_DIR=""

usage() {
    sed -n '2,21p' "$0" | sed 's/^# \{0,1\}//'
}

while [ $# -gt 0 ]; do
    case "$1" in
        --gui-user)   GUI_USER="${2:?--gui-user needs a value}";   shift 2 ;;
        --config-dir) CONFIG_DIR="${2:?--config-dir needs a value}"; shift 2 ;;
        -h|--help)    usage; exit 0 ;;
        *) echo "unknown argument: $1" >&2; usage >&2; exit 2 ;;
    esac
done

[ "$(id -u)" -eq 0 ] || { echo "FATAL: run this as root (sudo)" >&2; exit 1; }

# The release directory must contain exactly what deploy-board-remote.sh
# installs. Fail before touching the running system if the tarball is short.
for f in autoapp btservice openauto-runtime.tar.gz eglfs.json check-board.sh \
         rk322x-01.toml openauto-app.service deploy-board-remote.sh \
         rtl8761bu-initramfs-firmware rtl8761bu_fw.bin rtl8761bu_config.bin \
         rk322x-wlan-pwrseq.dtbo; do
    [ -f "$STAGE/$f" ] || { echo "FATAL: $STAGE/$f missing - extract the full release tarball" >&2; exit 1; }
done

# The app runs as root, but this user owns the config directory and gets the
# render/video groups (needed for Mesa's render node when run non-root).
if [ -z "$GUI_USER" ]; then
    GUI_USER="$(getent passwd | awk -F: '$3 >= 1000 && $3 < 60000 && $6 != "" {print $1; exit}')"
    GUI_USER="${GUI_USER:-root}"
fi
id "$GUI_USER" >/dev/null 2>&1 || { echo "FATAL: no such user: $GUI_USER" >&2; exit 1; }

if [ -z "$CONFIG_DIR" ]; then
    CONFIG_DIR="$(getent passwd "$GUI_USER" | cut -d: -f6)"
    [ -n "$CONFIG_DIR" ] || CONFIG_DIR=/var/lib/openauto
fi

echo "== OpenAuto fresh install =="
echo "   release:  $STAGE"
echo "   user:     $GUI_USER"
echo "   config:   $CONFIG_DIR"

install -d -m 0755 "$CONFIG_DIR"

# The unit in the release runs from /home/harleyyyu, which exists on the
# development board but not necessarily after a reflash. Override it only when
# the config directory differs; remove our own drop-in when it does not, while
# leaving any admin-authored drop-ins alone.
DROPIN_DIR=/etc/systemd/system/openauto-app.service.d
DROPIN="$DROPIN_DIR/10-openauto-config.conf"
if [ "$CONFIG_DIR" != "/home/harleyyyu" ]; then
    install -d -m 0755 "$DROPIN_DIR"
    printf '[Service]\nWorkingDirectory=%s\n' "$CONFIG_DIR" > "$DROPIN"
    echo "   wrote $DROPIN"
else
    rm -f "$DROPIN"
    rmdir "$DROPIN_DIR" 2>/dev/null || true
fi

# A display manager would hold DRM master and win the race against EGLFS.
# The development image is console-only, so this is normally a no-op.
for dm in lightdm gdm3 sddm ly; do
    if systemctl is-enabled --quiet "$dm.service" 2>/dev/null; then
        echo "   disabling $dm (it would hold DRM master)"
        systemctl disable --now "$dm.service" 2>/dev/null || true
    fi
done

# Hand over to the shared board-side installer: dependencies, libraries,
# binaries, eglfs, ALSA dmix, IR keymap, permissions, units, preflight.
bash "$STAGE/deploy-board-remote.sh" "$STAGE" "$GUI_USER"

echo ""
echo "OpenAuto installed. Check it with:"
echo "  systemctl status openauto-app"
echo "  journalctl -u openauto-app -f"
echo ""
echo "Reboot once to activate the SDIO WiFi power sequencing:  sudo reboot"
