Apple IIe Emulator for MS-DOS
=============================

The emulator built as a 32-bit protected-mode (DPMI) DOS program with
SDL3's DOS port: VESA/VGA video, Sound Blaster, keyboard and gameport
joystick, with menus like WarpNES's. It is the same emulator as on Linux:
Apple ][+, //e and enhanced //e, Disk II with .dsk/.do/.po/.nib and .woz
(copy-protected) disks.


Running it
----------

Put APPLEIIE.EXE, a ROM and your disk images in one folder:

    C:\APPLE> APPLEIIE.EXE                     boots APPLE2E.ROM, no disk
    C:\APPLE> APPLEIIE.EXE PRINCEA.WOZ         ... with a disk in drive 1
    C:\APPLE> APPLEIIE.EXE APPLE2P.ROM DOS33.DSK GAMES.DSK
    C:\APPLE> APPLEIIE.EXE -mono DOS33.DSK     green monitor
    C:\APPLE> APPLEIIE.EXE /?                  all options

Without a ROM on the command line it looks for APPLE2E.ROM, APPLE2P.ROM
or APPLE2.ROM in the current folder. The DPMI host (CWSDPMI) is built in.

Requirements: 8 MB RAM, VGA, and a fast CPU. It has been tested in DOSBox
(`cycles=max`), not yet on real hardware; expect to need roughly a Pentium II
for full speed. A VESA BIOS gives a 640x480 hicolor mode (picture shown 1:1);
without one it uses VGA mode 13h with the picture halved. Optional: Sound Blaster with BLASTER set
(e.g. `SET BLASTER=A220 I7 D1 H5 T6`), gameport joystick.

To pick the video mode, set APPLE_VIDEO=WIDTHxHEIGHTxBITS:

    SET APPLE_VIDEO=320x200x8       VGA mode 13h (fastest)
    SET APPLE_VIDEO=640x480x16      VESA 640x480, 65536 colours


Menus and keys
--------------

Press F10 (or move the mouse and click, or right-click) for the menu bar:

    File      Insert Disk 1 / 2..., Eject, Save State..., Load State...,
              Save Screenshot, Exit
    Machine   Reset, Power Cycle, Rewind..., Back 5 Seconds,
              Keep Rewind History, Warp Speed, Fast Disk Access,
              Caps Lock, Sound
    Input     Auto Joystick, Gamepad, Numeric Keypad, Mouse, No Joystick
    Video     Color / Green / Amber / White monitor, Scanlines
    Help      Keys, About

Use the arrow keys and Enter (or the mouse); Esc closes. The Apple is
paused while a menu or dialog is open. Shortcuts:

    F1          keys
    F2          save state (four slots); Shift+F2 load state
    F3 / F4     insert disk in drive 1 / 2 (Del in the list ejects)
    Shift+F3/F4 next side or disk of the game in drive 1 / 2 (found by
                name next to it: GAME-A.DSK, GAME-B.DSK or GAME_1, GAME_2)
    Ctrl+F3     swap the disks in drives 1 and 2
    F5          colour / green / amber / white monitor
    F6          scanlines
    F7          rewind: pick a point to go back to; Shift+F7 back 5 s
    F8          warp speed
    F9          sound on/off
    F10         menus
    F12         reset (Ctrl-Reset);  Ctrl+F12 power cycle
    Alt         Left = Open Apple, Right = Closed Apple
    Keypad      without a gameport joystick: 1-9 the stick, 0 and . the
                buttons (Input menu: keypad, mouse or none)
    Caps Lock   Apple caps lock (on at start)
    Ctrl+Q      exit

Screenshots (File > Save Screenshot) are saved as SNAP0000.BMP, ...
Save states go in the STATES folder, named after the disk the Apple was
started with (KARATEKA.ST1 to .ST4). Rewind keeps up to 8 MB of history
here (about three minutes).

The emulator runs at full speed while a drive motor is on, so disks load
quickly.


Building
--------

From this folder, with a DJGPP cross compiler on the PATH
(`i586-pc-msdosdjgpp-g++`; prebuilt:
https://github.com/andrewwutw/build-djgpp/releases) or Docker (uses the
djfdyuruiry/djgpp image), plus GNU make:

    make            # builds appleiie.exe (CWSDPMI embedded)
    make dist       # build/dist/APPLEIIE, ready to copy to a DOS machine
    make run        # play it in DOSBox (this folder as C:)
    make clean

Everything needed is in this folder:

    SDL3/          SDL3 with its DOS port: the public headers and the sources
                   the DJGPP build compiles (zlib licence, SDL3/LICENSE.txt)
    sdl3-config/   SDL build configuration for DOS
    cwsdpmi/       CWSDPMI DPMI host by Charles W. Sandmann (stub, docs and
                   source; see cwsdpmi/bin/cwsdpmi.doc)

Changes to SDL3
---------------

SDL3/ is SDL's source with its DOS port, as used by SDLPoP-DOS (changes
marked "SDLPoP-DOS"), plus one change of ours, marked "appleiie-DOS":

  * src/timer/dos/SDL_systimer.c -- the clock is the CPU's time-stamp
    counter (Pentium and later), calibrated once against the BIOS tick with
    INT 1Ah, instead of uclock(); SDL_Delay() idles with the DPMI yield call.
    uclock() depends on the BIOS tick at 0040:006C, which only advances when
    IRQ0 reaches the real-mode handler. Under a hypervisor such as vmdos on
    real hardware that can stall while a protected-mode program runs, which
    froze SDL_GetTicks()/SDL_Delay() and left a blank screen. A 486 (no TSC)
    still uses uclock(). Help > About shows which clock is in use.
  * src/joystick/dos/SDL_sysjoystick.c -- gameport axes are timed with that
    clock (in microseconds) instead of uclock(), each axis reports the
    median of its last three readings, the centre is the median of the
    first five, and the range (starting at a standard stick's 24-1124 us)
    only widens when a new extreme is seen twice running. One bad reading
    -- which uclock() produced under vmdos -- used to wreck the calibration
    for good and send the stick haywire.

The program is `../main_sdl.cpp` and `../sdl_gui.cpp` (the SDL3 frontend,
which also builds on Linux/Windows/macOS) plus the emulator core in `..`.
