#!/bin/sh
# Builds TESTENH.bin and TESTIIE.bin from testrom.s. Needs cc65 (ca65, ld65).
set -e
cd "$(dirname "$0")"
ca65 -D ENHANCED=1 -o enh.o testrom.s
ld65 -C testrom.cfg -o TESTENH.bin enh.o
ca65 -D ENHANCED=0 -o iie.o testrom.s
ld65 -C testrom.cfg -o TESTIIE.bin iie.o
rm -f enh.o iie.o
