# IR remote

The board's IR receiver is a raw `gpio_ir_recv` device. Nothing in OpenAuto
talks to it directly — the kernel decodes it, Qt turns it into key events, and
the app forwards those to Android Auto. Each link can fail silently, so this
document records what is actually installed and how to test each stage.

## The chain

```
stock RK322x remote (NEC)
        │
        ▼
gpio_ir_recv  ──►  rc0  ──►  keymap rc-rk322x-tvbox
        │
        ▼
/dev/input/event1  (EV_KEY, decoded key codes)
        │
        ▼
Qt EGLFS evdevkeyboard  (opens the node at startup)
        │
        ▼
QKeyEvent  ──►  InputDevice (app-wide event filter)
        │                 │
        │                 ├─► Android Auto InputSourceService
        │                 │
        │                 └─► QML dock / page navigation
```

On this board:

| Item | Value |
|---|---|
| Receiver | `gpio_ir_recv` at `/devices/platform/ir-receiver` |
| Raw node | `/dev/lirc0` (`root:video 0660`) |
| rc device | `rc0`, protocols `[nec]` and `[lirc]` enabled |
| Keymap | `rc-rk322x-tvbox` (from the device tree) |
| evdev node | `/dev/input/event1` (`root:input 0660`) |

## Why it did nothing before

`InputSourceService::fillFeatures()` advertises the head unit's buttons during
service discovery. That list comes from `Configuration::getButtonCodes()`,
which was read from a `[Buttons]` array in `openauto.ini` — a file that does
not exist on a fresh install, and which has no UI for editing. The result was
`KeyCodes Count: 0`: Android Auto was told the head unit has no buttons and
ignored every key.

`Configuration::defaultButtonCodes()` now supplies a sensible set when the INI
file has none, and `InputDevice::handleKeyEvent()` maps the remote's keys onto
them.

## Button mapping

Kernel key → Qt key → Android Auto key code:

| Remote button | Linux key | Qt key | AA key code |
|---|---|---|---|
| Arrows | `KEY_UP/DOWN/LEFT/RIGHT` | `Key_Up/Down/Left/Right` | `DPAD_*` |
| OK | `KEY_ENTER` | `Key_Return` | `DPAD_CENTER` |
| Back | `KEY_BACK`, `KEY_BACKSPACE` | `Key_Back`, `Key_Backspace` | `BACK` |
| Home | `KEY_HOME` | `Key_Home` | `HOME` |
| Menu | `KEY_MENU` | `Key_Menu` | `MENU` |
| Vol +/− | `KEY_VOLUMEUP/DOWN` | `Key_VolumeUp/Down` | `VOLUME_UP/DOWN` |
| Mute | `KEY_MUTE` | `Key_VolumeMute` | `VOLUME_MUTE` |
| Next / Prev | `KEY_NEXTSONG`, `KEY_PREVIOUSSONG` | `Key_MediaNext`, `Key_MediaPrevious` | `MEDIA_NEXT`, `MEDIA_PREVIOUS` |
| 1 / 2 | `KEY_1`, `KEY_2` | `Key_1`, `Key_2` | `ROTARY_CONTROLLER` (wheel) |

`KEY_POWER`, `F1`–`F6`, `KEY_TEXT` and the remaining digits are deliberately
unmapped: `InputDevice` returns `false` for them, so they fall through to the
local UI instead of being swallowed.

## Local UI navigation

When no Android Auto session is running, `InputDevice` has no event handler and
every key reaches QML:

| Key | Action |
|---|---|
| Left / Right / Up / Down | move the focus ring across the bottom dock |
| Enter | activate the focused dock item |
| Back / Escape | pop the current page |
| Home | go to the home page |
| Menu | open settings |
| Vol +/− / Mute | change the local ALSA volume |

The QML handlers live on a focus-holding `Item` in `Main.qml`. They cannot live
on the root `ApplicationWindow`, because `Keys` is an attached property of
`Item` and a Window is not one — attaching it there produces
`Could not attach Keys property ... is not an Item` at startup.

## Testing

Kernel decode (no app involved):

```sh
evtest /dev/input/event1        # press buttons, watch KEY_* events
ir-keytable -s rc0 -t           # shows scancode + decoded key name
```

`ir-keytable` is a **separate Debian package** — `v4l-utils` does not contain
it:

```sh
apt install ir-keytable
```

App side: with an Android Auto session active, the log shows the advertised
button count at connection time and each key as it is forwarded. Both lines are
`info` level, so they appear without an `openauto-logs.ini`:

```
[InputSourceService] advertising 22 key codes
[InputDevice] Qt key 16777234 press     # Qt::Key_Left
```

If the first line says `0 key codes`, the phone will ignore every key and the
problem is configuration, not the receiver.

The preflight script checks the whole chain:

```sh
sh scripts/check-board.sh
```

## Remapping

The keymap comes from the device tree (`linux,rc-map-name = "rc-rk322x-tvbox"`),
so a different remote will produce different key codes. Capture them with
`evtest`, then load an override:

```sh
# /etc/rc_keymaps/openauto
# table openauto, type: NEC
0x<scancode> KEY_UP
0x<scancode> KEY_ENTER
```

```sh
ir-keytable -c -w /etc/rc_keymaps/openauto
```

To persist it, run the same command from a systemd unit ordered after
`systemd-udev-settle.service`, or change `linux,rc-map-name` in the device tree.

## Permissions

`/dev/input/event1` is `root:input 0660`. The app currently runs as root, so it
can always open it. If it is moved to an unprivileged user, add that user to
the `input` group:

```sh
sudo usermod -aG input <user>
```

Otherwise Qt silently skips the device and the remote does nothing.
