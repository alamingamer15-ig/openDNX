#!/usr/bin/env bash
set -euo pipefail
KERNEL_PATH="${1:?usage: make-iso.sh <kernel.elf> <output.iso> [busybox] [init.elf] [hello_elf.elf]}"
OUTPUT_ISO="${2:?usage: make-iso.sh <kernel.elf> <output.iso> [busybox] [init.elf] [hello_elf.elf]}"
BUSYBOX_PATH="${3:-}"
INIT_PATH="${4:-}"
HELLO_PATH="${5:-}"
ISO_ROOT="build/iso-root"
[[ -f "$KERNEL_PATH" ]] || { echo "Kernel ELF not found: $KERNEL_PATH" >&2; exit 1; }
command -v grub-mkrescue >/dev/null || { echo "grub-mkrescue is required (install grub-pc-bin, grub-common, xorriso)." >&2; exit 1; }
rm -rf "$ISO_ROOT"
mkdir -p "$ISO_ROOT/boot/grub" "$ISO_ROOT/bin" "$ISO_ROOT/lib/modules"
install -m 0644 "$KERNEL_PATH" "$ISO_ROOT/boot/kernel.elf"
install -m 0644 grub/grub.cfg "$ISO_ROOT/boot/grub/grub.cfg"
if [[ -f build/initramfs.cpio ]]; then
    install -m 0644 build/initramfs.cpio "$ISO_ROOT/boot/initramfs.cpio"
fi
if [[ -n "$BUSYBOX_PATH" ]]; then
    [[ -f "$BUSYBOX_PATH" ]] || { echo "BusyBox hush binary not found: $BUSYBOX_PATH (run 'make busybox' first)." >&2; exit 1; }
    install -m 0755 "$BUSYBOX_PATH" "$ISO_ROOT/boot/busybox"
    install -m 0755 "$BUSYBOX_PATH" "$ISO_ROOT/bin/busybox"
    ln -sf busybox "$ISO_ROOT/bin/hush"
    ln -sf busybox "$ISO_ROOT/bin/sh"
fi
if [[ -n "$INIT_PATH" && -f "$INIT_PATH" ]]; then
    install -m 0755 "$INIT_PATH" "$ISO_ROOT/boot/init.elf"
fi
if [[ -f build/coreutils ]]; then
    install -m 0755 build/coreutils "$ISO_ROOT/boot/coreutils"
    install -m 0755 build/coreutils "$ISO_ROOT/bin/coreutils"
    for cu in ls cat cp mv rm mkdir rmdir pwd echo uname touch stat chmod head tail wc env true false id whoami sleep test; do
        ln -sf coreutils "$ISO_ROOT/bin/$cu"
    done
fi
if [[ -n "$HELLO_PATH" && -f "$HELLO_PATH" ]]; then
    install -m 0755 "$HELLO_PATH" "$ISO_ROOT/bin/hello_elf"
fi
if [[ -d build/modules ]]; then
    for ko in build/modules/*.ko; do
        [[ -f "$ko" ]] && install -m 0644 "$ko" "$ISO_ROOT/lib/modules/"
    done
fi
grub-mkrescue -o "$OUTPUT_ISO" "$ISO_ROOT"
echo "Created GRUB bootable ISO with BusyBox hush: $OUTPUT_ISO"
