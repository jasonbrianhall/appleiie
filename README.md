# Apple II Emulator

An Apple ][+ / //e / enhanced //e emulator with a GTK display, Disk II floppy
support, color graphics and sound.

## Features

- **CPU**: NMOS 6502 and 65C02 (picked automatically from the ROM), including
  decimal mode and cycle counts. Passes Klaus Dormann's 6502 functional test and
  the standard 65C02 part of the extended opcode test.
- **Machines**: Apple ][ / ][+ (12K ROM) and Apple //e / enhanced //e (16K ROM)
  - 128K //e memory: aux RAM, 80STORE/RAMRD/RAMWRT/ALTZP, internal $Cx ROM,
    language card (so Integer BASIC, ProDOS, etc. load)
- **Video**: 40- and 80-column text (inverse/flashing, lower case, MouseText
  on the enhanced //e), lo-res,
  hi-res with NTSC-style artifact color, double lo-res, double hi-res, mixed
  mode, page 2. Color, green, amber or white monitor, optional scanlines.
- **Disk II** (slot 6, two drives): `.dsk`/`.do` (DOS 3.3 order), `.po`
  (ProDOS order), `.nib`, and `.woz` (WOZ 1 and 2). WOZ disks are emulated
  bit by bit in real time, so copy-protected originals boot (tested with
  the woz-a-day Prince of Persia). Reads and **writes** — changes are saved back to the
  image file when the drive motor stops, on eject and on exit. If a program
  writes sectors a `.dsk`/`.po` file can't hold (its own format), you're
  told which tracks, and the file keeps what was there before. Read-only files
  (or `-wp`) are write-protected. Boots DOS 3.3 and ProDOS.
- **Save states and rewind**: four save-state slots per disk, each shown
  with a picture of the screen and when it was saved (F2 / Shift+F2), and
  rewind: the last five minutes are kept, a point a second, and F7 shows
  them to pick one to go back to (Shift+F7: back five seconds). A state
  holds the disks too, so a game that writes to its disk goes back with it.
- **Sound**: speaker emulation through PulseAudio/PipeWire.
- **Input**: full keyboard (arrows, Esc, Ctrl keys), Open/Closed Apple on
  Alt keys, USB/Bluetooth joysticks and gamepads (Linux `/dev/input/js*`,
  hot-pluggable), paste text into the emulator. No gamepad? The numeric
  keypad is the joystick (1-9 directions, 0 and . the buttons), or pick the
  mouse in the Input menu.
- **Frontends**: GTK window with menus, a text-only ncurses mode, a
  headless mode for scripting/tests, and an SDL3 frontend that also runs on
  **MS-DOS** (see [msdos/README.md](msdos/README.md)).

## Downloads

Every push to `main` builds a release (GitHub Actions,
`.github/workflows/build.yml`), tagged by date (`2026.12.01a`, `b`, ...):
Windows installer (MSI) and portable zip, MS-DOS zip, and Linux tarball.
See [Releases](https://github.com/jasonbrianhall/appleiie/releases).

No Apple ROM is included. The Windows and DOS versions look for
`APPLE2E.ROM` (or `APPLE2P.ROM`) next to the program, in the current folder,
and on Windows in `%APPDATA%\appleiie`. If there is none, the built-in test
ROM from `Applefreerom/` runs: DOS 3.3 disks and games boot, but there is no
BASIC.

## Building

Requires g++ (C++17), GTK 3, ncurses and pkg-config. PulseAudio development
files are optional (no sound without them).

```bash
# Debian/Ubuntu
sudo apt install g++ pkg-config libgtk-3-dev libncurses-dev libpulse-dev
./build.sh
```

If SDL3 is installed (`pkg-config sdl3`), `build.sh` also builds
`appleiie-sdl`, the SDL3 frontend: same options as below, WarpNES-style
menus (F10 or the mouse), a built-in disk browser (F3/F4) and SDL
joystick/audio. The same frontend builds with CMake (`CMakeLists.txt`),
which is how the Windows release is made (MSVC, SDL3 from vcpkg):

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build
```

The MS-DOS version is built from `msdos/` with DJGPP; see
[msdos/README.md](msdos/README.md).

## Usage

```bash
./appleiie [options] [rom.bin] [disk1] [disk2]
```

ROM images are not included. Use a 12K Apple ][+ ROM or a 16K //e ROM dump
(`$C000-$FFFF`). The machine type is detected from the ROM. Without one, the
built-in test ROM runs (no BASIC). If you start
without a disk, the machine boots straight to BASIC. You can insert a disk
later (F3) and type `PR#6` to boot it.

| Option | |
|---|---|
| `-ncurses` | Text-only terminal frontend |
| `-input FILE` | Type the contents of FILE, e.g. a BASIC listing |
| `-type TEXT` | Type TEXT (`\n` = Return, `\p` = pause one second) |
| `-wp` | Insert disks write-protected |
| `-mono` | Start with a green monochrome monitor |
| `-nosound` | Disable audio |
| `-warp` | Run unthrottled |
| `-headless SECONDS` | Run without a display for SECONDS of emulated time, then print the text screen |
| `-screenshot FILE` | With `-headless`, also save the screen as PNG |
| `-state FILE` | Start from a save state |
| `-joystick MODE` | `auto` (a gamepad, else the numeric keypad), `gamepad`, `keypad`, `mouse` or `none` |
| `-savestate FILE` | With `-headless`, save the state at the end |
| `-debug` | Write `debug.log` |

Typed and pasted text is fed in only while the program is waiting for a key,
so it isn't lost during boot or disk access.

### Examples

```bash
./appleiie apple2e.rom dos33.dsk
./appleiie apple2e.rom prodos.po games.dsk
./appleiie -ncurses -input hello.bas apple2plus.rom
./appleiie -headless 20 -type 'CATALOG\n' -screenshot cat.png apple2e.rom dos33.dsk
```

## Keys

| Key | Action |
|---|---|
| F2 / Shift+F2 | Save state / load state (four slots) |
| F3 / F4 | Insert disk in drive 1 / 2 |
| Shift+F3 / Shift+F4 | Next side or disk of the game in drive 1 / 2 |
| Ctrl+F3 | Swap the disks in drives 1 and 2 |
| F5 | Cycle color / green / amber / white monitor |
| F6 | Toggle scanlines |
| F7 / Shift+F7 | Rewind (pick a point to go back to) / back 5 seconds |
| F8 | Toggle warp speed |
| F9 | Mute |
| F12 | Reset (Ctrl-Reset) |
| Ctrl+F12 | Power cycle |
| Shift+Insert | Paste text |
| Left Alt / Right Alt | Open Apple / Closed Apple (joystick buttons 0 / 1) |
| Joystick / gamepad | Apple joystick: first two axes, buttons 1-3 |
| Keypad 1-9, 0, . | Apple joystick when no gamepad is plugged in: directions (5 centres), buttons 0 and 1 |
| Caps Lock | Toggle the Apple's caps lock (on by default) |
| Ctrl+Q | Quit |

Ctrl+C sends Ctrl-C to the Apple (breaks a running BASIC program).

Save states go in `~/.local/share/appleiie/states` (Linux),
`%APPDATA%\appleiie\states` (Windows) or `STATES` (MS-DOS), named after
the disk that was in drive 1 when the Apple was started: `Karateka.st1` to
`.st4`. They need the same ROM they were made with. Loading one can be
undone with rewind.

The Input menu picks what the Apple's joystick is: Auto (a gamepad if one
is plugged in, otherwise the numeric keypad once you use it; until then the
game port reads as empty, so games that look for a joystick don't find
one), the gamepad, the numeric keypad, the mouse (the pointer's place over
the picture is the stick, the buttons are the buttons; F10 opens the menus)
or none.

To flip a disk or change to the next one, press Shift+F3 (drive 1) or
Shift+F4 (drive 2). The other sides are found next to the disk, by name:
files whose names differ only in a side or disk number or letter at the
end, like `Prince of Persia side A.woz` / `side B.woz` or
`Ultima IV (Disk 1 of 4).dsk` ... `(Disk 4 of 4)`; after the last comes
the first again. Disks given on the command line after the first two are
gone through the same way when their names don't follow that pattern.

By default, the emulator runs at full speed while a drive motor is on. You
can turn this off under Machine → Fast Disk Access.

## Source layout

- `cpu.h`, `instructions.cpp` — 6502/65C02 core
- `memory.h/.cpp` — memory map, bank switching, soft switches, I/O dispatch
- `ppu.h/.cpp` — video renderer and keyboard
- `disk.h/.cpp` — Disk II controller, nibblizing and image saving
- `speaker.h/.cpp` — speaker sound
- `savestate.h/.cpp` — save states (the machine as bytes, files, slots)
- `rewind.h/.cpp` — rewind history
- `joystick.h/.cpp` — host joystick input
- `emulator.h` — the whole machine, shared by the frontends
- `main.cpp` — GTK / ncurses / headless frontends
- `main_sdl.cpp` — SDL3 frontend (desktop and MS-DOS)
- `sdl_gui.h/.cpp`, `GuiFontDejaVu.h` — its menus and dialogs (from WarpNES);
  `third_party/` — the TrueType font and renderer for their text on big windows
- `msdos/` — DJGPP build for MS-DOS
- `charset.h` — built-in 5×7 font (generated by `tools/genfont.py`)
- `CMakeLists.txt`, `vcpkg.json`, `res/`, `installer/` — Windows build and
  MSI installer; `res/icon.*` is drawn by `tools/make_icon.py`
- `.github/workflows/build.yml` — release builds

## License

MIT; see [LICENSE.md](LICENSE.md). Bundled third-party code keeps its own
licence: SDL3 (zlib, `msdos/SDL3/LICENSE.txt`), CWSDPMI
(`msdos/cwsdpmi/`), the DejaVu Sans Mono GUI font in `GuiFontDejaVu.h`
(Bitstream Vera licence, in the file) and `third_party/DejaVuMono.h` (the
same font as TrueType, same licence), and `third_party/stb_truetype.h`
(public domain / MIT).

## Limitations

- Copy protection only works from `.woz` images; quarter-track stepping is
  approximated to half tracks
- No 13-sector (DOS 3.2) disks
- No other peripheral cards (Mockingboard, mouse, printer, serial, clock)
