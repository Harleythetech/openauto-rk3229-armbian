# IR remote

The board's IR receiver is a raw `gpio_ir_recv` device. Nothing in OpenAuto
talks to it directly — the kernel decodes it, Qt turns it into key events, and
the app forwards those to Android Auto. Each link can fail silently, so this
document records what is actually installed and how to test each stage.

## The chain

```
stock RK322x remote (NEC, address 0x01)
        │
        ▼
gpio_ir_recv  ──►  rc0  ──►  keymap rk322x-01  (override)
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
| Built-in keymap | `rc-rk322x-tvbox` (device tree, NEC address `0x4040`) |
| Active keymap | `rk322x-01` (`/etc/rc_keymaps/rk322x-01.toml`, NEC address `0x01`) |
| evdev node | `/dev/input/event1` (`root:input 0660`) |

## Why it did nothing before

Three independent faults had to be fixed.

### 1. The app advertised zero buttons

`InputSourceService::fillFeatures()` advertises the head unit's buttons during
service discovery. That list comes from `Configuration::getButtonCodes()`,
which was read from a `[Buttons]` array in `openauto.ini` — a file that does
not exist on a fresh install, and which has no UI for editing. The result was
`KeyCodes Count: 0`: Android Auto was told the head unit has no buttons and
ignored every key.

`Configuration::defaultButtonCodes()` now supplies a sensible set when the INI
file has none, and `InputDevice::handleKeyEvent()` maps the remote's keys onto
them.

### 2. The kernel keymap used the wrong NEC address

The device tree loads `rc-rk322x-tvbox`. That table is written for remotes
using NEC address `0x4040`, so its scancodes are `0x4040xx`. This remote uses
address `0x01`; its scancodes are `0x1xx`. `rc-core` still decoded every press,
but found no matching entry, so it emitted only `EV_MSC`/`MSC_SCAN` and no
`EV_KEY`. `evtest` showed the presses; Qt never saw a key.

The fix is a small override table, `packaging/ir/rk322x-01.toml`, installed as
`/etc/rc_keymaps/rk322x-01.toml`. It is registered in `/etc/rc_maps.cfg`, so
the distro's udev rule reapplies it after the built-in table on every boot.

### 3. libinput refused the receiver as a keyboard

Even with correct `EV_KEY` events, Qt ignored them because it uses the eglfs
libinput backend. The rc-core input device advertises
`INPUT_PROP_POINTING_STICK` (`PROP=0x20`), so udev's `input_id` classified it as
a pointing stick and never set `ID_INPUT_KEY` / `ID_INPUT_KEYBOARD`. libinput
opened it as a pointer and discarded every key:

```
libinput bug: Event for missing capability CAP_KEYBOARD on device "gpio_ir_recv"
```

The tags are derived from the device's key bitmap, which rc-core only populates
once a keymap is loaded. Reapplying the keymap with `ir-keytable -a` (which
deploy does) can therefore drop the tags and kill the remote until the next
reboot — that is why it worked, then stopped.

`packaging/ir/99-ir-receiver-keyboard.rules` pins the tags for this device
regardless of keymap state. It must live in `/etc/udev/rules.d/` and is followed
by `udevadm control --reload` plus a `change` trigger so the running system
picks it up.

## Captured scancodes

Captured with `evtest /dev/input/event1` by pressing each button once, in
order. The arrow/OK/Home/Back codes match the kernel's `x96max` table, which
confirms the remote is from the same Amlogic-style family; only the addresses
differ.

| Remote button | Scancode | Linux key | Qt key | AA key code |
|---|---|---|---|---|
| Up | `0x116` | `KEY_UP` | `Key_Up` | `DPAD_UP` |
| Down | `0x11a` | `KEY_DOWN` | `Key_Down` | `DPAD_DOWN` |
| Left | `0x151` | `KEY_LEFT` | `Key_Left` | `DPAD_LEFT` |
| Right | `0x150` | `KEY_RIGHT` | `Key_Right` | `DPAD_RIGHT` |
| OK | `0x113` | `KEY_ENTER` | `Key_Return` | `DPAD_CENTER` |
| Back (`return`) | `0x119` | `KEY_BACK` | `Key_Back` | `BACK` |
| Erase | `0x142` | `KEY_BACKSPACE` | `Key_Backspace` | `BACK` |
| Home | `0x111` | `KEY_HOME` | `Key_Home` | `HOME` |
| Menu | `0x14c` | `KEY_MENU` | `Key_Menu` | `MENU` |
| Vol + | `0x118` | `KEY_VOLUMEUP` | `Key_VolumeUp` | `VOLUME_UP` |
| Vol − | `0x110` | `KEY_VOLUMEDOWN` | `Key_VolumeDown` | `VOLUME_DOWN` |
| Mute | `0x141` | `KEY_MUTE` | `Key_VolumeMute` | `VOLUME_MUTE` |
| 0–9 | `0x101`, `0x14e`, `0x10d`, `0x10c`, `0x14a`, `0x109`, `0x108`, `0x146`, `0x105`, `0x104` | `KEY_0`–`KEY_9` | `Key_0`–`Key_9` | see note |

Digits: `InputDevice` maps `Qt::Key_1`/`Key_2` to the rotary-controller
shortcut (wheel left/right); the other digits are not mapped to Android Auto
and fall through to QML, which currently ignores them.

Deliberately unmapped:

| Button | Scancode | Why |
|---|---|---|
| Power | `0x140` | `KEY_POWER` makes systemd-logind shut the box down. |
| SET | `0x1f2` | TV section; the remote talks to the TV directly. |
| TV IN | `0x1f3` | TV section. |
| TV Vol −/+ | `0x1f4`, `0x1f5` | TV section. |
| Setup | `0x143` | No app action yet. |
| App | `0x10f` | No app action yet. |
| Mouse | `0x100` | Toggles the remote's pointer mode. |

## Key repeat

Holding a direction produces NEC repeat frames. Qt delivers them as
`QEvent::KeyPress` with `isAutoRepeat() == true`; `InputDevice` turns each one
into a release+press pair for Android Auto, because Android injects exactly the
events it receives and does not repeat them itself. The phone therefore sees a
stream of taps and scrolls while the button is held. The same repeats reach the
QML dock when no AA session is running.

## Local UI navigation

When no Android Auto session is running, `InputDevice` has no event handler and
every key reaches QML:

| Key | Home / Music / File browser | Settings |
|---|---|---|
| Up / Down | move the focus ring across the bottom dock | move through the current category's controls, scrolling as needed |
| Left / Right | move the focus ring across the bottom dock | step a focused slider; otherwise Left returns to the category sidebar |
| Enter | activate the focused dock item | toggle the focused switch, pick the focused radio, press the focused button |
| Back / Escape | pop the current page | pop back to the previous page |
| Home | go to the home page | go to the home page |
| Menu | open settings | open settings |
| Vol +/− / Mute | change the local ALSA volume | change the local ALSA volume |

Pages take part by defining `remoteKey(event)`; `Main.qml` calls it before its
own dock handling and treats a `true` result as consumed. `SettingsPage` builds
that navigation list by walking the loaded category for items exposing
`remoteActivate()`, so a category only contains what it actually shows. The
audio output/input dropdowns expose `remoteAdjust()` too, so Left/Right cycles
the device list instead of opening a popup.

The QML handlers live on a focus-holding `Item` in `Main.qml`. They cannot live
on the root `ApplicationWindow`, because `Keys` is an attached property of
`Item` and a Window is not one — attaching it there produces
`Could not attach Keys property ... is not an Item` at startup.

## Testing

Kernel decode (no app involved):

```sh
evtest /dev/input/event1        # press buttons, watch KEY_* events
ir-keytable -s rc0 -t           # shows scancode + decoded key name
ir-keytable -s rc0 -r           # shows the loaded table
```

A working press produces `EV_KEY`/`KEY_*` with value 1, then value 0. If you
only see `EV_MSC`/`MSC_SCAN`, the keymap does not match the remote's NEC
address.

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
[InputDevice] Qt key 16777234 repeat    # held button
[InputDevice] Qt key 16777234 release
```

If the first line says `0 key codes`, the phone will ignore every key and the
problem is configuration, not the receiver.

The preflight script checks the whole chain:

```sh
sh scripts/check-board.sh
```

## Installing / remapping

The deploy script installs `rk322x-01.toml` and adds this line to
`/etc/rc_maps.cfg`:

```
gpio_ir_recv	*	rk322x-01.toml
```

The `*` matches whatever built-in table the device tree selected, so a future
DT change does not silently disable the override. The udev rule applies it at
boot; to apply it immediately:

```sh
sudo ir-keytable -a /etc/rc_maps.cfg -s rc0
```

The table is TOML:

```toml
[[protocols]]
name = "rk322x-01"
protocol = "nec"
variant = "nec"

[protocols.scancodes]
0x116 = "KEY_UP"
0x113 = "KEY_ENTER"
0x119 = "KEY_BACK"
```

To adapt a different remote, capture its scancodes with `evtest` or
`ir-keytable -t`, edit the table, and load it directly:

```sh
sudo ir-keytable -w /etc/rc_keymaps/rk322x-01.toml -s rc0
```

Keep `KEY_POWER` unmapped unless logind is told to ignore it
(`HandlePowerKey=ignore` in `/etc/systemd/logind.conf`); otherwise the remote's
power button shuts the box down.

## Permissions

`/dev/input/event1` is `root:input 0660`. The app currently runs as root, so it
can always open it. If it is moved to an unprivileged user, add that user to
the `input` group:

```sh
sudo usermod -aG input <user>
```

Otherwise Qt silently skips the device and the remote does nothing.
