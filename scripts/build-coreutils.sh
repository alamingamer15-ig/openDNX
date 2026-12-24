#!/usr/bin/env bash
set -euo pipefail

VERSION="9.5"
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORK="${ROOT}/build/coreutils-src"
ARCHIVE="${ROOT}/build/coreutils-${VERSION}.tar.xz"
OUTPUT="${ROOT}/build/coreutils"

command -v musl-gcc >/dev/null || {
    echo "musl-gcc is required (install musl-tools)." >&2
    exit 1
}
command -v wget >/dev/null || {
    echo "wget is required." >&2
    exit 1
}
command -v xz >/dev/null || {
    echo "xz is required (install xz-utils)." >&2
    exit 1
}

mkdir -p "${ROOT}/build"
if [[ ! -d "${WORK}" ]]; then
    wget -q "https://ftp.gnu.org/gnu/coreutils/coreutils-${VERSION}.tar.xz" -O "${ARCHIVE}"
    tar -xJf "${ARCHIVE}" -C "${ROOT}/build"
    mv "${ROOT}/build/coreutils-${VERSION}" "${WORK}"
fi

# musl-tools on Debian/Ubuntu does not expose Linux UAPI headers in its include path.
# Symlink only linux/, asm-generic/, and asm/ (never glibc headers) and pass via -idirafter.
UAPI_DIR="${ROOT}/build/musl-uapi"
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

cd "${WORK}"
if [[ -f Makefile ]]; then
    make distclean >/dev/null 2>&1 || true
fi

# stdbuf requires libstdbuf.so (incompatible with static linking).
FORCE_UNSAFE_CONFIGURE=1 ./configure \
    CC=musl-gcc \
    CFLAGS="-O2 -fno-pie -idirafter ${UAPI_DIR}" \
    LDFLAGS="-no-pie -static" \
    --disable-nls \
    --enable-single-binary=symlinks \
    --enable-no-install-program=stdbuf,kill,uptime

make -j"$(nproc)" LDFLAGS="-no-pie -static -Wl,-Ttext-segment=0x100000000" src/coreutils
install -m 0755 src/coreutils "${OUTPUT}"

readelf -h "${OUTPUT}" | grep -q 'Type:.*EXEC'
readelf -h "${OUTPUT}" | grep -Eq 'Entry point address: +0x1[0-9a-fA-F]{8,}'
if readelf -l "${OUTPUT}" | grep -Eq 'INTERP|DYNAMIC'; then
    echo "GNU coreutils must be a static executable without a dynamic linker." >&2
    exit 1
fi
printf 'Built static GNU coreutils multicall binary at %s\n' "${OUTPUT}"
