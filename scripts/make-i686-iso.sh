#!/usr/bin/env bash
set -euo pipefail
KERNEL_PATH="${1:-build/kernel-i686.elf}"
OUTPUT_ISO="${2:-build/def-not-linux-i686.iso}"
ISO_ROOT="build/iso-i686-root"
[[ -f "$KERNEL_PATH" ]] || { echo "i686 kernel ELF not found: $KERNEL_PATH" >&2; exit 1; }
rm -rf "$ISO_ROOT"
mkdir -p "$ISO_ROOT/boot/grub"
install -m 0644 "$KERNEL_PATH" "$ISO_ROOT/boot/kernel-i686.elf"
install -m 0644 grub/grub-i686.cfg "$ISO_ROOT/boot/grub/grub.cfg"
grub-mkrescue -o "$OUTPUT_ISO" "$ISO_ROOT"
echo "Created i686 GRUB ISO: $OUTPUT_ISO"
