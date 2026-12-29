#!/bin/sh
# Links inside RC_ROOT, seen by Tiger's own shell and ls:  sh tests/paths.sh TREE
# TREE needs bin/sh, bin/ls and their libraries.
cd "$(dirname "$0")/.."
T=$1
[ -x "$T/bin/sh" ] || { echo "usage: sh tests/paths.sh tiger-root"; exit 2; }
d=rc-paths-test
rm -rf "$T/$d"; mkdir -p "$T/$d/real/sub"
echo inside > "$T/$d/real/file"
ln -s /$d/real "$T/$d/absdir"              # absolute: must stay in the tree
ln -s /$d/real/file "$T/$d/absfile"
ln -s real/file "$T/$d/relfile"
ln -s ../../absfile "$T/$d/real/sub/chain"    # relative, then absolute
ln -s /$d/loop "$T/$d/loop"
fail=0
check() {
    got=$(RC_ROOT="$T" $RUN ./ppcrun "$T/bin/sh" -c "$1" 2>&1)
    if [ "$got" = "$2" ]; then echo "ok   $1"; else echo "FAIL $1: $got"; fail=1; fi
}
check "read x < /$d/absfile; echo \$x" inside
check "read x < /$d/absdir/file; echo \$x" inside
check "read x < /$d/relfile; echo \$x" inside
check "read x < /$d/real/sub/chain; echo \$x" inside
check "[ -L /$d/absfile ] && echo link" link
check "[ -f /$d/absfile ] && echo file" file
check "cd /$d/absdir && read x < file; echo \$x" inside
check "echo new > /$d/absdir/made; read x < /$d/real/made; echo \$x" new
check "[ -e /$d/loop ] || echo loop-stops" loop-stops
rm -rf "$T/$d"
exit $fail
