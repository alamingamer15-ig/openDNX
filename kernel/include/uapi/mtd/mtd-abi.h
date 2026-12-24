/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
#ifndef OPENDNX_UAPI_MTD_ABI_H
#define OPENDNX_UAPI_MTD_ABI_H

#include <stdint.h>
#include <sys/ioctl.h>

/* Linux MTD userspace ABI definitions needed by common MTD utilities. */
struct erase_info_user {
    uint32_t start;
    uint32_t length;
};

struct mtd_info_user {
    uint8_t type;
    uint32_t flags;
    uint32_t size;
    uint32_t erasesize;
    uint32_t writesize;
    uint32_t oobsize;
    uint64_t padding;
};

struct mtd_oob_buf {
    uint32_t start;
    uint32_t length;
    unsigned char *ptr;
};

#define MEMGETINFO       _IOR('M', 1, struct mtd_info_user)
#define MEMERASE         _IOW('M', 2, struct erase_info_user)
#define MEMREADOOB       _IOWR('M', 4, struct mtd_oob_buf)
#define MEMGETBADBLOCK   _IOW('M', 11, int64_t)
#define MEMSETBADBLOCK   _IOW('M', 12, int64_t)
#define MTDFILEMODE      _IO('M', 19)

#endif
