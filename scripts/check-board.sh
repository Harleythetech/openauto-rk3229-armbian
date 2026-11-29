#!/bin/sh
# Preflight check for running the cross-built OpenAuto binaries on the RK3229.
#
# Run this ON THE BOARD, after copying dist/autoapp and dist/btservice over:
#
#     scp dist/autoapp dist/btservice root@<board>:/usr/bin/
#     scp scripts/check-board.sh root@<board>:/tmp/
#     ssh root@<board> sh /tmp/check-board.sh
#
# Every check corresponds to a failure mode that is otherwise silent: the
# binary either refuses to start, or starts and decodes in software while
# looking superficially fine. Exits non-zero if any check fails.

set -u

# Deploy scripts install to /usr/bin (matching the .deb and the systemd unit);
# manual copies often land in /usr/local/bin. Find whichever is in use.
if [ -z "${BIN_DIR:-}" ]; then
    if [ -x /usr/bin/autoapp ]; then
        BIN_DIR=/usr/bin
    else
        BIN_DIR=/usr/local/bin
    fi
fi
fail=0

ok()   { printf '  [ OK ] %s\n' "$1"; }
bad()  { printf '  [FAIL] %s\n' "$1"; fail=$((fail + 1)); }
warn() { printf '  [warn] %s\n' "$1"; }
head2() { printf '\n== %s ==\n' "$1"; }

# --------------------------------------------------------------------------
head2 "Binaries"
for bin in autoapp btservice; do
    p="$BIN_DIR/$bin"
    if [ ! -x "$p" ]; then
        bad "$p missing or not executable"
        continue
    fi
    if head -c 18 "$p" | grep -q 'ELF'; then
        ok "$p is an ELF executable"
    else
        bad "$p is not an ELF executable"
    fi
done

# --------------------------------------------------------------------------
head2 "aasdk / aap_protobuf (SONAME must match what the binary was linked against)"
# aasdk sets SOVERSION to the build year in UTC unless AASDK_VERSION_OVERRIDE is
# passed. A library built in a different year has a different SONAME, and the
# binary then fails to start rather than degrading gracefully.
if [ -x "$BIN_DIR/autoapp" ]; then
    need=$(readelf -d "$BIN_DIR/autoapp" 2>/dev/null \
        | sed -n 's/.*Shared library: \[\(libaasdk\.so[^]]*\)\]/\1/p' | head -1)
    if [ -z "$need" ]; then
        warn "could not read libaasdk SONAME from autoapp (readelf missing?)"
    elif [ -e "/usr/lib/$need" ] || [ -e "/usr/local/lib/$need" ]; then
        ok "$need found"
    else
        found=$(ls /usr/lib/libaasdk.so.* /usr/local/lib/libaasdk.so.* 2>/dev/null \
            | sed 's#.*/##' | tr '\n' ' ')
        bad "$need missing (have: ${found:-none})"
        printf '         rebuild aasdk on the board from the same version, or\n'
        printf '         rebuild with --build-arg AASDK_VERSION_OVERRIDE=4.1.20260427\n'
    fi
fi

# --------------------------------------------------------------------------
head2 "FFmpeg with v4l2request"
if ! command -v ffmpeg >/dev/null 2>&1; then
    warn "ffmpeg not installed; cannot confirm hwaccel support"
else
    if ffmpeg -hide_banner -hwaccels 2>/dev/null | grep -qw v4l2request; then
        ok "ffmpeg advertises the v4l2request hwaccel"
    else
        bad "ffmpeg has no v4l2request hwaccel - hardware decode will not engage"
    fi
    ver=$(dpkg-query -W -f='${Version}' libavcodec59 2>/dev/null || echo "")
    case "$ver" in
        *v4l2request*) ok "libavcodec59 version is $ver" ;;
        "")            warn "libavcodec59 not found via dpkg" ;;
        *)             bad "libavcodec59 is $ver, expected a v4l2request build" ;;
    esac
fi

# Do NOT grep libavcodec for "h264_v4l2request": that string is present in
# Jock's build as part of the v4l2-request support code, but the build does not
# ship a decoder of that name. Hardware decode goes through the plain h264
# decoder's DRM hw config, so the hwaccel list above is the real signal. What
# can be checked here is that the v4l2-request support was compiled in at all.
if [ -e /usr/lib/arm-linux-gnueabihf/libavcodec.so.59 ]; then
    if grep -qa ff_v4l2_request_init /usr/lib/arm-linux-gnueabihf/libavcodec.so.59; then
        ok "libavcodec.so.59 is built with v4l2-request support"
    else
        bad "libavcodec.so.59 lacks v4l2-request support (wrong FFmpeg build)"
        printf '         install the v4l2request packages from apt.undo.it\n'
    fi
else
    warn "libavcodec.so.59 not at the expected path"
fi

# --------------------------------------------------------------------------
head2 "DRM device access"
# v4l2request needs the V4L2 mem2mem node; display output needs the DRM node.
if [ -d /dev/dri ]; then
    for dev in /dev/dri/card*; do
        [ -e "$dev" ] || continue
        if [ -r "$dev" ] && [ -w "$dev" ]; then
            ok "$dev is readable and writable"
        else
            bad "$dev is not readable+writable by $(id -un)"
            printf '         add the user to the "video" group and re-login\n'
        fi
    done
else
    bad "/dev/dri does not exist - is the DRM/KMS driver loaded?"
fi

if ls /dev/video* >/dev/null 2>&1; then
    ok "V4L2 nodes present ($(ls /dev/video* 2>/dev/null | tr '\n' ' '))"
else
    warn "no /dev/video* nodes; v4l2request may be unavailable"
fi

# --------------------------------------------------------------------------
head2 "GPU / EGLFS (Mesa + lima)"
# card0 is the display controller (rockchip-drm) and has no GPU. Mesa reaches
# the Mali-400 through kmsro, which must open the *render node* (renderD128).
# If that open fails, Mesa silently falls back to llvmpipe: the UI still comes
# up, so the only symptom is that every frame is rasterised on the CPU.
render_seen=0
for node in /dev/dri/renderD*; do
    [ -e "$node" ] || continue
    render_seen=1
    if [ -r "$node" ] && [ -w "$node" ]; then
        ok "$node is readable and writable"
    else
        bad "$node is not readable+writable by $(id -un) - Mesa will use llvmpipe"
        printf '         sudo usermod -aG render %s   (then log out and back in)\n' \
            "$(id -un)"
    fi
done
[ "$render_seen" -eq 1 ] || warn "no /dev/dri/renderD* node; GPU rendering is impossible"

if [ -e /usr/lib/arm-linux-gnueabihf/dri/lima_dri.so ]; then
    ok "lima_dri.so present"
else
    warn "lima_dri.so missing - install libgl1-mesa-dri (EGLFS needs it)"
fi

# With "pbuffers": true Qt requests EGL_PBUFFER_BIT as well as EGL_WINDOW_BIT,
# but lima only advertises window configs. eglChooseConfig then matches
# nothing and Qt prints "Cannot find EGLConfig", which looks like a driver
# fault rather than a config mismatch.
if [ -f /etc/eglfs.json ]; then
    if grep -Eq '"pbuffers"[[:space:]]*:[[:space:]]*true' /etc/eglfs.json; then
        bad '/etc/eglfs.json sets "pbuffers": true - lima has no pbuffer config'
        printf '         set it to false; QML does not need pbuffers\n'
    else
        ok '/etc/eglfs.json does not request pbuffers'
    fi
else
    warn "/etc/eglfs.json missing - Qt EGLFS will fall back to its defaults"
fi

# --------------------------------------------------------------------------
head2 "IR remote"
# The stock RK322x remote is NEC. rc-core decodes it to key codes on an evdev
# node, which Qt's EGLFS keyboard handler reads; the app then forwards those
# keys to Android Auto. Every link is silent when broken: the remote simply
# does nothing and no layer reports an error.
if [ -e /dev/lirc0 ]; then
    ok "/dev/lirc0 present (raw IR receiver)"
else
    warn "no /dev/lirc0 - IR receiver may be disabled in the device tree"
fi

ir_event=""
for e in /sys/class/input/event*; do
    [ -e "$e/device/name" ] || continue
    if [ "$(cat "$e/device/name" 2>/dev/null)" = "gpio_ir_recv" ]; then
        ir_event="/dev/input/$(basename "$e")"
        break
    fi
done

if [ -z "$ir_event" ]; then
    bad "no gpio_ir_recv evdev node - the kernel is not exposing the remote"
else
    ok "IR evdev node: $ir_event"

    # capabilities/key is a hex bitmap of the keys the loaded keymap can emit.
    # All zeroes means the protocol decodes but no keymap is attached, so the
    # remote produces no events at all.
    caps=$(cat "/sys/class/input/$(basename "$ir_event")/device/capabilities/key" \
        2>/dev/null || echo "")
    if printf '%s' "$caps" | grep -q '[1-9a-f]'; then
        ok "IR node has a decoded keymap"
    else
        bad "IR node has no key codes - no rc keymap loaded"
        printf '         the built-in rc-rk322x-tvbox table expects NEC address 0x4040;\n'
        printf '         the stock remote uses 0x01, so the rk322x-01 override is required\n'
    fi

    if [ -r "$ir_event" ]; then
        ok "$ir_event is readable by $(id -un)"
    else
        bad "$ir_event is not readable by $(id -un) - Qt cannot receive remote keys"
        printf '         add the user to the "input" group and re-login\n'
    fi

    # rc-core devices carry INPUT_PROP_POINTING_STICK, so udev's input_id tags
    # them as pointers only. libinput (Qt eglfs) then drops every key with
    # "missing capability CAP_KEYBOARD" even though the kernel decodes them.
    ir_props=$(udevadm info -q property -n "$ir_event" 2>/dev/null || echo "")
    if printf '%s' "$ir_props" | grep -q '^ID_INPUT_KEYBOARD=1'; then
        ok "$ir_event is tagged as a keyboard"
    else
        bad "$ir_event is not tagged as a keyboard - libinput drops its keys"
        printf '         install /etc/udev/rules.d/99-ir-receiver-keyboard.rules, then:\n'
        printf '         sudo udevadm control --reload && sudo udevadm trigger -c change -s input\n'
    fi
fi

# The stock remote uses NEC address 0x01, which the kernel's rc-rk322x-tvbox
# table does not match. Without this override rc-core emits MSC_SCAN events but
# no EV_KEY events, so the remote looks dead to Qt.
if [ -f /etc/rc_keymaps/rk322x-01.toml ]; then
    ok "IR keymap override installed (/etc/rc_keymaps/rk322x-01.toml)"
else
    bad "IR keymap override missing (/etc/rc_keymaps/rk322x-01.toml)"
fi

if grep -q 'rk322x-01.toml' /etc/rc_maps.cfg 2>/dev/null; then
    ok "/etc/rc_maps.cfg loads rk322x-01.toml on boot"
else
    bad "/etc/rc_maps.cfg has no rk322x-01.toml entry - the override will not survive a reboot"
fi

if command -v ir-keytable >/dev/null 2>&1; then
    ir_table=$(ir-keytable -s rc0 -r 2>/dev/null || true)
    if [ -z "$ir_table" ]; then
        warn "could not read the rc0 keytable (run as root or add the user to video)"
    elif printf '%s' "$ir_table" | grep -q '0x0113 = KEY_ENTER'; then
        ok "rc0 has the rk322x-01 keymap loaded"
    else
        bad "rc0 does not have the rk322x-01 keymap loaded"
        printf '         run: sudo ir-keytable -a /etc/rc_maps.cfg -s rc0\n'
    fi
else
    warn "ir-keytable not installed - cannot verify the loaded keymap"
fi

protos=$(cat /sys/class/rc/rc0/protocols 2>/dev/null || echo "")
case "$protos" in
    *"[nec]"*) ok "rc0 decodes NEC (stock RK322x remote)" ;;
    "")        warn "no /sys/class/rc/rc0/protocols" ;;
    *)         warn "rc0 does not have NEC enabled: $protos" ;;
esac

# --------------------------------------------------------------------------
head2 "Runtime library resolution"
if [ -x "$BIN_DIR/autoapp" ]; then
    # ldd writes its diagnosis to stderr and exits non-zero when it cannot
    # inspect the file at all (e.g. wrong architecture, missing ld-linux).
    # Treating empty output as "nothing missing" would report a false pass.
    ldd_out=$(ldd "$BIN_DIR/autoapp" 2>&1)
    ldd_rc=$?
    if [ "$ldd_rc" -ne 0 ]; then
        bad "ldd could not inspect autoapp:"
        printf '%s\n' "$ldd_out" | sed 's/^/         /'
    else
        missing=$(printf '%s\n' "$ldd_out" | grep 'not found' || true)
        if [ -z "$missing" ]; then
            ok "all autoapp shared libraries resolve"
        else
            bad "unresolved libraries:"
            printf '%s\n' "$missing" | sed 's/^/         /'
        fi
    fi
    if printf '%s\n' "$ldd_out" | grep -q 'libavcodec\.so\.59'; then
        ok "autoapp links against libavcodec.so.59"
    else
        warn "autoapp does not appear to link libavcodec.so.59"
    fi
fi

# --------------------------------------------------------------------------
printf '\n'
if [ "$fail" -eq 0 ]; then
    printf 'All checks passed.\n'
    exit 0
fi
printf '%d check(s) failed.\n' "$fail"
exit 1
