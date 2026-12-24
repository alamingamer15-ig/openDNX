/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
#ifndef OPENDNX_UAPI_MTD_ABI_H
#define OPENDNX_UAPI_MTD_ABI_H

#include <stdint.h>
#include <sys/ioctl.h>

/* Linux MTD userspace ABI. Field widths and ioctl encodings follow upstream. */
#define MTD_ABSENT 0
#define MTD_RAM 1
#define MTD_ROM 2
#define MTD_NORFLASH 3
#define MTD_NANDFLASH 4
#define MTD_DATAFLASH 6
#define MTD_UBIVOLUME 7
#define MTD_MLCNANDFLASH 8

#define MTD_WRITEABLE 0x0400
#define MTD_BIT_WRITEABLE 0x0800
#define MTD_NO_ERASE 0x1000
#define MTD_POWERUP_LOCK 0x2000
#define MTD_SLC_ON_MLC_EMULATION 0x4000
#define MTD_CAP_ROM 0
#define MTD_CAP_RAM (MTD_WRITEABLE | MTD_BIT_WRITEABLE | MTD_NO_ERASE)
#define MTD_CAP_NORFLASH (MTD_WRITEABLE | MTD_BIT_WRITEABLE)
#define MTD_CAP_NANDFLASH MTD_WRITEABLE
#define MTD_CAP_NVRAM (MTD_WRITEABLE | MTD_BIT_WRITEABLE | MTD_NO_ERASE)

#define MTD_NANDECC_OFF 0
#define MTD_NANDECC_PLACE 1
#define MTD_NANDECC_AUTOPLACE 2
#define MTD_NANDECC_PLACEONLY 3
#define MTD_NANDECC_AUTOPL_USR 4
#define MTD_OTP_OFF 0
#define MTD_OTP_FACTORY 1
#define MTD_OTP_USER 2

struct erase_info_user { uint32_t start, length; };
struct erase_info_user64 { uint64_t start, length; };
struct mtd_oob_buf { uint32_t start, length; unsigned char *ptr; };
struct mtd_oob_buf64 { uint64_t start; uint32_t pad, length; uint64_t usr_ptr; };
struct mtd_info_user {
    uint8_t type;
    uint32_t flags, size, erasesize, writesize, oobsize;
    uint64_t padding;
};
struct region_info_user { uint32_t offset, erasesize, numblocks, regionindex; };
struct otp_info { uint32_t start, length, locked; };
struct nand_oobinfo {
    uint32_t useecc, eccbytes;
    uint32_t oobfree[8][2];
    uint32_t eccpos[32];
};
struct nand_oobfree { uint32_t offset, length; };
#define MTD_MAX_OOBFREE_ENTRIES 8
#define MTD_MAX_ECCPOS_ENTRIES 64
struct nand_ecclayout_user {
    uint32_t eccbytes;
    uint32_t eccpos[MTD_MAX_ECCPOS_ENTRIES];
    uint32_t oobavail;
    struct nand_oobfree oobfree[MTD_MAX_OOBFREE_ENTRIES];
};
struct mtd_ecc_stats { uint32_t corrected, failed, badblocks, bbtblocks; };

enum { MTD_OPS_PLACE_OOB = 0, MTD_OPS_AUTO_OOB = 1, MTD_OPS_RAW = 2 };
struct mtd_write_req {
    uint64_t start, len, ooblen, usr_data, usr_oob;
    uint8_t mode, padding[7];
};
struct mtd_read_req_ecc_stats {
    uint32_t uncorrectable_errors, corrected_bitflips, max_bitflips;
};
struct mtd_read_req {
    uint64_t start, len, ooblen, usr_data, usr_oob;
    uint8_t mode, padding[7];
    struct mtd_read_req_ecc_stats ecc_stats;
};

#define MEMGETINFO _IOR('M', 1, struct mtd_info_user)
#define MEMERASE _IOW('M', 2, struct erase_info_user)
#define MEMWRITEOOB _IOWR('M', 3, struct mtd_oob_buf)
#define MEMREADOOB _IOWR('M', 4, struct mtd_oob_buf)
#define MEMLOCK _IOW('M', 5, struct erase_info_user)
#define MEMUNLOCK _IOW('M', 6, struct erase_info_user)
#define MEMGETREGIONCOUNT _IOR('M', 7, int)
#define MEMGETREGIONINFO _IOWR('M', 8, struct region_info_user)
#define MEMGETOOBSEL _IOR('M', 10, struct nand_oobinfo)
#define MEMGETBADBLOCK _IOW('M', 11, int64_t)
#define MEMSETBADBLOCK _IOW('M', 12, int64_t)
#define OTPSELECT _IOR('M', 13, int)
#define OTPGETREGIONCOUNT _IOW('M', 14, int)
#define OTPGETREGIONINFO _IOW('M', 15, struct otp_info)
#define OTPLOCK _IOR('M', 16, struct otp_info)
#define ECCGETLAYOUT _IOR('M', 17, struct nand_ecclayout_user)
#define ECCGETSTATS _IOR('M', 18, struct mtd_ecc_stats)
#define MTDFILEMODE _IO('M', 19)
#define MEMERASE64 _IOW('M', 20, struct erase_info_user64)
#define MEMWRITEOOB64 _IOWR('M', 21, struct mtd_oob_buf64)
#define MEMREADOOB64 _IOWR('M', 22, struct mtd_oob_buf64)
#define MEMISLOCKED _IOR('M', 23, struct erase_info_user)
#define MEMWRITE _IOWR('M', 24, struct mtd_write_req)
#define OTPERASE _IOW('M', 25, struct otp_info)
#define MEMREAD _IOWR('M', 26, struct mtd_read_req)

enum mtd_file_modes {
    MTD_FILE_MODE_NORMAL = MTD_OTP_OFF,
    MTD_FILE_MODE_OTP_FACTORY = MTD_OTP_FACTORY,
    MTD_FILE_MODE_OTP_USER = MTD_OTP_USER,
    MTD_FILE_MODE_RAW
};

static inline int mtd_type_is_nand_user(const struct mtd_info_user *mtd) {
    return mtd && (mtd->type == MTD_NANDFLASH ||
                   mtd->type == MTD_MLCNANDFLASH);
}
#endif
