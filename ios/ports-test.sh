#!/bin/bash
# Run on the device, next to ppcrun: bash ports-test.sh [tiger-root]
cd "$(dirname "$0")" || exit 1
T=${1:-/var/mobile/tiger}
run() { echo "== $1"; shift; RC_PORTS=1 "$@"; echo "  exit $?"; }
run "one process: register, look up, send, reply" ./ppcrun ports.bin
run "two processes: child sends to parent" ./ppcrun ports_fork.bin
run "Tiger ls with ports" env RC_ROOT="$T" ./ppcrun "$T/bin/ls" -l "$T"
run "Tiger sh with ports" env RC_ROOT="$T" ./ppcrun "$T/bin/sh" -c 'v=$(/bin/ls -d /var); echo $v'
