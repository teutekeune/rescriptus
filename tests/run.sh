#!/bin/sh
mkdir -p tests/out; cd tests/out
P=powerpc-linux-gnu; fail=0
for s in $(seq 1 ${N:-200}); do
    python3 ../gen.py $s > t.s
    $P-as -mregnames -a32 -mbig t.s -o t.o 2>/dev/null || $P-as t.s -o t.o || exit 1
    $P-ld -Ttext=0x100000 -Tdata=0x200000 t.o -o t.elf || exit 1
    $P-objcopy -O binary t.elf t.bin
    qemu-ppc -cpu 7400 t.elf > ref || { echo "reference run failed"; exit 1; }
    qemu-arm ../../ppcrun t.bin > got && [ -s ref ] && cmp -s ref got || { echo "seed $s differs"; fail=$((fail+1)); }
done
# self-modifying code; exit status must be 2 (old code) + 40 (new code)
$P-as ../smc.s -o smc.o && $P-ld -Ttext=0x100000 smc.o -o smc.elf || exit 1
$P-objcopy -O binary smc.elf smc.bin
qemu-arm ../../ppcrun smc.bin; have=$?
[ $have = 42 ] || { echo "smc: want 42, got $have"; fail=$((fail+1)); }
# guest threads and Mach semaphores
$P-as -mregnames -a32 -mbig ../threads.s -o threads.o && $P-ld -Ttext=0x100000 threads.o -o threads.elf || exit 1
$P-objcopy -O binary threads.elf threads.bin
timeout 30 qemu-arm ../../ppcrun threads.bin; have=$?
[ $have = 42 ] || { echo "threads: want 42, got $have"; fail=$((fail+1)); }
# task_info, vm_region, vm_msync
$P-as -mregnames -a32 -mbig ../vmcalls.s -o vmcalls.o && $P-ld -N -Ttext=0x2000 vmcalls.o -o vmcalls.elf || exit 1
$P-objcopy -O binary vmcalls.elf vmcalls.bin
python3 ../mkmacho.py vmcalls.bin vmcalls.ppc thin
qemu-arm ../../ppcrun vmcalls.ppc; have=$?
[ $have = 42 ] || { echo "vmcalls: want 42, got $have"; fail=$((fail+1)); }
# static Mach-O loading, thin and fat
$P-as ../hello.s -o hello.o && $P-ld -Ttext=0x2000 hello.o -o hello.elf || exit 1
$P-objcopy -O binary hello.elf hello.bin
for kind in thin fat; do
    python3 ../mkmacho.py hello.bin hello.$kind $kind
    out=$(qemu-arm ../../ppcrun hello.$kind hi); rc=$?
    [ "$out" = hi ] && [ $rc = 2 ] || { echo "macho $kind: got '$out' $rc"; fail=$((fail+1)); }
done
# file and memory syscalls
$P-as ../files.s -o files.o && $P-ld -Ttext=0x2000 files.o -o files.elf || exit 1
$P-objcopy -O binary files.elf files.bin
python3 ../mkmacho.py files.bin files.ppc thin
printf 'big-endian file test\n' > in.txt
{ cat in.txt; tail -c 4 in.txt; } > want.txt
rm -f out.txt
qemu-arm ../../ppcrun files.ppc in.txt out.txt; rc=$?
[ $rc = 0 ] && cmp -s want.txt out.txt || { echo "files: failed at step $rc"; fail=$((fail+1)); }
# getattrlist: the reply's layout, byte for byte
$P-as -mregnames -a32 -mbig ../attrlist.s -o attrlist.o && $P-ld -N -Ttext=0x2000 attrlist.o -o attrlist.elf || exit 1
$P-objcopy -O binary attrlist.elf attrlist.bin
python3 ../mkmacho.py attrlist.bin attrlist.ppc thin
python3 - <<'PY'
import struct
full = struct.pack(">IiIIQ8s", 32, 20, 7, 1, 21, b"in.txt")
open("attr.want", "wb").write(full + full[:20] + bytes(4))
PY
printf 'big-endian file test\n' > in.txt
qemu-arm ../../ppcrun attrlist.ppc > attr.got; rc=$?
[ $rc = 0 ] && cmp -s attr.want attr.got || { echo "getattrlist: failed, status $rc"; fail=$((fail+1)); }
echo "$fail failures"; [ $fail -eq 0 ]
