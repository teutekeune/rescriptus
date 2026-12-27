#!/bin/bash
# Run on the device: bash bench.sh [tiger-root]
cd "$(dirname "$0")" || exit 1
T=${1:-/var/mobile/tiger/tiger}
[ -x "$T/bin/ls" ] || { echo "no $T/bin/ls; pass the Tiger root as argument 1"; exit 1; }
mkdir -p "$T/etc"
[ -e "$T/etc/master.passwd" ] || printf '%s\n' 'root:*:0:0::0:0:root:/var/root:/bin/sh' \
    'mobile:*:501:501::0:0:mobile:/var/mobile:/bin/sh' > "$T/etc/master.passwd"
[ -e "$T/etc/group" ] || printf '%s\n' 'wheel:*:0:root' 'mobile:*:501:' > "$T/etc/group"
guest() { RC_ROOT="$T" ./ppcrun "$T/bin/ls" "$@"; }
TIMEFORMAT='  real %R s  user %U s  sys %S s'

echo "== check: guest ls against iOS ls"
for flags in -1 -1a -1F; do
    a=$(guest $flags "$T/usr" 2>&1); rc=$?
    b=$(ls $flags "$T/usr" 2>&1)
    if [ $rc = 0 ] && [ "$a" = "$b" ]; then echo "  ok   $flags"
    else echo "  FAIL $flags (exit $rc)"; diff <(echo "$a") <(echo "$b") | head -10; fi
done
echo "== sizes (guest, then iOS)"
guest -ln "$T/bin"; ls -ln "$T/bin"

echo "== start-up: dyld + libSystem + ls, 10 runs"
time for i in 1 2 3 4 5 6 7 8 9 10; do guest "$T/bin" >/dev/null || echo "  exit $?"; done
echo "== the same with iOS ls"
time for i in 1 2 3 4 5 6 7 8 9 10; do ls "$T/bin" >/dev/null; done
echo "== ls -lR of the Tiger tree"
time guest -lR "$T" >/dev/null
if [ -x "$T/bin/sh" ]; then
    echo "== Tiger shell (fork, exec, pipes)"
    check() {  # check <script> <expected output>
        got=$(RC_ROOT="$T" ./ppcrun "$T/bin/sh" -c "$1" 2>&1); rc=$?
        if [ $rc = 0 ] && [ "$got" = "$2" ]; then echo "  ok   $1"
        else echo "  FAIL $1 (exit $rc): $got"; fi
    }
    check 'echo $((6*7))' 42
    check '(exit 7); echo $?' 7
    check 'echo a b | { read x y; echo $y; }' b
    check 'v=$(/bin/ls -d /var); echo $v' /var
    check 'sleep 1 & wait $!; echo $?' 0
    echo "== 20 forks of the Tiger shell"
    time RC_ROOT="$T" ./ppcrun "$T/bin/sh" -c 'for i in 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0; do (:); done'
else
    echo "== no $T/bin/sh: shell checks skipped"
fi

echo "== CPU kernels"
./ppcbench
