#!/bin/sh
# Build, flash and monitor the firmware:  ./run.sh
# Pass idf.py actions to do something else:  ./run.sh build   ./run.sh flash
set -eu
port="${PORT:-$(ls /dev/cu.usbmodem* 2>/dev/null | head -n1)}"
[ $# -eq 0 ] && set -- build flash monitor
exec idf.py -C "$(dirname "$0")/firmware" ${port:+-p "$port"} "$@"
