#!/bin/sh
set -e
cd "$(dirname "$0")/.."
mkdir -p tests/out
P=powerpc-linux-gnu
$P-as -a32 -mbig tests/ports_start.s -o tests/out/start.o
clang --target=powerpc-linux-gnu -mcpu=750 -O1 -ffreestanding -fno-pic -msoft-float \
    -fno-builtin -c tests/signals_guest.c -o tests/out/signals.o
$P-ld -Ttext=0x100000 tests/out/start.o tests/out/signals.o -o tests/out/signals.elf
$P-objcopy -O binary tests/out/signals.elf tests/out/signals.bin
make -s ppcrun
timeout 60 qemu-arm ./ppcrun tests/out/signals.bin
