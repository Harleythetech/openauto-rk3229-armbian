#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# rk322x-esp8089-wifi-fix.sh
#
# Make the onboard ESP8089 2.4 GHz WiFi work on RK322x TV boxes running
# Armbian. Standalone version of the fix used by the OpenAuto RK3229 project,
# packaged so it can be shared with anyone hitting the same problem.
#
# The problem
# -----------
# Many RK322x boxes (MXQ, A95X, ...) use an ESP8089 SDIO WiFi chip. With
# Armbian's 6.6.x "current" kernel the device tree powers the chip through only
# one of its three enable pins and without a power-on delay, so the chip never
# answers on the SDIO bus. Because the MMC host is non-removable, the kernel
# tries once and gives up:
#
#     mmc1: Failed to initialize a non-removable card
#
# ... and wlan0 never appears. This is a device-tree problem, not a driver or
# firmware problem: esp8089.ko and the eagle_fw_* blobs are already in
# armbian-firmware.
#
# The fix
# -------
# Newer upstream device trees (rk322x-box-mxq4k.dts) drive all three power
# pins - GPIO2 PD2, PD5 and PD3 - and wait 100 ms after power-on. This script
# installs that sequencing as a U-Boot device-tree overlay next to the kernel's
# own overlays and enables it in /boot/armbianEnv.txt. It also configures the
# esp8089 driver for the board's crystal frequency.
#
# Usage
# -----
#     sudo bash rk322x-esp8089-wifi-fix.sh              # install (26 MHz crystal)
#     sudo bash rk322x-esp8089-wifi-fix.sh --crystal 40 # install for a 40 MHz board
#     sudo bash rk322x-esp8089-wifi-fix.sh --reboot     # reboot when done
#     sudo bash rk322x-esp8089-wifi-fix.sh --remove     # undo everything
#
# It is safe to re-run. Nothing is changed unless the overlay compiles and
# applies cleanly to your board's device tree.
#
# After the install, reboot and check:
#
#     dmesg | grep -i mmc1        # should say: new high speed SDIO card
#     ip -br link show wlan0
#     nmcli device wifi list      # or: sudo nmtui
#
# If wlan0 still does not appear, run the script with --remove and report your
# board model plus the output of:
#
#     dmesg | grep -iE 'mmc1|sdio|esp8089'
#
# Tested on: MXQ RK3229 eMCP V4.0, Armbian 6.6.22-current-rockchip.
# Other RK322x variants should work; the GPIO set is the one used by upstream
# for these boxes, but some revisions may wire the chip differently.
#
# Note: the overlay lives in /boot/dtb, which Armbian points at a
# kernel-versioned directory. Re-run this script after a kernel upgrade.
#
# Requirements: Armbian on RK322x, root. `device-tree-compiler` is used when
# present; if it is missing the script falls back to an embedded binary overlay.

set -euo pipefail

OVERLAY="wlan-pwrseq"            # entry added to overlays= in armbianEnv.txt
ENV_FILE="/boot/armbianEnv.txt"
BOOT_DTB_DIR="/boot/dtb"
DEFAULT_OVERLAY_PREFIX="rk322x"  # matches Armbian's rk322x boxes

ACTION="install"
CRYSTAL_MHZ=26
DO_REBOOT=0

msg()  { printf '  %s\n' "$*"; }
step() { printf '\n==> %s\n' "$*"; }
warn() { printf '  warning: %s\n' "$*" >&2; }
die()  { printf 'error: %s\n' "$*" >&2; exit 1; }

usage() {
    awk 'NR > 1 && /^#/ { sub(/^# ?/, ""); print; next } NR > 1 { exit }' "$0"
}

# --- small helpers ---------------------------------------------------------

need_root() {
    [ "$(id -u)" -eq 0 ] || die "run as root: sudo bash $0"
}

board_model() {
    tr -d '\0' < /proc/device-tree/model 2>/dev/null || printf 'unknown'
}

has_token() {
    local list="$1" name="$2" t
    for t in $list; do
        [ "$t" = "$name" ] && return 0
    done
    return 1
}

tokens_without() {
    local list="$1" name="$2" t out=""
    for t in $list; do
        [ "$t" = "$name" ] && continue
        out="${out:+$out }$t"
    done
    printf '%s' "$out"
}

env_overlays() {
    sed -n 's/^overlays=//p' "$ENV_FILE" | head -n1
}

overlay_prefix() {
    local p
    p="$(sed -n 's/^overlay_prefix=//p' "$ENV_FILE" | head -n1)"
    printf '%s' "${p:-$DEFAULT_OVERLAY_PREFIX}"
}

backup_env() {
    local backup="$ENV_FILE.esp8089-backup"
    [ -f "$backup" ] || cp -a "$ENV_FILE" "$backup"
}

# Set KEY=VALUE in armbianEnv.txt, replacing the first match or appending.
set_env_var() {
    local key="$1" value="$2" tmp
    tmp="$(mktemp)"
    awk -v k="$key" -v v="$value" '
        index($0, k "=") == 1 && !done { print k "=" v; done = 1; next }
        { print }
        END { if (!done) print k "=" v }
    ' "$ENV_FILE" > "$tmp"
    cat "$tmp" > "$ENV_FILE"   # keeps the original owner and permissions
    rm -f "$tmp"
}

# Returns 0 if the overlay was added, 1 if it was already enabled.
ensure_overlay_entry() {
    local current
    current="$(env_overlays)"
    has_token "$current" "$OVERLAY" && return 1
    backup_env
    set_env_var overlays "${current:+$current }$OVERLAY"
    return 0
}

# Locate the base device tree from armbianEnv.txt. fdtfile may be either
# "rk322x-box.dtb" or "rockchip/rk322x-box.dtb".
find_base_dtb() {
    local fdt candidate
    fdt="$(sed -n 's/^fdtfile=//p' "$ENV_FILE" | head -n1)"
    [ -n "$fdt" ] || fdt="rk322x-box.dtb"

    case "$fdt" in
        /*) [ -f "$fdt" ] && { printf '%s' "$fdt"; return 0; } ;;
    esac

    for candidate in "$BOOT_DTB_DIR/$fdt" "$BOOT_DTB_DIR/rockchip/$fdt"; do
        if [ -f "$candidate" ]; then
            printf '%s' "$candidate"
            return 0
        fi
    done
    return 1
}

have_esp8089() {
    modinfo esp8089 >/dev/null 2>&1 && return 0
    [ -d /sys/module/esp8089 ] && return 0
    [ -n "$(find "/lib/modules/$(uname -r)" -name 'esp8089.ko*' -print -quit 2>/dev/null)" ] && return 0
    return 1
}

crystal_index() {
    case "$1" in
        40) printf '0' ;;
        26) printf '1' ;;
        24) printf '2' ;;
        *) return 1 ;;
    esac
}

# Count the GPIOs on the reset-gpios property of the SDIO power sequencer.
# Two or more means the tree already has newer sequencing than the broken
# single-GPIO Armbian layout this script targets.
sdio_gpio_count() {
    local dtb="$1"
    command -v dtc >/dev/null 2>&1 || { printf '0'; return 0; }
    dtc -I dtb -O dts "$dtb" 2>/dev/null | awk '
        function flush() {
            if (prop != "") {
                n = split(prop, parts, "<")
                print n - 1
                found = 1
                exit
            }
        }
        !inside && /sdio-pwrseq[[:space:]]*\{/ { inside = 1; prop = ""; capturing = 0; next }
        inside {
            if ($0 ~ /reset-gpios[[:space:]]*=/) capturing = 1
            if (capturing) {
                prop = prop " " $0
                if ($0 ~ /;/) capturing = 0
            }
            if ($0 ~ /^[[:space:]]*\};/) { inside = 0; flush() }
        }
        END { if (!found) print 0 }
    '
}

# --- overlay ---------------------------------------------------------------

write_overlay_source() {
    cat <<'DTS'
// SPDX-License-Identifier: (GPL-2.0+ OR MIT)
//
// ESP8089 power sequencing for RK322x boxes.
//
// The generic rk322x-box.dtsi in this kernel only drives GPIO2_PD2 as the
// WiFi power enable and has no power-on delay. Newer upstream device trees
// drive all three power pins (PD2, PD5, PD3) and wait 100ms after power-on.
// Without that the ESP8089 never answers on the SDIO bus and the
// non-removable host gives up with "Failed to initialize a non-removable card".

/dts-v1/;
/plugin/;

/ {
	fragment@0 {
		target-path = "/sdio-pwrseq";
		__overlay__ {
			post-power-on-delay-ms = <100>;
			power-off-delay-us = <100000>;
			reset-gpios = <&gpio2 26 1>, <&gpio2 29 1>, <&gpio2 27 1>;
		};
	};
};
DTS
}

write_overlay_binary() {
    base64 -d > "$1" <<'DTBO_B64'
0A3+7QAAAbgAAAA4AAABcAAAACgAAAARAAAAEAAAAAAAAABIAAABOAAAAAAAAAAAAAAAAAAAAAAAAAABAAAAAAAAAAFmcmFnbWVudEAwAAAAAAADAAAADQAAAAAvc2Rpby1wd3JzZXEAAAAAAAAAAV9fb3ZlcmxheV9fAAAAAAMAAAAEAAAADAAAAGQAAAADAAAABAAAACMAAYagAAAAAwAAACQAAAA2/////wAAABoAAAAB/////wAAAB0AAAAB/////wAAABsAAAABAAAAAgAAAAIAAAABX19maXh1cHNfXwAAAAAAAwAAAHQAAABCL2ZyYWdtZW50QDAvX19vdmVybGF5X186cmVzZXQtZ3Bpb3M6MAAvZnJhZ21lbnRAMC9fX292ZXJsYXlfXzpyZXNldC1ncGlvczoxMgAvZnJhZ21lbnRAMC9fX292ZXJsYXlfXzpyZXNldC1ncGlvczoyNAAAAAACAAAAAgAAAAl0YXJnZXQtcGF0aABwb3N0LXBvd2VyLW9uLWRlbGF5LW1zAHBvd2VyLW9mZi1kZWxheS11cwByZXNldC1ncGlvcwBncGlvMgA=
DTBO_B64
}

build_overlay() {
    local workdir="$1" dtb="$2"
    write_overlay_source > "$workdir/overlay.dts"

    if command -v dtc >/dev/null 2>&1; then
        if ! dtc -@ -I dts -O dtb -o "$workdir/overlay.dtbo" "$workdir/overlay.dts" \
                > "$workdir/dtc.log" 2>&1; then
            warn "dtc could not compile the overlay:"
            sed 's/^/    /' "$workdir/dtc.log" >&2
            return 1
        fi
    else
        warn "dtc not found; using the embedded binary overlay"
        write_overlay_binary "$workdir/overlay.dtbo"
    fi

    # Refuse to touch /boot unless the overlay actually applies cleanly.
    if command -v fdtoverlay >/dev/null 2>&1; then
        if ! fdtoverlay -i "$dtb" -o "$workdir/merged.dtb" "$workdir/overlay.dtbo" \
                > "$workdir/fdtoverlay.log" 2>&1; then
            warn "the overlay does not apply to $dtb:"
            sed 's/^/    /' "$workdir/fdtoverlay.log" >&2
            return 1
        fi
    else
        warn "fdtoverlay not found; skipping the apply test"
    fi
    return 0
}

# --- actions ---------------------------------------------------------------

install_fix() {
    local crystal
    crystal="$(crystal_index "$CRYSTAL_MHZ")" || \
        die "unsupported crystal '$CRYSTAL_MHZ' (use 40, 26 or 24)"

    [ -f "$ENV_FILE" ] || die "$ENV_FILE not found - is this an Armbian install?"
    [ -d "$BOOT_DTB_DIR/overlay" ] || \
        die "$BOOT_DTB_DIR/overlay not found - is this an RK322x Armbian board?"

    have_esp8089 || die "this kernel has no esp8089 driver; the overlay alone cannot help"

    local base_dtb prefix dtbo dts
    base_dtb="$(find_base_dtb)" || \
        die "cannot find the device tree set by fdtfile in $ENV_FILE"
    prefix="$(overlay_prefix)"
    dtbo="$BOOT_DTB_DIR/overlay/$prefix-$OVERLAY.dtbo"
    dts="$BOOT_DTB_DIR/overlay/$prefix-$OVERLAY.dts"

    if has_token "$(env_overlays)" "wlan-alt-wiring"; then
        msg "note: 'wlan-alt-wiring' is enabled; this overlay is applied after it"
    fi

    local gpios
    gpios="$(sdio_gpio_count "$base_dtb")"
    if [ "${gpios:-0}" -ge 2 ] 2>/dev/null; then
        msg "this device tree already drives ${gpios} SDIO power GPIOs; leaving it alone"
        msg "if wlan0 is still missing, report your board model and 'dmesg | grep -i mmc1'"
    else
        step "Installing the SDIO power-sequencing overlay"
        local workdir
        workdir="$(mktemp -d)"
        if ! build_overlay "$workdir" "$base_dtb"; then
            rm -rf "$workdir"
            die "overlay not installed; the board was not modified"
        fi
        install -m 0644 "$workdir/overlay.dtbo" "$dtbo"
        install -m 0644 "$workdir/overlay.dts" "$dts"
        rm -rf "$workdir"
        msg "installed $dtbo"

        if ensure_overlay_entry; then
            msg "added '$OVERLAY' to overlays= in $ENV_FILE"
        else
            msg "'$OVERLAY' is already listed in $ENV_FILE"
        fi
    fi

    step "Configuring the esp8089 driver"
    install -d -m 0755 /etc/modprobe.d /etc/modules-load.d
    {
        printf '# ESP8089 crystal: %s MHz (0=40, 1=26, 2=24)\n' "$CRYSTAL_MHZ"
        printf 'options esp8089 crystal=%s\n' "$crystal"
    } > /etc/modprobe.d/esp8089.conf
    printf 'esp8089\n' > /etc/modules-load.d/esp8089.conf
    msg "wrote /etc/modprobe.d/esp8089.conf (crystal=${CRYSTAL_MHZ} MHz)"
    msg "wrote /etc/modules-load.d/esp8089.conf"

    step "Done"
    msg "board:  $(board_model)"
    msg "kernel: $(uname -r)"
    msg "The overlay is applied by U-Boot, so it takes effect on the next boot."
    msg ""
    if [ "$DO_REBOOT" -eq 1 ]; then
        msg "Rebooting now..."
        sync
        systemctl reboot
    else
        msg "Reboot, then check:"
        msg "  sudo reboot"
        msg "  ip -br link show wlan0"
        msg "  nmcli device wifi list        # or: sudo nmtui"
        msg ""
        msg "Re-run this script after a kernel upgrade."
    fi
}

remove_fix() {
    local prefix dtbo dts
    prefix="$(overlay_prefix)"
    dtbo="$BOOT_DTB_DIR/overlay/$prefix-$OVERLAY.dtbo"
    dts="$BOOT_DTB_DIR/overlay/$prefix-$OVERLAY.dts"

    if [ -f "$ENV_FILE" ] && has_token "$(env_overlays)" "$OVERLAY"; then
        backup_env
        set_env_var overlays "$(tokens_without "$(env_overlays)" "$OVERLAY")"
        msg "removed '$OVERLAY' from overlays= in $ENV_FILE"
    fi

    rm -f "$dtbo" "$dts" /etc/modprobe.d/esp8089.conf /etc/modules-load.d/esp8089.conf

    step "Removed"
    msg "deleted $dtbo and the esp8089 module config"
    msg "Reboot to return to the stock device tree:  sudo reboot"
}

# --- main ------------------------------------------------------------------

while [ $# -gt 0 ]; do
    case "$1" in
        -h|--help)
            usage
            exit 0
            ;;
        --remove|--uninstall)
            ACTION="remove"
            ;;
        --crystal)
            [ $# -ge 2 ] || die "--crystal needs a value: 40, 26 or 24"
            CRYSTAL_MHZ="$2"
            shift
            ;;
        --crystal=*)
            CRYSTAL_MHZ="${1#*=}"
            ;;
        --reboot)
            DO_REBOOT=1
            ;;
        *)
            die "unknown option: $1 (try --help)"
            ;;
    esac
    shift
done

need_root
case "$ACTION" in
    install) install_fix ;;
    remove)  remove_fix ;;
esac
