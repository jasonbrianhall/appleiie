Test ROM for appleiie (not Apple's code; written for testing)

A 16K //e-style ROM ($C000-$FFFF) that does nothing but boot the disk in
slot 6, drive 1. Every other address is RTS, so there is no BASIC, no
monitor and no Ctrl-Reset menu. Programs that call ROM routines get an
RTS back (WAIT at $FCA8 returns A=0, which the Disk II boot ROM needs).

  TESTENH.ROM   enhanced //e ID bytes (65C02)
  TESTIIE.ROM   unenhanced //e ID bytes (NMOS 6502)

Load it like any ROM:  ./appleiie TESTENH.ROM "Prince of Persia side A.woz"
Make them again:       python3 mkrom.py TESTENH.ROM enh ; python3 mkrom.py TESTIIE.ROM iie
