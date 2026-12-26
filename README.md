<a href="https://frank2350.com/"><img src="https://raw.githubusercontent.com/rh1tech/frank/master/.github/frank-banner.svg" alt="FRANK: small boards that run old computers and consoles. frank2350.com, rh1.tech, by Mikhail Matveev" width="100%"></a>

<p align="center"><a href="https://frank2350.com/"><b>frank2350.com</b></a> · <a href="https://frank2350.com/firmware">All firmware</a> · <a href="https://rh1.tech/">rh1.tech</a></p>

# frank-castle

Castlevania: Symphony of the Night running on a single RP2350, on the
**[FRANK](https://frank2350.com/)** M2 board and its relatives: HDMI picture
and sound (or the board's DAC), a USB or PS/2 keyboard, a gamepad, and the game read straight from your own
disc image on the microSD card.

| Welcome screen | Title | In the castle |
|:---:|:---:|:---:|
| ![Welcome screen](screenshots/welcome.png) | ![Title](screenshots/title.png) | ![Marble Gallery](screenshots/gameplay.png) |
| **Alucard meets Maria** | **Settings (F12)** | **Settings: keys** |
| ![The clock room](screenshots/maria.png) | ![Settings](screenshots/settings.png) | ![Keyboard](screenshots/keyboard-controls.png) |

## The game

Castlevania: Symphony of the Night (*Akumajō Dracula X: Gekka no Yasōkyoku*)
was released by Konami for the PlayStation in 1997, directed by Toru Hagihara
with Koji Igarashi as assistant director and writer, and scored by Michiru
Yamane. It follows Rondo of Blood: in 1797 Dracula's castle rises again,
Richter Belmont has disappeared, and Alucard, Dracula's son, wakes from his
sleep to enter it.

Where the earlier games went from stage to stage, Symphony of the Night is one
large castle to explore in any order the player's abilities allow: new
powers (the mist, the bat, the double jump) open new ways, and the castle is
mapped as it is explored. Alucard gains levels, equips weapons, armour and
relics, casts spells and calls familiars. Beyond the first ending is a second,
inverted castle. With the open, ability-gated map of Super Metroid it gave the
"Metroidvania" genre its name.

The game opens with the end of Rondo of Blood, Richter's fight with Dracula in
1792, then the castle entrance, Alucard's start.

## The port

The game code is the [sotn-decomp](https://github.com/Xeeynamo/sotn-decomp)
community decompilation with [psyz](https://github.com/Xeeynamo/psyz), its PS1
library layer, built the way its PC port is
([rh1tech/sotn-decomp](https://github.com/rh1tech/sotn-decomp), branch
`rp2350`, carries the port's changes). The board support, the drivers and the
menus' base are [frank-sdk](https://github.com/rh1tech/frank-sdk). The firmware
adds a PS1 GPU rasterizer
that shares the work between both cores, the SPU mixed into the HDMI signal or
the I2S DAC, the CD-ROM and the memory cards on the microSD card, and the HDMI
output.

- 256/320/368/512-wide PS1 display modes on 640x480 at 60 Hz HDMI, with every
  one of its 32768 colours
- close to 60 frames a second in play
- sound in the HDMI signal (44.1 kHz audio packets), or from the board's own
  DAC: a setting
- the whole castle and the inverted castle, every boss
- saves on the card, as on a memory card
- USB and PS/2 keyboards, NES pads, and USB gamepads: XInput (Xbox 360/One), DualShock 4, DualSense,
  Logitech F710, common clones and generic HID pads (decoded from their report
  descriptor); every button can be rebound
- a menu (F12) over the paused game, with the settings; scan lines and an FPS
  counter if wanted
- a welcome screen at power-on (the castle at night), and error screens for a
  missing card, a missing disc image or a fatal error
- flicker-free screens: double-buffered, flipped at vertical blank

## Hardware

An RP2350 board with 8 MB of PSRAM, 16 MB of flash (the firmware is about
14 MB), HDMI on the HSTX pins and a microSD slot. One image a board:

| Image | Board |
|---|---|
| `m2` | **[FRANK](https://frank2350.com/)** M2, the [Murmulator](https://murmulator.ru) M2 and other boards with its layout |
| `na`, `nb` | FRANK Next, revision A and B |
| `fz`, `fn` | FRANK Z0, FRANK Nano |
| `c2` | FRANK Core 2 / Core 2U |
| `pb` | FRANK PGA, revision B |
| `op`, `ol` | Olimex PICO-OP (Pico 2), Olimex RP2350pc |
| `af` | Adafruit Fruit Jam |

Only the M2 image has been run; the others are built from the same sources and
untested.

The M2's pins: HDMI 12-19, microSD 4-7, I2S DAC 9-11, PSRAM CS 47, PS/2
keyboard 2/3, USB keyboard or gamepad on the native USB port (a hub takes
both).

The game runs at 504 MHz only.

## Installing

1. Build your board's image from your own disc (see *Building*): there are no
   ready images to download, because a built one has parts of the game in it.
   Hold BOOTSEL, plug the board in and copy the file to the RP2350 drive, or
   use `picotool load -f`.
2. Copy your dump of the USA disc (SLUS-00067, BIN/CUE, MODE2/2352) into
   `/castle/` on a FAT32 or exFAT card:

   ```
   /castle/Castlevania - Symphony of the Night (USA).cue
   /castle/Castlevania - Symphony of the Night (USA) (Track 1).bin
   ```
3. Power the board on.

A built image contains the game's texts and the room and sprite layouts that
the build takes from the disc, so do not pass it on. The game's
saves go to `/castle/bu00/` (1.00's are used as they are), the settings to
`/frank-castle.ini`. 1.00's key and button bindings are taken over from
`/castle/castle.cfg`.

When something is wrong, an error screen says what:

| Screen | When | What happens |
|---|---|---|
| No SD card | no readable card in the slot | waits for one |
| No game disc | no `.cue` in `/castle` | any key tries again |
| The disc cannot be read | another edition, or not BIN/CUE MODE2/2352 | any key tries again |
| The game stopped | the game cannot go on | shows why; any key restarts |

![An error screen](screenshots/errors.png)

## Controls

| PS1 pad | Keyboard | Gamepad |
|---|---|---|
| D-pad | arrows | d-pad, left stick |
| Cross (jump) | X | A / cross |
| Square | Z | X / square |
| Circle | C | B / circle |
| Triangle | S | Y / triangle |
| L1 / R1 | A / D | LB / RB |
| L2 / R2 | Q / E | LT / RT |
| Start | Enter | Start |
| Select | Tab, Space | Back / Select |
| **Menu, settings** | **F12** | **Home, or Select+Start** |
| Skip the opening (debug) | F9 | |

Gamepads are matched by button position, so cross is always the bottom
button. The game's own Button Config (System menu) maps the pad buttons to
its actions as on the PS1.

F9, a debug aid, skips the opening: on the welcome screen, the title, the file
menus or Richter's prologue it goes straight to the castle entrance,
Alucard's start (the console restarts once).

### Settings

F12 (or a gamepad's Home button, or Select+Start together) pauses the game,
sound included, and opens the menu with the settings; on the welcome screen it
opens the settings.

| Group | Setting | |
|---|---|---|
| Picture | Scan lines | 0-10: a tube TV's look |
| | Big effects | light, fog and fades: Full, Reduced when slow (default), Reduced |
| | FPS counter | |
| Sound | Output | Board: its DAC, a HAT or PWM; HDMI; on boards with a codec, Speaker or Headphones |
| | Volume | 0-10 |
| Keyboard | a key for each button | Enter, then the key; Default keys |
| Gamepad | a button for each button | A, then the button; Default buttons |
| System | PSRAM clock, Flash clock | the board's top by default; lower ones if it is not stable. From the next start |
| | Welcome screen | on or off |

With the sound on Board the picture is plain DVI, for monitors that show
nothing with HDMI sound.

A start that hangs comes back with the memories at 66 MHz.

## Building

You need the Pico SDK 2.2, the Arm GNU toolchain, CMake, Ninja, Python 3 and
Rust (cargo: the decompilation's string encoder is built on the host).

```
git clone --recursive https://github.com/rh1tech/frank-castle
./build.sh [BOARD]            # M2 by default -> build-fw/m2/m2_frank-castle_hdmi.uf2
./build.sh M2 usb             # development: the USB CDC console on the native port
./release.sh 2.00             # every board -> release/
./flash.sh [build-fw/m2-usb]  # "~BOOT~" over the console, then picotool load -u -v -x
```

Options (cmake `-D...`):

- `CASTLE_SPU_REVERB=ON`: SPU reverb (about 2 ms a frame).
- `CASTLE_ARGS`: default game arguments, e.g. `--stage nz0`;
  `/castle/args.txt` on the card overrides them.

## Development

- The debug console is the USB CDC port of a `usb` build. `~BOOT~` reboots
  into BOOTSEL, `~RST~` restarts, `~C help~` lists the rest.
- `tools/castle_cmd.py` drives the game over the console (`CASTLE_UART`: its
  port): `boot STAGE`, `go STAGE ROOM`, `stat`, pad presses; `~C k home~` opens
  the menu.
- `tools/room_sweep.py`, `tools/room_perf.py`, `tools/transition_test.py`,
  `tools/save_test.py`: every room, its speed, every stage exit, a save and a
  load.
- `tools/grab.sh` grabs a frame from an HDMI capture card;
  `tools/flicker_check.py` records it and reports frames that flicker.
- `tools/host_render.sh` draws the firmware's screens on the desktop;
  `tools/prof.py` profiles the running firmware.

## Author

Mikhail Matveev <xtreme@rh1.tech>, [rh1.tech](https://rh1.tech)

## Acknowledgments

The game
- **[Konami](https://www.konami.com)**: Castlevania: Symphony of the Night
  (1997)

The game code
- **Luciano Ciccariello (Xeeynamo)** and the
  [sotn-decomp](https://github.com/Xeeynamo/sotn-decomp) contributors: the
  decompilation and its PC port
- **Xeeynamo**: [psyz](https://github.com/Xeeynamo/psyz), the PS1 libraries
  for the PC port, with its SPU

Libraries and drivers
- **Raspberry Pi Ltd**: the [Pico SDK](https://github.com/raspberrypi/pico-sdk)
  and the I2S PIO program from
  [pico-extras](https://github.com/raspberrypi/pico-extras)
- **fliperama86**: [pico_hdmi](https://github.com/fliperama86/pico_hdmi), the
  HSTX output and HDMI data islands the video driver grew from
- **Ha Thach**: [TinyUSB](https://github.com/hathach/tinyusb)
- **Ryan Wendland**: the Xbox controller driver, from
  [usb64](https://github.com/Ryzee119/usb64)
- **Fruit-Bat**: the HID report descriptor parser, from
  [pico-zxspectrum](https://github.com/fruit-bat/pico-zxspectrum)
- **drewpo28 and the pico-speccy authors**:
  [pico-speccy](https://github.com/drewpo28/pico-speccy), the gamepad
  decoders, the descriptor-decoded generic pads and the 6x10 UI font
- **ChaN**: [FatFs](http://elm-chan.org/fsw/ff/)
- **Elehobica**: the microSD SPI driver, from
  [pico_fatfs_test](https://github.com/elehobica/pico_fatfs_test)
- **Doug Lea**: [dlmalloc](https://gee.cs.oswego.edu/dl/html/malloc.html),
  the PSRAM heap

RP2350 port
- **Mikhail Matveev** ([rh1.tech](https://rh1.tech), xtreme@rh1.tech): the
  port to RP2350, the GPU rasterizer and the speed work; the board support
  and drivers from [frank-fodder](https://github.com/rh1tech/frank-fodder),
  the HDMI audio packets from
  [frank-quake2](https://github.com/rh1tech/frank-quake2), the settings window
  after [frank-idtech1](https://github.com/rh1tech/frank-idtech1)'s (from
  [frank-amiga](https://github.com/rh1tech/frank-amiga)'s prefs editor), the
  UI font by way of [frank-dino](https://github.com/rh1tech/frank-dino)

## License

frank-castle is released under the GNU Affero General Public License, version
3 or later (see `LICENSE`), inherited from sotn-decomp.

- The port's own code (`src/`, `tools/`, the board support and the drivers
  written for it) is Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>,
  AGPL-3.0-or-later.
- sotn-decomp and psyz (`third_party/sotn-decomp`) are AGPL-3.0-or-later, by
  their authors.
- The other parts keep the licences in their headers: GPL-3.0-or-later (the
  frank-fodder drivers, the UI font), MIT (TinyUSB code, the usb64 driver, the
  HID parser), BSD (FatFs, the microSD driver, the Pico SDK and its PIO
  programs), public domain (pico_hdmi, dlmalloc).

Castlevania and its data belong to Konami. The code is a decompilation of the
game and has its texts in it; the disc's other data is not in this repository.
You need your own copy.
