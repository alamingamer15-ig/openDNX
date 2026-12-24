#ifndef DNL_MTD_MTD_H
#define DNL_MTD_MTD_H

#include <stddef.h>
#include <stdint.h>
#include "device/device.h"

#define DNL_MTD_NAME_MAX 31u
#define DNL_MTD_MAX_DEVICES 16u
#define DNL_MTD_MAX_PARTITIONS 16u
#define DNL_MTD_MAGIC 0x4d54444eu

#define DNL_MTD_TYPE_RAM       1u
#define DNL_MTD_TYPE_ROM       2u
#define DNL_MTD_TYPE_NOR       3u
#define DNL_MTD_TYPE_NAND      4u
#define DNL_MTD_TYPE_DATAFLASH 6u
#define DNL_MTD_TYPE_UBIVOLUME 7u
#define DNL_MTD_TYPE_MLC_NAND 8u

#define DNL_MTD_WRITEABLE       0x00000400u
#define DNL_MTD_BIT_WRITEABLE   0x00000800u
#define DNL_MTD_NO_ERASE        0x00001000u

typedef struct dnl_mtd_device dnl_mtd_device_t;

typedef struct {
    uint8_t type;
    uint32_t flags;
    uint32_t size;
    uint32_t erasesize;
    uint32_t writesize;
    uint32_t oobsize;
    uint64_t padding;
} dnl_mtd_info_user_t;

typedef struct {
    uint32_t start;
    uint32_t length;
} dnl_mtd_erase_info_user_t;

typedef struct {
    int (*read)(dnl_mtd_device_t *mtd, uint64_t from, size_t length,
                size_t *retlen, void *buffer);
    int (*write)(dnl_mtd_device_t *mtd, uint64_t to, size_t length,
                 size_t *retlen, const void *buffer);
    int (*erase)(dnl_mtd_device_t *mtd, uint64_t address, uint64_t length);
    int (*is_bad)(dnl_mtd_device_t *mtd, uint64_t address);
    int (*mark_bad)(dnl_mtd_device_t *mtd, uint64_t address);
    int (*sync)(dnl_mtd_device_t *mtd);
    int (*read_oob)(dnl_mtd_device_t *mtd,uint64_t from,uint32_t offset,
                    size_t length,size_t *retlen,void *buffer);
    int (*write_oob)(dnl_mtd_device_t *mtd,uint64_t to,uint32_t offset,
                     size_t length,size_t *retlen,const void *buffer);
} dnl_mtd_ops_t;

struct dnl_mtd_device {
    dnl_device_t device;
    uint32_t magic;
    const dnl_mtd_ops_t *ops;
    void *priv;
    uint64_t size;
    uint32_t erasesize;
    uint32_t writesize;
    uint32_t oobsize;
    uint32_t type;
    uint32_t flags;
    uint32_t registered;
    uint32_t ecc_corrected, ecc_failed, ecc_badblocks, ecc_bbtblocks;
    uint32_t child_count;
};

int dnl_mtd_init(dnl_mtd_device_t *mtd, const char *name,
                 const dnl_mtd_ops_t *ops, void *priv,
                 uint64_t size, uint32_t erasesize,
                 uint32_t writesize, uint32_t oobsize,
                 uint32_t type, uint32_t flags);
int dnl_mtd_register(dnl_mtd_device_t *mtd);
int dnl_mtd_unregister(dnl_mtd_device_t *mtd);
int dnl_mtd_add_partition(dnl_mtd_device_t *parent,const char *name,
                          uint64_t offset,uint64_t size);
int dnl_mtd_del_partition(const char *name);
dnl_mtd_device_t *dnl_mtd_find(const char *name);
void dnl_mtd_put(dnl_mtd_device_t *mtd);
int dnl_mtd_read(dnl_mtd_device_t *mtd, uint64_t from, size_t length,
                size_t *retlen, void *buffer);
int dnl_mtd_write(dnl_mtd_device_t *mtd, uint64_t to, size_t length,
                 size_t *retlen, const void *buffer);
int dnl_mtd_erase(dnl_mtd_device_t *mtd, uint64_t address, uint64_t length);
int dnl_mtd_is_bad(dnl_mtd_device_t *mtd, uint64_t address);
int dnl_mtd_mark_bad(dnl_mtd_device_t *mtd, uint64_t address);
int dnl_mtd_sync(dnl_mtd_device_t *mtd);
int dnl_mtd_read_oob(dnl_mtd_device_t *mtd,uint64_t from,uint32_t offset,
                     size_t length,size_t *retlen,void *buffer);
int dnl_mtd_write_oob(dnl_mtd_device_t *mtd,uint64_t to,uint32_t offset,
                      size_t length,size_t *retlen,const void *buffer);

/* CI and development-only NOR flash emulator, exposed as /dev/ramflash0. */
int dnl_mtd_ram_test_init(void);
int dnl_mtd_ram_nand_init(void);
int dnl_mtd_procfs_sync(void);
int dnl_mtd_snapshot(uint32_t index, char *name, size_t name_capacity,
                    dnl_mtd_info_user_t *info);

/* Dispatches the Linux MTD userspace ioctl subset for an opened MTD device.
 * The argument must already have been copied into kernel memory. */
int dnl_mtd_ioctl(dnl_mtd_device_t *mtd, uint32_t command, void *argument);

#endif
