#!/usr/bin/env bash
set -euo pipefail
ISO="${1:-build/def-not-linux-i686.iso}"
LOG="build/qemu-serial-i686.log"
mkdir -p build
set +e
timeout --signal=TERM 8s qemu-system-i386 -M pc -cpu qemu32 -m 128M \
  -cdrom "$ISO" -boot d -display none -monitor none -serial "file:$LOG" \
  -no-reboot -no-shutdown
status=$?
set -e
for expected in "Architecture: i686 (32-bit)" "VGA text output: initialized" "Status: READY"; do
  grep -Fq "$expected" "$LOG" || { echo "i686 QEMU test missing: $expected (exit $status)" >&2; cat "$LOG" >&2; exit 1; }
done
echo "QEMU i686 boot test passed."
cat "$LOG"
