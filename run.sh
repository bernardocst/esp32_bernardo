#!/bin/sh
# Build, flash and monitor one app:  ./run.sh 01_hello
# Extra args replace the default idf.py actions:  ./run.sh 01_hello build
set -eu
app="${1:?usage: ./run.sh <app> [idf.py args...]}"
shift
port="${PORT:-$(ls /dev/cu.usbmodem* 2>/dev/null | head -n1)}"
[ $# -eq 0 ] && set -- build flash monitor
exec idf.py -C "$(dirname "$0")/apps/$app" ${port:+-p "$port"} "$@"
