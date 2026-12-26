#!/bin/sh
# Checks that this machine can run ios/build.sh, and says what is missing.
# Usage: sh ios/check.sh            (then: sh ios/build.sh)
# Set CLANG, LLVM_NM or LD64 to use tools under other names.
CLANG=${CLANG:-clang}
LLVM_NM=${LLVM_NM:-llvm-nm}
LD64=${LD64:-ld64}
fail=0

check() {  # check <label> <command...>
    label=$1; shift
    if "$@" >/dev/null 2>&1; then
        echo "ok       $label"
    else
        echo "MISSING  $label"
        fail=1
    fi
}

check "clang" command -v "$CLANG"
check "llvm-nm" command -v "$LLVM_NM"
check "ld64 (LD64=$LD64)" command -v "$LD64"

# clang has to know the armv7 iOS target, not just exist
t=$(mktemp -d); printf 'int f(void){return 0;}\n' > "$t/t.c"
check "clang can target armv7-apple-ios8.0" \
    "$CLANG" -target armv7-apple-ios8.0 -c "$t/t.c" -o "$t/t.o"
rm -rf "$t"

if [ $fail -ne 0 ]; then
    cat <<'MSG'

Missing tools. On Debian or Ubuntu, install a clang and LLVM with ARM
support, for example: sudo apt install clang llvm.
ld64 is the Mach-O linker. On Linux it comes from the cctools-port project
(https://github.com/tpoechtrager/cctools-port); I have not checked whether
any distribution packages it. Build it by that project's notes, then run
the build with LD64 set to the ld64 binary's path.
MSG
    exit 1
fi
echo "toolchain ok; run: sh ios/build.sh"
