#!/usr/bin/env bash
set -euo pipefail

ISO="${1:-build/def-not-linux.iso}"
DISK="${2:-build/disk-ext2.img}"
mkdir -p build
[[ -f "$ISO" ]] || { echo "ISO not found: $ISO" >&2; exit 1; }
[[ -f "$DISK" ]] || { echo "ext2 disk image not found: $DISK" >&2; exit 1; }

qemu_pid=""
cleanup() {
    if [[ -n "$qemu_pid" ]] && kill -0 "$qemu_pid" 2>/dev/null; then
        kill -TERM "$qemu_pid" 2>/dev/null || true
        wait "$qemu_pid" 2>/dev/null || true
    fi
}
trap cleanup EXIT

run_boot() {
    local boot="$1"
    local log="build/qemu-ext2-serial-boot-${boot}.log"
    rm -f "$log"

    qemu-system-x86_64 \
        -M pc -cpu qemu64 -smp 2 -m 256M \
        -cdrom "$ISO" \
        -drive "file=$DISK,format=raw,if=none,id=vdisk" \
        -device virtio-blk-pci,drive=vdisk,disable-modern=on \
        -boot d \
        -display none -monitor none -serial "file:$log" \
        -no-reboot -no-shutdown &
    qemu_pid=$!

    local deadline=$((SECONDS + 120))
    while (( SECONDS < deadline )); do
        if [[ -f "$log" ]] &&
           grep -Fq "[VirtIO-blk] transitional PCI block device online" "$log" &&
           grep -Fq "[ext2] VFS file creation + reboot-persistence sentinel passed" "$log" &&
           grep -Fq "[ext2] VFS allocated file growth + chmod smoke test passed" "$log" &&
           grep -Fq "openDNX# " "$log"; then
            cleanup
            qemu_pid=""
            echo "QEMU ext2 boot $boot: ext2 persistence and BusyBox hush prompt checks passed."
            return 0
        fi
        if ! kill -0 "$qemu_pid" 2>/dev/null; then
            break
        fi
        sleep 0.5
    done

    echo "QEMU ext2 boot $boot did not reach all filesystem markers." >&2
    cat "$log" >&2 || true
    cleanup
    qemu_pid=""
    return 1
}

# Reuse the exact same writable disk image. Boot one creates the sentinel;
# boot two must find and validate the bytes already stored on disk.
run_boot 1
run_boot 2

echo "VirtIO/ext2/VFS two-boot persistence test passed."
