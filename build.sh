#!/bin/sh
# Builds the emulator.
#   ./appleiie      GTK + ncurses frontend (needs GTK 3). Sound is enabled
#                   automatically when PulseAudio dev files are installed.
#   ./appleiie-sdl  SDL3 frontend, built too when SDL3 is found by pkg-config
#                   (the same frontend as the MS-DOS build in msdos/).
set -e
SRCS="instructions.cpp memory.cpp disk.cpp ppu.cpp speaker.cpp savestate.cpp rewind.cpp"

AUDIO_FLAGS=""
if pkg-config --exists libpulse-simple 2>/dev/null; then
  AUDIO_FLAGS="-DWITH_AUDIO `pkg-config --cflags --libs libpulse-simple`"
else
  echo "libpulse-simple not found: GTK build without sound"
fi
g++ -O2 -std=c++17 -o appleiie main.cpp joystick.cpp $SRCS \
  `pkg-config --cflags --libs gtk+-3.0` -DWITH_GTK -lncurses -lpthread $AUDIO_FLAGS
echo "Built ./appleiie"

if pkg-config --exists sdl3 2>/dev/null; then
  g++ -O2 -std=c++17 -o appleiie-sdl main_sdl.cpp sdl_gui.cpp $SRCS `pkg-config --cflags --libs sdl3`
  echo "Built ./appleiie-sdl"
else
  echo "SDL3 not found: skipping ./appleiie-sdl (see msdos/ for the DOS build)"
fi
