#!/usr/bin/env bash
set -euo pipefail
IMAGE="${1:-build/kernel-aarch64.img}"
LOG="build/qemu-serial-aarch64.log"
mkdir -p build
set +e
timeout --signal=TERM 8s qemu-system-aarch64 \
  -machine virt -cpu cortex-a57 -m 256M -nic none -kernel "$IMAGE" \
  -display none -monitor none -serial "file:$LOG" -no-reboot -no-shutdown
status=$?
set -e
for expected in "Architecture: AArch64 (arm64)" "UART: PL011 initialized" "[BOOT] minimal AArch64 platform initialization complete"; do
  grep -Fq "$expected" "$LOG" || { echo "AArch64 QEMU test missing: $expected (exit $status)" >&2; cat "$LOG" >&2; exit 1; }
done
echo "QEMU AArch64 early-boot smoke test passed."
cat "$LOG"
