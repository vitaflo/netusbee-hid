# NetUSBee HID (USBHID)

A USB mouse and keyboard driver for the Atari ST, STe and Mega STe with a NetUSBee cartridge.

The NetUSBee normally uses basic mouse and keyboard drivers (`MOUSE.PRG` and `KEYBOARD.PRG`) that work, but offer no settings: the mouse speed can't be changed, the extra buttons and keys can't be remapped, and devices such as combo keyboard/mouse receivers may not be recognised. USBHID replaces both with one driver that you can configure, handles more devices, and keeps its CPU use low.

## USBHID Features

### Mouse

- Adjustable speed from 1% to 800%, optionally for each axis. At low speeds slow movements aren't lost.
- Optional acceleration or no acceleration at all.
- Extra buttons like the middle and side buttons can each be a left click, right click, double click, or any key combination.
- Scroll wheel sends keys of your choice (arrow keys by default) to allow scrolling of windows, cursor movement, etc even in TOS.
- Left-handed button swap and axis inversion.

### Keyboard

- US layout with Atari key mappings: F11 is Help, F12 is Undo, and Page Up/Down, Home/End and Print Screen do what you'd expect.
- Any key can be remapped including to combinations such as Shift+Up.
- Caps Lock LED follows TOS's Caps Lock state, even when you toggle it on the Atari keyboard.
- Key repeat works exactly as on the Atari keyboard, which keeps working alongside the USB one.

### Compatibility and Speed

- USBHID reads each device's own description of its data, so N-key rollover keyboards, combo keyboard/mouse receivers and mice with extra buttons or high-resolution movement all work. Devices it can't fully decode fall back to the basic format every USB mouse and keyboard supports.
- USBHID checks idle devices less often and unused interfaces hardly at all, reducing CPU load. These rates can be tuned.
- Keeps MIDI sequencers such as Cubase in time. Other interrupts (the ST's timers, MIDI, serial and disk) keep running while USB devices are checked, so programs that count timer ticks don't slow down. Drivers that block them, as the stock ones do, can make Cubase run several percent slow.
- A debug mode shows every USB device and the data it sends, and saves it to a log file.  There is also a separate stats app to show CPU load.

## System Requirements

- An Atari ST, STe or Mega STe with TOS 2.00 or newer (TOS 1.x isn't supported).
- A NetUSBee.

## Installation on Atari ST

1. Download the latest zip from the [Releases](../../releases) page and unpack it.
2. Remove `MOUSE.PRG` and `KEYBOARD.PRG` from the `AUTO` folder of your boot drive on the Atari ST, if you have them.
3. Copy the files from the zip's `AUTO` folder into your `AUTO` folder, **one at a time, in this order**:
   1. `USB.PRG`
   2. `NETUS000.PRG`
   3. `USBHID.PRG`
   4. `USBHID.INF`
4. Plug in your mouse and keyboard, then switch on. At boot, USBHID shows how many mice and keyboards it found.

**Files**

| File | Purpose |
|---|---|
| `USB.PRG` | The official FreeMiNT USB stack |
| `NETUS000.PRG` | The official NetUSBee driver for 68000 machines |
| `USBHID.PRG` | This driver |
| `USBHID.INF` | Your settings (optional; without it, the defaults are used) |
| `USBSTAT.TOS` | Optional tool that shows how much CPU time USBHID uses; run it from anywhere |

`USB.PRG` and `NETUS000.PRG` are included so you always have versions that match USBHID.

**The order in AUTO matters.** TOS runs AUTO programs in the order they were copied into the folder, not alphabetically, and `USB.PRG` must run before the other two. If you get an error about `USB.PRG` or the `_USB` cookie at boot, delete the three programs and copy them again in order. Copying into a folder where files were deleted can reuse their old places, so always delete and re-copy all three when updating.

## Settings

Settings live in `USBHID.INF` in your `AUTO` folder. Edit it with any text editor; every setting is explained in the file itself, and changes take effect at the next boot. The ones you're most likely to want:

| Setting | Default | Info |
|---|---|---|
| `MOUSE_SPEED` | 100 | Pointer speed in percent; 50 is half as fast. |
| `MOUSE_ACCEL_THRESHOLD`, `MOUSE_ACCEL` | 0, 100 | Speed up fast movements. |
| `MOUSE_BUTTON3` – `MOUSE_BUTTON5` | double click, Shift+Down, Shift+Up | What the middle and side buttons do. |
| `WHEEL_LINES` | 3 | Lines scrolled per wheel notch. |
| `KEY` | | Remap a key, e.g. `KEY = 4B, HELP` makes Page Up send Help. |
| `MOUSE_POLL` | 50 | Mouse checks per second. Lower saves CPU time; higher is smoother. |

[CONFIGURATION.md](CONFIGURATION.md) describes every setting, including key codes, polling rates and `USBSTAT.TOS`.

## Troubleshooting

- **An error about `USB.PRG` at boot.** The AUTO programs are in the wrong order; see [Installation](#installation-on-atari-st).
- **A device doesn't work or behaves oddly.** Set `DEBUG = YES` in `USBHID.INF` and reboot. USBHID lists every USB device, shows how it reads each one, and prints the raw data they send for 5 seconds. This is saved to `\USBHID.LOG` on the boot drive.
- **To see how much CPU time USBHID uses.** Set `STATS = YES` in `USBHID.INF`, reboot, and run `USBSTAT.TOS`. It shows how often each device is checked, how often it sends data, and what share of the ST's time goes to USB, to TOS and to USBHID itself. Set `STATS` back to `NO` afterwards, since collecting the figures costs a little time. See [Measuring CPU use](CONFIGURATION.md#measuring-cpu-use-usbstattos) for what each column means.

## Known Limitations

- Plug devices in before switching on the Atari. The TOS USB stack only looks for devices at boot.
- Some 1000 Hz gaming mice are too fast and merge quick double-clicks into one click because the ST can't check them often enough. Ordinary mice work well.

## Building the App

### Requirements

- Thorsten Otto's m68k-atari-mint cross compiler, for macOS, Linux or Windows, from <https://tho-otto.m68k.eu/crossmint.php>. Install the binutils, gcc, mintbin and mintlib packages, and add the compiler's `bin` folder to your `PATH`.
- `git`, `make`, `curl` and `unzip`.

On macOS, for example, with the downloaded packages:

```sh
sudo tar -C / -xJf binutils-2.45-mint-20250812-bin-macos.tar.xz
sudo tar -C / -xJf gcc-13.4.0-mint-20250702-bin-macos.tar.xz
sudo tar -C / -xJf mintbin-0.4-mint-20230911-bin-macos.tar.xz
sudo tar -C /opt/cross-mint --strip-components=1 -xJf mintlib-0.60.1-mint-20240718-dev.tar.xz
export PATH="/opt/cross-mint/bin:$PATH"
```

### Build

```sh
git clone --recurse-submodules <this repository's URL>
cd <repository folder>
make
```

The finished files are in `dist/`, laid out exactly like the release zip, ready to copy to the Atari.

| Command | Does |
|---|---|
| `make` | Builds everything into `dist/` |
| `make zip` | Also creates the release zip, `dist/usbhid-<version>.zip` |
| `make clean` | Removes all build output |

`freemint/` is a git submodule holding the FreeMiNT sources USBHID compiles against, pinned to the release `USB.PRG` comes from. If you cloned without `--recurse-submodules`, run `git submodule update --init` first. The first build also downloads that same official usb4tos release to get `USB.PRG` and `NETUS000.PRG`.

## Code Layout

| File | Contents |
|---|---|
| `src/usbhid.c` | Setup, device handling, polling, statistics and debug mode |
| `src/usbhid_int.S` | Timer interrupt hook and calls into TOS |
| `src/mouse.c` | Mouse decoding, speed, acceleration, buttons and wheel |
| `src/keyboard.c` | Keyboard decoding, key map and Caps Lock LED |
| `src/hiddesc.c` | HID report descriptor parser |
| `src/config.c` | `USBHID.INF` parser and default settings |
| `src/USBHID.INF` | Default settings file; keep it in step with `config.c` |
| `src/usbstat.c`, `src/usbstat.h` | The `USBSTAT.TOS` tool and the statistics it reads |

The code follows the FreeMiNT style (tabs, a space before call parentheses) and must build with `-m68000 -mshort`. Keep the work done in the timer interrupt small. It runs with other interrupts let in, so TOS's keyboard and mouse routines must only be called through `hid_open_tos_call()`/`hid_close_tos_call()`, which stop them being re-entered.

## License

GPL version 2 or later (see `COPYING.GPL`). USBHID is based on the FreeMiNT USB mouse and keyboard drivers. The included `USB.PRG` and `NETUS000.PRG` are part of [FreeMiNT](https://github.com/freemint/freemint), also GPL; their source is in the `freemint` submodule (commit `2afc6cd`).
