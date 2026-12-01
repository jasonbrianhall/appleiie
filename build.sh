#!/bin/sh
# Builds the emulator. Sound is enabled automatically when the PulseAudio
# development files (libpulse-dev / pulseaudio-libs-devel) are installed.
set -e
AUDIO_FLAGS=""
if pkg-config --exists libpulse-simple 2>/dev/null; then
  AUDIO_FLAGS="-DWITH_AUDIO `pkg-config --cflags --libs libpulse-simple`"
else
  echo "libpulse-simple not found: building without sound"
fi
g++ -O2 -std=c++17 -o appleiie main.cpp instructions.cpp memory.cpp disk.cpp ppu.cpp speaker.cpp joystick.cpp \
  `pkg-config --cflags --libs gtk+-3.0` -DWITH_GTK -lncurses -lpthread $AUDIO_FLAGS
echo "Built ./appleiie"
