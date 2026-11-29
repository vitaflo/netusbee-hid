# Configuring USBHID (`USBHID.INF`)

Each line is `NAME = VALUE`. Names and values are case-insensitive, and `;` or `#` starts a comment. Every setting is optional; anything left out uses its default. Unknown names and invalid values print a warning at boot and are skipped, so a typo never stops the driver from loading. Changes take effect at the next boot.

Settings that take `YES`/`NO` also accept `ON`/`OFF`, `TRUE`/`FALSE` and `1`/`0`.

The supplied `USBHID.INF` lists every setting with a short comment. Edit it with any text editor, on the Atari or on a computer.

## Mouse speed and acceleration

| Setting | Values | Default | Description |
|---|---|---|---|
| `MOUSE_SPEED` | 1–800 | 100 | Pointer speed as a percentage, for both axes. 100 is the same speed as the stock driver; 50 is half as fast. |
| `MOUSE_SPEED_X` | 1–800 | 100 | Horizontal speed only. Overrides `MOUSE_SPEED` for that axis when placed after it. |
| `MOUSE_SPEED_Y` | 1–800 | 100 | Vertical speed only. Overrides `MOUSE_SPEED` for that axis when placed after it. |
| `MOUSE_ACCEL_THRESHOLD` | 0–127 | 0 | Acceleration starts when the mouse moves more than this many raw counts between two checks. 0 turns acceleration off. |
| `MOUSE_ACCEL` | 100–800 | 100 | Extra speed, as a percentage, on top of `MOUSE_SPEED` while the threshold is exceeded. 200 doubles the speed during fast movements. |

For a slow, precise pointer that still crosses the screen quickly, try `MOUSE_SPEED = 40`, `MOUSE_ACCEL_THRESHOLD = 8` and `MOUSE_ACCEL = 250`.

## Mouse buttons and orientation

| Setting | Values | Default | Description |
|---|---|---|---|
| `MOUSE_INVERT_X` | YES/NO | NO | Reverses horizontal movement. |
| `MOUSE_INVERT_Y` | YES/NO | NO | Reverses vertical movement. |
| `MOUSE_SWAP_BUTTONS` | YES/NO | NO | Swaps the left and right buttons, for left-handed use. |
| `MOUSE_BUTTON3` | action or key spec | `DCLICK` | The middle button (wheel click). |
| `MOUSE_BUTTON4` | action or key spec | `S+DOWN` | The "back" side button. Shift+Down scrolls a page down in most GEM programs. |
| `MOUSE_BUTTON5` | action or key spec | `S+UP` | The "forward" side button. Shift+Up scrolls a page up. |

Button actions:

- `LEFT` acts as the left button.
- `RIGHT` acts as the right button.
- `DCLICK` sends a left double-click.
- `NONE` does nothing.
- Any [key spec](#key-specs) holds that key for as long as the button is held.

## Scroll wheel

TOS has no wheel support, so each wheel notch is turned into key presses.

| Setting | Values | Default | Description |
|---|---|---|---|
| `WHEEL_UP` | key spec | `UP` | Key sent for each notch scrolled up. |
| `WHEEL_DOWN` | key spec | `DOWN` | Key sent for each notch scrolled down. |
| `WHEEL_LEFT` | key spec | `ARROWLEFT` | Key sent for each step of horizontal scroll or tilt to the left. |
| `WHEEL_RIGHT` | key spec | `ARROWRIGHT` | Key sent for each step of horizontal scroll or tilt to the right. |
| `WHEEL_LINES` | 1–10 | 3 | Key presses per notch. At most 12 are sent at a time, so a fast spin can't flood the keyboard buffer. |

The wheel settings take keys only, not button actions. To scroll a page per notch, use `WHEEL_UP = S+UP`, `WHEEL_DOWN = S+DOWN` and `WHEEL_LINES = 1`. For programs that understand Eiffel/CT60 wheel codes, use `WHEEL_UP = 59` and `WHEEL_DOWN = 5A`.

## Keyboard mapping

| Setting | Values | Default | Description |
|---|---|---|---|
| `KEY` | `<usb usage>, <key spec>` | US layout | Remaps one USB key. The usage is the key's HID code in hex (see below); the key spec is what it sends. `NONE` disables the key. Use one `KEY` line per key. |

Keys the Atari keyboard doesn't have are mapped like this by default:

| USB key | Sends |
|---|---|
| F11 | Help |
| F12 | Undo |
| Page Up / Page Down | Shift+Up / Shift+Down |
| Home / End | Clr Home / Shift+Clr Home |
| Print Screen | Alt+Help (screen hardcopy) |
| Scroll Lock / Pause | keypad `(` / keypad `)` |
| Windows/Command keys, Num Lock, Menu | nothing |

Both Control keys send Control, and both Alt keys send Alternate.

Common USB usage codes (hex):

| Key | Usage | Key | Usage | Key | Usage |
|---|---|---|---|---|---|
| F1–F12 | 3A–45 | Home | 4A | Left Ctrl | E0 |
| Print Screen | 46 | Page Up | 4B | Left Shift | E1 |
| Scroll Lock | 47 | Delete | 4C | Left Alt | E2 |
| Pause | 48 | End | 4D | Left GUI (Win/Cmd) | E3 |
| Insert | 49 | Page Down | 4E | Right Ctrl | E4 |
| Caps Lock | 39 | Right / Left | 4F / 50 | Right Shift | E5 |
| Esc | 29 | Down / Up | 51 / 52 | Right Alt | E6 |
| Backspace | 2A | Keypad Enter | 58 | Right GUI (Win/Cmd) | E7 |

The full list is in the USB HID Usage Tables, "Keyboard/Keypad Page (0x07)".

Examples:

```
KEY = 4B, HELP        ; Page Up -> Help
KEY = 4E, UNDO        ; Page Down -> Undo
KEY = E3, 38          ; left Windows/Command -> Alternate
KEY = 39, NONE        ; disable Caps Lock
```

## Key specs

Buttons, wheel directions and `KEY` lines all describe what to send the same way:

```
[S+][C+][A+]<key>
```

- `S+`, `C+` and `A+` hold Shift, Control and Alternate while the key is sent. They can be combined, e.g. `C+A+1E`.
- `<key>` is an Atari scancode in hex (`48`, `$48` or `0x48`), or one of these names:

| Name | Scancode | Name | Scancode | Name | Scancode |
|---|---|---|---|---|---|
| `UP` | 48 | `HELP` | 62 | `TAB` | 0F |
| `DOWN` | 50 | `UNDO` | 61 | `BACKSPACE` | 0E |
| `ARROWLEFT` | 4B | `RETURN` | 1C | `DELETE` | 53 |
| `ARROWRIGHT` | 4D | `ENTER` (keypad) | 72 | `INSERT` | 52 |
| `ESC` | 01 | `SPACE` | 39 | `HOME` (Clr Home) | 47 |

- `NONE` (or `OFF`) sends nothing.

Other useful Atari scancodes: F1–F10 are 3B–44, keypad `(` and `)` are 63 and 64, and letters follow the Atari keyboard layout (A = 1E, S = 1F, and so on).

## Polling and CPU use

Each USB check costs the ST about 1.8 ms, so these settings trade responsiveness against speed.

| Setting | Values | Default | Description |
|---|---|---|---|
| `MOUSE_POLL` | 10–200 | 50 | Mouse checks per second while the mouse is in use. Higher is smoother but costs more CPU time; 50 matches the screen refresh. |
| `KEYBOARD_POLL` | 10–200 | 25 | Keyboard checks per second while it's in use. 25 is plenty for typing; very fast typists may prefer 50. |
| `IDLE_DELAY` | 0–5000 | 150 | Milliseconds without input, with nothing held down, before a device drops to its idle rate. Shorter saves CPU time during brief pauses, but below about 100 slow mouse movement can get jerky and typing slows between keys. |
| `MOUSE_IDLE_POLL` | 1–200 | 25 | Checks per second for a mouse that has gone quiet, and right after boot. The first movement after a pause can be up to 1/`MOUSE_IDLE_POLL` seconds late. Below about 20, a very quick first click after a pause can be missed. |
| `KEYBOARD_IDLE_POLL` | 1–200 | 25 | Checks per second for a keyboard that has gone quiet, and right after boot. Below about 20, a quick tap on the first key after a pause can be missed. |
| `UNUSED_POLL` | 1–200 | 2 | Checks per second for a device's extra interfaces that haven't sent anything since boot, such as the mouse interface many keyboards have. Once one sends data, it's treated like any other. |

Each device has one main interface, which is checked at its idle rate from boot: the first one that declares itself a standard keyboard or mouse, or else the first one. A mouse's only interface is always its main one. The mouse on a wireless combo receiver is usually an extra interface, so its first movement after boot can be up to half a second late with the default `UNUSED_POLL`.

All rates run on a 5 ms timer, so the time between checks is rounded to a multiple of 5 ms (60 checks a second becomes one every 15 ms, about 67 a second). An idle rate is never faster than the normal rate, and a device that is both a mouse and a keyboard uses the faster of each pair of rates.

## Other settings

| Setting | Values | Default | Description |
|---|---|---|---|
| `ALLOW_INTERRUPTS` | YES/NO | YES | Lets the ST's timer, serial and disk interrupts run while USBHID checks USB devices, decodes their data and passes keys and movement to TOS, instead of waiting until it's done. Without it, programs that keep time by counting timer interrupts, such as MIDI sequencers, run slow while USB devices are in use (by up to 10–15%). The Atari keyboard/MIDI port is let in too, except for the moment USBHID is inside TOS's keyboard or mouse routines, so they're never re-entered. Timer D, the blitter and the printer/serial handshake lines still wait. Set `NO` only if a program misbehaves with it. |
| `STATS` | YES/NO | NO | Keeps the statistics `USBSTAT.TOS` shows. Costs a little CPU time itself, so turn it on only while measuring. |
| `QUIET` | YES/NO | NO | Hides the boot messages. Errors and INF warnings are always shown. |
| `DEBUG` | YES/NO | NO | Troubleshooting mode: lists every USB device and how USBHID reads it, runs a 5-second test that prints the raw data devices send, and waits for a key press. Everything is also saved to `\USBHID.LOG` on the boot drive (the previous boot's log is kept as `\USBHID.OLD`). |

## Measuring CPU use (`USBSTAT.TOS`)

With `STATS = YES` in `USBHID.INF`, USBHID records how often it checks each device and where the time goes. Run `USBSTAT.TOS` to see the figures since boot or since it last ran; it then clears them. With `STATS = NO`, it just says the statistics are off.

| Column | Meaning |
|---|---|
| `#` | USBHID's number for the interface; matches `#N` in the `DEBUG` device list |
| `Type`, `Device`, `If` | Mouse or keyboard, the device name and the USB interface number |
| `Rate` | Current polling rate: `normal`, `idle` (`MOUSE_IDLE_POLL` or `KEYBOARD_IDLE_POLL`) or `unused` (`UNUSED_POLL`) |
| `Chk/s` | USB checks per second |
| `Data/s` | Checks per second that brought new input |
| `Avg ms`, `Max ms` | Average and longest time of one USB check |
| `USB%` | Share of the ST's time spent in this interface's USB checks |
| `TOS%` | Share spent in TOS's own mouse and keyboard routines, handling the input USBHID passed on. A mouse or keyboard on the Atari ports causes the same work |
| `Own%` | Share spent in USBHID's own processing |
| `All%` | All of the above together |

Below the table are the totals, the number of errors, and how often USBHID was still busy when its next 5 ms tick was due. Last comes, for each interface, the share of time USBHID kept all interrupts blocked and the longest single blocked stretch: this is the time other programs' timers (such as a MIDI sequencer's) can lose. With `ALLOW_INTERRUPTS = YES`, polls don't block interrupts at all and only the start and end of each timer tick are shown, which should be a small fraction of a percent. Brief blocked moments inside `NETUSBEE.PRG` and TOS aren't included.

With `ALLOW_INTERRUPTS = YES`, other programs' interrupts that run in the middle of a USB check or a call into TOS are counted in that check's time, so `USB%` and `TOS%` can read a little high.

To see what USBHID costs during a benchmark, run `USBSTAT.TOS` once to clear the counters, run the benchmark, then run `USBSTAT.TOS` again.
