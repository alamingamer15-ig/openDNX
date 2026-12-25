#!/usr/bin/env bash
set -euo pipefail

OUTPUT="${1:?usage: build-alpine-initramfs.sh <output.cpio> <busybox> <init.elf>}"
BUSYBOX="${2:?static BusyBox binary required}"
INIT="${3:?static init ELF required}"
VERSION="${ALPINE_VERSION:-3.22.2}"
ARCH="x86_64"
ROOT="build/alpine-root"
ARCHIVE="build/alpine-minirootfs-${VERSION}-${ARCH}.tar.gz"

[[ -x "$BUSYBOX" ]] || { echo "Static BusyBox not found: $BUSYBOX" >&2; exit 1; }
[[ -x "$INIT" ]] || { echo "Init ELF not found: $INIT" >&2; exit 1; }
command -v wget >/dev/null
command -v tar >/dev/null
mkdir -p build
if [[ ! -f "$ARCHIVE" ]]; then
    wget -q "https://dl-cdn.alpinelinux.org/alpine/v3.22/releases/${ARCH}/alpine-minirootfs-${VERSION}-${ARCH}.tar.gz" -O "$ARCHIVE"
fi
rm -rf "$ROOT"
mkdir -p "$ROOT"
tar -xzf "$ARCHIVE" -C "$ROOT"

# Package the Alpine minirootfs as newc CPIO. Symlinks are materialized at
# their archive paths because the current in-kernel VFS has no symlink inode.
# The project's static ash and init are overlaid so the first boot does not
# depend on the dynamic ELF interpreter or Alpine's OpenRC script runner.
python3 - "$ROOT" "$OUTPUT" "$BUSYBOX" "$INIT" <<'PY'
import os, stat, sys

root, output, busybox, init = sys.argv[1:]
items = {}
MAX_ENTRIES = 1900
MAX_PATH = 254

def add_dir(path, mode=0o755):
    if path == ".":
        return
    items.setdefault(path, (stat.S_IFDIR | mode, b""))

def add_file(path, source, mode=None):
    if len(path.encode()) > MAX_PATH:
        return
    try:
        st = os.stat(source)
        if not stat.S_ISREG(st.st_mode):
            return
        with open(source, "rb") as f:
            data = f.read()
        m = stat.S_IMODE(st.st_mode) if mode is None else mode
        items[path] = (stat.S_IFREG | m, data)
    except (OSError, RuntimeError):
        pass

def walk(src, arc, ancestors=(), depth=0):
    if depth > 32 or len(items) >= MAX_ENTRIES:
        return
    try:
        real = os.path.realpath(src)
        st = os.stat(src)
    except OSError:
        return
    if stat.S_ISDIR(st.st_mode):
        if real in ancestors:
            return
        add_dir(arc, stat.S_IMODE(st.st_mode))
        try:
            names = sorted(os.listdir(src))
        except OSError:
            return
        for name in names:
            if name in (".", ".."):
                continue
            child_arc = name if not arc else arc + "/" + name
            if len(child_arc.encode()) > MAX_PATH:
                continue
            walk(os.path.join(src, name), child_arc, ancestors + (real,), depth + 1)
            if len(items) >= MAX_ENTRIES:
                break
    elif stat.S_ISREG(st.st_mode):
        add_file(arc, src)

# Skip pseudo-filesystems and package cache; openDNX supplies its own /dev,/proc,/tmp.
for name in sorted(os.listdir(root)):
    if name in {"dev", "proc", "sys", "run", "tmp", "var"}:
        continue
    walk(os.path.join(root, name), name)

# Ensure essential mount points and runtime directories exist.
for path in ("dev", "proc", "sys", "tmp", "run", "root", "var", "var/tmp"):
    add_dir(path, 0o755)

# Overlay the known-working static shell and init entry point.
add_file("bin/busybox", busybox, 0o755)
add_file("bin/ash", busybox, 0o755)
add_file("bin/sh", busybox, 0o755)
add_file("sbin/init", init, 0o755)

# Build parent directories and ensure archive ordering creates directories first.
for path in list(items):
    parent = os.path.dirname(path)
    while parent and parent != ".":
        add_dir(parent)
        parent = os.path.dirname(parent)

ordered = sorted(items.items(), key=lambda x: (x[0].count("/"), x[0]))
if len(ordered) > MAX_ENTRIES:
    raise SystemExit(f"Alpine initramfs has {len(ordered)} entries; VFS archive limit is {MAX_ENTRIES}")

def pad4(data):
    return data + b"\\0" * ((-len(data)) & 3)

chunks = []
ino = 1
for name, (mode, data) in ordered:
    encoded = name.encode() + b"\\0"
    nlink = 2 if stat.S_ISDIR(mode) else 1
    fields = (ino, mode, 0, 0, nlink, 0, len(data), 0, 0, 0, 0, len(encoded), 0)
    header = b"070701" + b"".join(f"{v:08x}".encode() for v in fields)
    chunks.append(pad4(header + encoded) + pad4(data))
    ino += 1
trailer = b"TRAILER!!!\\0"
header = b"070701" + b"".join(f"{v:08x}".encode() for v in
    (ino, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, len(trailer), 0))
chunks.append(pad4(header + trailer))
os.makedirs(os.path.dirname(output) or ".", exist_ok=True)
with open(output, "wb") as f:
    for chunk in chunks:
        f.write(chunk)
print(f"Built Alpine {os.path.join(root, 'etc/alpine-release')} initramfs: {output} ({len(ordered)} entries)")
PY

echo "Alpine minirootfs packaged with openDNX static init and BusyBox ash: $OUTPUT"
