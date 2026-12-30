Test ROM for appleiie (not Apple's code; written for testing)

A 16K //e-style ROM ($C000-$FFFF) with a small monitor of its own: the
usual routines at their usual addresses (text output with windows and
scrolling, keyboard input, line input, lo-res graphics, paddles, WAIT,
reset and interrupts). That is enough for DOS 3.3 to boot, so disks that
BRUN a program (Lode Runner, for example) work, and so do disks with their
own boot code (Prince of Persia).

There is no BASIC. You get a "]" prompt that takes DOS commands (CATALOG,
BRUN and so on). PR#6 boots the disk in slot 6, as in BASIC, even when
no DOS is loaded; anything else says "?NO BASIC IN THIS TEST ROM".
Disks that start a BASIC program need a real Apple //e ROM.

  TESTENH.bin   enhanced //e ID bytes (65C02)
  TESTIIE.bin   unenhanced //e ID bytes (NMOS 6502)

The emulator has TESTENH.bin built in (testrom.h) and uses it when no
Apple ROM is found.

Load it like any ROM:  ./appleiie Applefreerom/TESTENH.bin "Lode Runner.do"
Make them again:       Applefreerom/build.sh   (needs cc65 and python3; also
                       rewrites ../testrom.h)
