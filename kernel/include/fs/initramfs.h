#ifndef DNL_FS_INITRAMFS_H
#define DNL_FS_INITRAMFS_H

#include <stddef.h>
#include <stdint.h>

/*
 * Unpack a Linux cpio newc ("070701") archive into the VFS for the given pid.
 * Supports directories (S_IFDIR) and regular files (S_IFREG), stopping at the
 * standard "TRAILER!!!" entry.
 *
 * Returns the number of entries unpacked (>= 0), or a negative errno on error.
 */
int dnl_initramfs_unpack_cpio(uint64_t pid, const void *archive, size_t size);

#endif
