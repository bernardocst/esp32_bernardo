#!/bin/sh
# Dump the whole 16 MB flash (factory firmware included) before flashing anything.
# Restore with:  python -m esptool --chip esp32s3 -p <port> write_flash 0 <file>
set -eu
port="${PORT:-$(ls /dev/cu.usbmodem* 2>/dev/null | head -n1)}"
out="$(dirname "$0")/../backups/flash-$(date +%Y%m%d-%H%M%S).bin"
mkdir -p "$(dirname "$out")"
python -m esptool --chip esp32s3 -p "$port" -b 921600 read_flash 0 0x1000000 "$out"
echo "Saved $out"
