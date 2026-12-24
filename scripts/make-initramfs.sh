#!/usr/bin/env bash
set -euo pipefail
OUTPUT="${1:?usage: make-initramfs.sh <output.cpio>}"
mkdir -p "$(dirname "$OUTPUT")"

python3 - "$OUTPUT" << 'PY'
import os, sys

out_path = sys.argv[1]
ino = 1

def pad4(b: bytes) -> bytes:
    rem = len(b) & 3
    return b + (b"\x00" * (4 - rem) if rem else b"")

def entry(name: str, mode: int, data: bytes = b"") -> bytes:
    global ino
    name_b = name.encode("utf-8") + b"\x00"
    nlink = 2 if (mode & 0o170000) == 0o040000 else 1
    hdr = (
        "070701"
        f"{ino:08x}"
        f"{mode:08x}"
        f"{0:08x}"
        f"{0:08x}"
        f"{nlink:08x}"
        f"{0:08x}"
        f"{len(data):08x}"
        f"{0:08x}"
        f"{0:08x}"
        f"{0:08x}"
        f"{0:08x}"
        f"{len(name_b):08x}"
        f"{0:08x}"
    ).encode("ascii")
    ino += 1
    return pad4(hdr + name_b) + pad4(data)

chunks = []
for d in ["bin", "sbin", "etc", "lib", "lib/modules"]:
    chunks.append(entry(d, 0o040755))

def add_file(arc_path: str, host_path: str, mode: int = 0o100755):
    if os.path.isfile(host_path):
        with open(host_path, "rb") as f:
            chunks.append(entry(arc_path, mode, f.read()))
        return True
    return False

add_file("sbin/init", "build/init.elf", 0o100755)
add_file("bin/hello_elf", "build/hello_elf.elf", 0o100755)

if add_file("bin/busybox", "build/busybox", 0o100755):
    add_file("bin/hush", "build/busybox", 0o100755)
    add_file("bin/sh", "build/busybox", 0o100755)

if os.path.isdir("build/modules"):
    for fn in sorted(os.listdir("build/modules")):
        if fn.endswith(".ko"):
            add_file(f"lib/modules/{fn}", os.path.join("build/modules", fn), 0o100644)

chunks.append(entry("etc/hostname", 0o100644, b"opendnx\n"))
chunks.append(entry("etc/motd", 0o100644, b"Welcome to openDNX (initramfs VFS + lwext4 ext2 + Linux kmod)\n"))
chunks.append(entry("etc/profile", 0o100644, b"export PATH=/bin:/sbin\nexport HOME=/\n"))
chunks.append(entry("TRAILER!!!", 0o000000, b""))

with open(out_path, "wb") as f:
    for c in chunks:
        f.write(c)

print(f"Created initramfs cpio (newc): {out_path} ({os.path.getsize(out_path)} bytes, {len(chunks) - 1} entries)")
PY
