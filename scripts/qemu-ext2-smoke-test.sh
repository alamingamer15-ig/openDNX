#!/usr/bin/env bash
set -euo pipefail

ISO="${1:-build/def-not-linux.iso}"
DISK="${2:-build/disk-ext2.img}"
LOG="build/qemu-ext2-serial.log"
mkdir -p build
[[ -f "$ISO" ]] || { echo "ISO not found: $ISO" >&2; exit 1; }
[[ -f "$DISK" ]] || { echo "ext2 disk image not found: $DISK" >&2; exit 1; }

qemu-system-x86_64 \
    -M pc -cpu qemu64 -smp 2 -m 256M \
    -cdrom "$ISO" \
    -drive "file=$DISK,format=raw,if=none,id=vdisk" \
    -device virtio-blk-pci,drive=vdisk,disable-modern=on \
    -boot d \
    -display none -monitor none -serial "file:$LOG" \
    -no-reboot -no-shutdown &
qemu_pid=$!
cleanup() {
    if kill -0 "$qemu_pid" 2>/dev/null; then
        kill -TERM "$qemu_pid" 2>/dev/null || true
        wait "$qemu_pid" 2>/dev/null || true
    fi
}
trap cleanup EXIT

deadline=$((SECONDS + 120))
while (( SECONDS < deadline )); do
    if [[ -f "$LOG" ]] && grep -Fq "[VirtIO-blk] transitional PCI block device online" "$LOG" && grep -Fq "[ext2] VFS allocated file growth + chmod smoke test passed" "$LOG"; then
        echo "VirtIO-blk + ext2 + VFS disk write/chmod smoke test passed."
        exit 0
    fi
    if ! kill -0 "$qemu_pid" 2>/dev/null; then
        break
    fi
    sleep 0.5
done

echo "QEMU VirtIO/ext2 disk test did not reach the VirtIO and VFS write/chmod markers." >&2
cat "$LOG" >&2 || true
exit 1
