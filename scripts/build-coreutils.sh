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
UAPI_DIR="${ROOT}/build/coreutils-uapi"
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

# musl currently lacks the C23 checked-arithmetic header and c32tolower
# declaration expected by this Coreutils/Gnulib snapshot. Keep the fallbacks
# local to this build; do not alter the target kernel UAPI or system headers.
COMPAT_DIR="${ROOT}/build/coreutils-musl-compat"
mkdir -p "${COMPAT_DIR}"
cat > "${COMPAT_DIR}/stdckdint.h" <<'EOF'
#ifndef OPENDNX_COREUTILS_STDCKDINT_H
#define OPENDNX_COREUTILS_STDCKDINT_H
/* C23 checked arithmetic, implemented with compiler overflow builtins. */
#define ckd_add(result, a, b) __builtin_add_overflow((a), (b), (result))
#define ckd_sub(result, a, b) __builtin_sub_overflow((a), (b), (result))
#define ckd_mul(result, a, b) __builtin_mul_overflow((a), (b), (result))
#endif
EOF
cat > "${COMPAT_DIR}/musl-coreutils.h" <<'EOF'
#ifndef OPENDNX_COREUTILS_MUSL_COMPAT_H
#define OPENDNX_COREUTILS_MUSL_COMPAT_H
#include <wchar.h>
#include <uchar.h>
#include <wctype.h>
/* C23 c32tolower equivalent using musl's locale-aware wide-char primitive. */
#ifndef OPENDNX_HAVE_C32TOLOWER
#define c32tolower(c) ((char32_t) towlower((wint_t) (c)))
#endif
#endif
EOF

# Keep forced inclusion out of Make's CFLAGS expansion.
cat > "${COMPAT_DIR}/musl-coreutils-cc" <<EOF
#!/usr/bin/env bash
exec musl-gcc -include "${COMPAT_DIR}/musl-coreutils.h" "\$@"
EOF
chmod 0755 "${COMPAT_DIR}/musl-coreutils-cc"

cd "${WORK}"
if [[ -f Makefile ]]; then
    make distclean >/dev/null 2>&1 || true
fi

# stdbuf requires libstdbuf.so (incompatible with static linking).
FORCE_UNSAFE_CONFIGURE=1 ./configure \
    CC="${COMPAT_DIR}/musl-coreutils-cc" \
    CFLAGS="-O2 -fno-pie -I${COMPAT_DIR} -idirafter ${UAPI_DIR}" \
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
