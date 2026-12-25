#!/usr/bin/env bash
set -euo pipefail

VERSION="1.37.0"
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORK="${ROOT}/build/busybox-src"
ARCHIVE="${ROOT}/build/busybox-${VERSION}.tar.bz2"
OUTPUT="${ROOT}/build/busybox"

command -v musl-gcc >/dev/null || {
    echo "musl-gcc is required (install musl-tools)." >&2
    exit 1
}
command -v wget >/dev/null || {
    echo "wget is required." >&2
    exit 1
}

mkdir -p "${ROOT}/build"
if [[ ! -d "${WORK}" ]]; then
    wget -q "https://busybox.net/downloads/busybox-${VERSION}.tar.bz2" -O "${ARCHIVE}"
    tar -xjf "${ARCHIVE}" -C "${ROOT}/build"
    mv "${ROOT}/build/busybox-${VERSION}" "${WORK}"
fi

# musl-tools on Debian/Ubuntu does not expose Linux UAPI headers in its include path.
# Symlink the required UAPI directories (never glibc headers) and pass via -idirafter.
UAPI_DIR="${ROOT}/build/busybox-uapi"
rm -rf "${UAPI_DIR}"
mkdir -p "${UAPI_DIR}"
for d in /usr/include/linux /usr/include/asm-generic; do
    [[ -d "${d}" ]] && ln -s "${d}" "${UAPI_DIR}/$(basename "${d}")"
done
for d in /usr/include/x86_64-linux-gnu/asm /usr/include/asm; do
    if [[ -d "${d}" ]]; then
        ln -s "${d}" "${UAPI_DIR}/asm"
        break
    fi
done
# Supply the project-maintained Linux MTD userspace ABI headers.
ln -s "${ROOT}/kernel/include/uapi/mtd" "${UAPI_DIR}/mtd"

cd "${WORK}"
make distclean >/dev/null 2>&1 || true
make defconfig

set_config() {
    local key="$1" value="$2"
    local line
    if [[ "${value}" == "n" ]]; then
        line="# ${key} is not set"
    else
        line="${key}=${value}"
    fi
    if grep -q "^# ${key} is not set$" .config; then
        sed -i "s|^# ${key} is not set$|${line}|" .config
    elif grep -q "^${key}=" .config; then
        sed -i "s|^${key}=.*$|${line}|" .config
    else
        printf '%s\n' "${line}" >> .config
    fi
}

set_config CONFIG_STATIC y
# Build BusyBox ash as both the explicit /bin/ash applet and the /bin/sh implementation.
set_config CONFIG_ASH y
set_config CONFIG_HUSH n
set_config CONFIG_SH_IS_ASH y
set_config CONFIG_SH_IS_HUSH n
set_config CONFIG_SH_IS_NONE n
set_config CONFIG_ASH_OPTIMIZE_FOR_SIZE n
set_config CONFIG_FEATURE_EDITING n
set_config CONFIG_FEATURE_SH_STANDALONE y
# The project supplies the Linux MTD UAPI headers; keep both flash utilities enabled.
set_config CONFIG_NANDWRITE y
set_config CONFIG_NANDDUMP y
set_config CONFIG_EXTRA_CFLAGS "\"-fno-pie -idirafter ${UAPI_DIR}\""
# BusyBox 1.37.0 tc applet fails against Linux 6.8+ UAPI headers (removed TCA_CBQ_*).
set_config CONFIG_TC n
set_config CONFIG_EXTRA_LDFLAGS '"-no-pie -static -Wl,-Ttext-segment=0x100000000"'

make oldconfig </dev/null >/dev/null
make -j"$(nproc)" CC=musl-gcc

install -m 0755 busybox "${OUTPUT}"

readelf -h "${OUTPUT}" | grep -q 'Type:.*EXEC'
readelf -h "${OUTPUT}" | grep -Eq 'Entry point address: +0x1[0-9a-fA-F]{8,}'
if readelf -l "${OUTPUT}" | grep -Eq 'INTERP|DYNAMIC'; then
    echo "BusyBox must be a static executable without a dynamic linker." >&2
    exit 1
fi
"${OUTPUT}" --list | grep -Fxq ash || { echo "BusyBox ash applet was not built." >&2; exit 1; }
printf 'Built static BusyBox ash at %s\n' "${OUTPUT}"
