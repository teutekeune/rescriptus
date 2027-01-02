#!/bin/sh
# Cross-build ppcrun for jailbroken iOS 8 (armv7) without an Apple SDK.
# Needs clang, llvm-nm, python3 and Apple's ld64 (from tpoechtrager/cctools-port):
#   LD64=/path/to/ld sh ios/build.sh
set -e
export LC_ALL=C   # comm needs sorted input, and sort order depends on the locale
cd "$(dirname "$0")/.."
LD64=${LD64:-ld64}
LLVM_NM=${LLVM_NM:-llvm-nm}
O=ios/out; rm -rf $O; mkdir -p $O
CF="-target armv7-apple-ios8.0 -mcpu=cortex-a9 -O2 -std=gnu11 -ffreestanding -fbuiltin
    -fno-stack-protector -ffp-contract=off -nostdlibinc -Iios/include"
for f in src/*.c third_party/ptolemy/*.c; do clang $CF -c $f -o $O/$(basename $f .c).o; done
clang $CF -Isrc -c bench/bench.c -o $O/bench.o
clang $CF -c ios/portprobe.c -o $O/portprobe.o
clang $CF -c ios/fill.c -o $O/fill.o

# A link-time stand-in for libSystem: just the names we import. The device's
# real /usr/lib/libSystem.B.dylib is what gets loaded.
for f in $O/*.o; do "$LLVM_NM" -u -j $f; done | grep '^_' | sort -u > $O/undef
for f in $O/*.o; do "$LLVM_NM" --defined-only -j $f; done | sort -u > $O/def
{
    for s in $(comm -23 $O/undef $O/def) dyld_stub_binder; do
        case $s in
        ___std*p) printf '.data\n.align 2\n.globl %s\n%s: .long 0\n' $s $s ;;
        *)        printf '.text\n.align 2\n.globl %s\n%s: bx lr\n' $s $s ;;
        esac
    done
} > $O/libSystem.s
clang -target armv7-apple-ios8.0 -c $O/libSystem.s -o $O/libSystem.stub
# ld64 only lets /usr/lib/system/* be built without libSystem, so rename after.
$LD64 -arch armv7 -ios_version_min 8.0 -dylib -install_name /usr/lib/system/libsystem_kernel.dylib \
      -compatibility_version 1 -current_version 1 $O/libSystem.stub -o $O/libSystem.B.dylib
python3 - $O/libSystem.B.dylib <<'PY'
import sys
p = sys.argv[1]
old, new = b"/usr/lib/system/libsystem_kernel.dylib", b"/usr/lib/libSystem.B.dylib"
d = open(p, "rb").read()
assert d.count(old) == 1
open(p, "wb").write(d.replace(old, new.ljust(len(old), b"\0")))
PY
$LD64 -arch armv7 -ios_version_min 8.0 -pie $(ls $O/*.o | grep -v -e '/bench\.o' -e '/portprobe\.o' -e '/fill\.o') $O/libSystem.B.dylib -o $O/ppcrun
$LD64 -arch armv7 -ios_version_min 8.0 -pie $(ls $O/*.o | grep -v -e '/main\.o' -e '/macho\.o' -e '/syscall\.o' -e '/attrlist\.o' -e '/mach\.o' -e '/process\.o' -e '/ports\.o' -e '/nameserver\.o' -e '/signals\.o' -e '/gmem\.o' -e '/threads\.o' -e '/screen\.o' -e '/portprobe\.o' -e '/fill\.o') \
      $O/libSystem.B.dylib -o $O/ppcbench
$LD64 -arch armv7 -ios_version_min 8.0 -pie $O/portprobe.o $O/libSystem.B.dylib -o $O/portprobe
$LD64 -arch armv7 -ios_version_min 8.0 -pie $O/fill.o $O/libSystem.B.dylib -o $O/fill
echo "built $O/fill, $O/ppcrun, $O/ppcbench and $O/portprobe"
