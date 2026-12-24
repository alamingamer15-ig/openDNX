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

cd "${WORK}"
make distclean >/dev/null 2>&1 || true
make defconfig

set_config() {
    local key="$1" value="$2"
    if grep -q "^# ${key} is not set$" .config; then
        sed -i "s|^# ${key} is not set$|${key}=${value}|" .config
    elif grep -q "^${key}=" .config; then
        sed -i "s|^${key}=.*$|${key}=${value}|" .config
    else
        printf '%s=%s\n' "${key}" "${value}" >> .config
    fi
}

set_config CONFIG_STATIC y
set_config CONFIG_HUSH y
# BusyBox's SH_IS_* symbols form a Kconfig choice; defconfig selects ash.
# Explicitly clear the other choice members before selecting hush.
set_config CONFIG_SH_IS_ASH n
set_config CONFIG_SH_IS_NONE n
set_config CONFIG_SH_IS_HUSH y
set_config CONFIG_HUSH_INTERACTIVE y
set_config CONFIG_HUSH_JOB n
set_config CONFIG_HUSH_SAVEHISTORY n
set_config CONFIG_FEATURE_EDITING n
set_config CONFIG_FEATURE_SH_STANDALONE y
set_config CONFIG_EXTRA_CFLAGS '"-fno-pie"'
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
printf 'Built static BusyBox hush at %s\n' "${OUTPUT}"
