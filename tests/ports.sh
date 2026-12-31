#!/bin/sh
# Builds the guest programs (clang + powerpc binutils) and, on a host without
# Mach, runs the one-process test against tests/machmock.c under qemu-arm.
set -e
cd "$(dirname "$0")/.."
mkdir -p tests/out
P=powerpc-linux-gnu
$P-as -a32 -mbig tests/ports_start.s -o tests/out/ports_start.o
for v in ports ports_fork; do
    f=; [ $v = ports_fork ] && f=-DFORK
    clang --target=powerpc-linux-gnu -mcpu=750 -O1 -ffreestanding -fno-pic -msoft-float \
        -fno-builtin $f -c tests/ports_guest.c -o tests/out/$v.o
    $P-ld -Ttext=0x100000 tests/out/ports_start.o tests/out/$v.o -o tests/out/$v.elf
    $P-objcopy -O binary tests/out/$v.elf tests/out/$v.bin
done
make -s ppcrun-mock
# as a Mach-O, which gets the sparse address space that sharing needs
$P-ld -N -Ttext=0x2000 tests/out/ports_start.o tests/out/ports.o -o tests/out/ports_macho.elf
$P-objcopy -O binary --set-section-flags .bss=alloc,load,contents \
    tests/out/ports_macho.elf tests/out/ports_macho.bin
python3 tests/mkmacho.py tests/out/ports_macho.bin tests/out/ports.ppc thin
RC_PORTS=1 RC_ROOT=/ qemu-arm ./ppcrun-mock tests/out/ports.ppc
# the other calls Dock's libraries import
clang --target=powerpc-linux-gnu -mcpu=750 -O1 -ffreestanding -fno-pic -msoft-float \
    -fno-builtin -c tests/more_guest.c -o tests/out/more.o
$P-ld -Ttext=0x100000 tests/out/ports_start.o tests/out/more.o -o tests/out/more.elf
$P-objcopy -O binary --set-section-flags .bss=alloc,load,contents tests/out/more.elf tests/out/more.bin
RC_PORTS=1 qemu-arm ./ppcrun-mock tests/out/more.bin
