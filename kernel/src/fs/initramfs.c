#include "fs/initramfs.h"
#include "fs/vfs.h"
#include <stddef.h>
#include <stdint.h>

#define CPIO_NEWC_HDR_SIZE 110u
#define CPIO_S_IFMT  0170000u
#define CPIO_S_IFDIR 0040000u
#define CPIO_S_IFREG 0100000u

static int parse_hex8(const char *s, uint32_t *out) {
    uint32_t val = 0u;
    for (size_t i = 0; i < 8u; ++i) {
        char c = s[i];
        uint32_t d;
        if (c >= '0' && c <= '9') d = (uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'f') d = (uint32_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = (uint32_t)(c - 'A' + 10);
        else return -1;
        val = (val << 4) | d;
    }
    *out = val;
    return 0;
}

static size_t align4(size_t n) {
    return (n + 3u) & ~(size_t)3u;
}

static int str_eq(const char *a, const char *b) {
    size_t i = 0u;
    while (a[i] && b[i] && a[i] == b[i]) ++i;
    return a[i] == b[i];
}

static int ensure_parent_dirs(uint64_t pid, const char *abs_path) {
    char tmp[256];
    size_t i = 0u;
    while (abs_path[i] && i + 1u < sizeof(tmp)) {
        tmp[i] = abs_path[i];
        if (i > 0u && abs_path[i] == '/') {
            tmp[i] = '\0';
            (void)dnl_vfs_mkdir(pid, tmp, 0755u);
            tmp[i] = '/';
        }
        ++i;
    }
    return 0;
}

static int normalize_path(const char *raw, char *out, size_t cap) {
    size_t src = 0u;
    size_t dst = 0u;
    if (!raw || cap < 2u) return -22;
    while (raw[src] == '.' && raw[src + 1u] == '/')
        src += 2u;
    while (raw[src] == '/')
        src++;
    if (raw[src] == '\0' || (raw[src] == '.' && raw[src + 1u] == '\0')) {
        out[0] = '/';
        out[1] = '\0';
        return 0;
    }
    out[dst++] = '/';
    while (raw[src] && dst + 1u < cap) {
        out[dst++] = raw[src++];
    }
    if (raw[src] != '\0') return -36; /* -ENAMETOOLONG */
    while (dst > 1u && out[dst - 1u] == '/')
        dst--;
    out[dst] = '\0';
    return 0;
}

int dnl_initramfs_unpack_cpio(uint64_t pid, const void *archive, size_t size) {
    const uint8_t *base = (const uint8_t *)archive;
    size_t pos = 0u;
    int unpacked = 0;

    if (!archive || size < CPIO_NEWC_HDR_SIZE)
        return -22; /* -EINVAL */

    while (pos + CPIO_NEWC_HDR_SIZE <= size) {
        const char *hdr = (const char *)(base + pos);
        uint32_t mode = 0u, filesize = 0u, namesize = 0u;
        size_t name_off, data_off, next_pos;
        char path[256];

        if (hdr[0] != '0' || hdr[1] != '7' || hdr[2] != '0' ||
            hdr[3] != '7' || hdr[4] != '0' || hdr[5] != '1') {
            return -22; /* Invalid cpio newc magic */
        }

        if (parse_hex8(hdr + 14, &mode) != 0 ||
            parse_hex8(hdr + 54, &filesize) != 0 ||
            parse_hex8(hdr + 94, &namesize) != 0) {
            return -22;
        }

        if (namesize == 0u || namesize > 255u)
            return -22;

        name_off = pos + CPIO_NEWC_HDR_SIZE;
        if (name_off > size || namesize > size - name_off)
            return -22;

        data_off = align4(name_off + namesize);
        if (data_off > size || filesize > size - data_off)
            return -22;

        next_pos = align4(data_off + filesize);

        const char *raw_name = (const char *)(base + name_off);
        if (raw_name[namesize - 1u] != '\0')
            return -22;

        if (str_eq(raw_name, "TRAILER!!!"))
            break;

        if (normalize_path(raw_name, path, sizeof(path)) != 0)
            return -36;

        if (str_eq(path, "/")) {
            pos = next_pos;
            continue;
        }

        uint32_t ftype = mode & CPIO_S_IFMT;
        uint32_t perm = mode & 07777u;

        if (ftype == CPIO_S_IFDIR) {
            (void)ensure_parent_dirs(pid, path);
            (void)dnl_vfs_mkdir(pid, path, perm ? perm : 0755u);
            unpacked++;
        } else if (ftype == CPIO_S_IFREG) {
            int64_t fd;
            const uint8_t *fdata = base + data_off;
            size_t written = 0u;
            (void)ensure_parent_dirs(pid, path);
            fd = dnl_vfs_open(pid, path,
                              DNL_VFS_O_CREAT | DNL_VFS_O_WRONLY | DNL_VFS_O_TRUNC,
                              perm ? perm : 0644u);
            if (fd < 0) {
                if (fd == -28) { pos = next_pos; continue; }
                return (int)fd;
            }
            while (written < filesize) {
                int64_t w = dnl_vfs_write(pid, (int)fd, fdata + written,
                                          (size_t)filesize - written);
                if (w <= 0) {
                    (void)dnl_vfs_close(pid, (int)fd);
                    if (w == -28) {
                        (void)dnl_vfs_unlink(pid, path);
                        written = 0;
                        break;
                    }
                    return w < 0 ? (int)w : -28;
                }
                written += (size_t)w;
            }
            if (written == filesize) {
                (void)dnl_vfs_chmod(pid, path, perm ? perm : 0644u);
                unpacked++;
            }
            (void)dnl_vfs_close(pid, (int)fd);
        }

        pos = next_pos;
    }

    return unpacked;
}
