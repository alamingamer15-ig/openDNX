#include "mtd/mtd.h"

#define MTD_IOC_NRBITS 8u
#define MTD_IOC_TYPEBITS 8u
#define MTD_IOC_SIZEBITS 14u
#define MTD_IOC_DIRBITS 2u
#define MTD_IOC_NRSHIFT 0u
#define MTD_IOC_TYPESHIFT (MTD_IOC_NRSHIFT + MTD_IOC_NRBITS)
#define MTD_IOC_SIZESHIFT (MTD_IOC_TYPESHIFT + MTD_IOC_TYPEBITS)
#define MTD_IOC_DIRSHIFT (MTD_IOC_SIZESHIFT + MTD_IOC_SIZEBITS)
#define MTD_IOC_WRITE 1u
#define MTD_IOC_READ 2u
#define MTD_IOC(dir, type, nr, size) \
    (((dir) << MTD_IOC_DIRSHIFT) | ((type) << MTD_IOC_TYPESHIFT) | \
     ((nr) << MTD_IOC_NRSHIFT) | ((size) << MTD_IOC_SIZESHIFT))
#define MTD_IOR(type, nr, object) \
    MTD_IOC(MTD_IOC_READ, (type), (nr), sizeof(object))
#define MTD_IOW(type, nr, object) \
    MTD_IOC(MTD_IOC_WRITE, (type), (nr), sizeof(object))
#define MTD_IO(type, nr) MTD_IOC(0u, (type), (nr), 0u)

static void fill_info(const dnl_mtd_device_t *mtd,
                      dnl_mtd_info_user_t *info) {
    info->type = (uint8_t)mtd->type;
    info->flags = mtd->flags;
    info->size = (uint32_t)mtd->size;
    info->erasesize = mtd->erasesize;
    info->writesize = mtd->writesize;
    info->oobsize = mtd->oobsize;
    info->padding = 0;
}

int dnl_mtd_ioctl(dnl_mtd_device_t *mtd, uint32_t command, void *argument) {
    if (!mtd || mtd->magic != DNL_MTD_MAGIC || !mtd->registered)
        return -19;
    if (command == MTD_IOR('M', 1, dnl_mtd_info_user_t)) {
        if (!argument || mtd->size > UINT32_MAX)
            return -14;
        fill_info(mtd, argument);
        return 0;
    }
    if (command == MTD_IOW('M', 2, dnl_mtd_erase_info_user_t)) {
        const dnl_mtd_erase_info_user_t *erase = argument;
        if (!erase)
            return -14;
        return dnl_mtd_erase(mtd, erase->start, erase->length);
    }
    if (command == MTD_IOW('M', 11, int64_t)) {
        const int64_t *address = argument;
        if (!address || *address < 0)
            return -14;
        return dnl_mtd_is_bad(mtd, (uint64_t)*address);
    }
    if (command == MTD_IOW('M', 12, int64_t)) {
        const int64_t *address = argument;
        if (!address || *address < 0)
            return -14;
        return dnl_mtd_mark_bad(mtd, (uint64_t)*address);
    }
    if (command == MTD_IO('M', 19))
        return 0;
    return -25;
}
