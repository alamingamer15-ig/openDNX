#include "mtd/mtd.h"

#define MTD_IOC_NRBITS 8u
#define MTD_IOC_TYPEBITS 8u
#define MTD_IOC_SIZEBITS 14u
#define MTD_IOC_DIRBITS 2u
#define MTD_IOC_NRSHIFT 0u
#define MTD_IOC_TYPESHIFT 8u
#define MTD_IOC_SIZESHIFT 16u
#define MTD_IOC_DIRSHIFT 30u
#define MTD_IOC_WRITE 1u
#define MTD_IOC_READ 2u
#define MTD_IOC(dir,type,nr,size) (((dir)<<MTD_IOC_DIRSHIFT)|((type)<<MTD_IOC_TYPESHIFT)|((nr)<<MTD_IOC_NRSHIFT)|((size)<<MTD_IOC_SIZESHIFT))
#define MTD_IOR(type,nr,obj) MTD_IOC(MTD_IOC_READ,(type),(nr),sizeof(obj))
#define MTD_IOW(type,nr,obj) MTD_IOC(MTD_IOC_WRITE,(type),(nr),sizeof(obj))
#define MTD_IO(type,nr) MTD_IOC(0u,(type),(nr),0u)

typedef struct { uint64_t start, length; } dnl_mtd_erase_info_user64_t;

static void fill_info(const dnl_mtd_device_t *mtd,dnl_mtd_info_user_t *info) {
    info->type=(uint8_t)mtd->type;
    info->flags=mtd->flags & DNL_MTD_WRITEABLE;
    info->size=(uint32_t)mtd->size;
    info->erasesize=mtd->erasesize;
    info->writesize=mtd->writesize;
    info->oobsize=mtd->oobsize;
    info->padding=0;
}

int dnl_mtd_ioctl(dnl_mtd_device_t *mtd,uint32_t command,void *argument) {
    if(!mtd||mtd->magic!=DNL_MTD_MAGIC||!mtd->registered)return -19;
    if(command==MTD_IOR('M',1,dnl_mtd_info_user_t)) {
        if(!argument)return -14;
        if(mtd->size>UINT32_MAX)return -75;
        fill_info(mtd,(dnl_mtd_info_user_t*)argument);
        return 0;
    }
    if(command==MTD_IOW('M',2,dnl_mtd_erase_info_user_t)) {
        const dnl_mtd_erase_info_user_t *e=(const dnl_mtd_erase_info_user_t*)argument;
        if(!e)return -14;
        return dnl_mtd_erase(mtd,e->start,e->length);
    }
    if(command==MTD_IOW('M',20,dnl_mtd_erase_info_user64_t)) {
        const dnl_mtd_erase_info_user64_t *e=(const dnl_mtd_erase_info_user64_t*)argument;
        if(!e)return -14;
        return dnl_mtd_erase(mtd,e->start,e->length);
    }
    if(command==MTD_IOW('M',11,int64_t)) {
        const int64_t *address=(const int64_t*)argument;
        if(!address||*address<0)return -14;
        return dnl_mtd_is_bad(mtd,(uint64_t)*address);
    }
    if(command==MTD_IOW('M',12,int64_t)) {
        const int64_t *address=(const int64_t*)argument;
        if(!address||*address<0)return -14;
        return dnl_mtd_mark_bad(mtd,(uint64_t)*address);
    }
    /* The legacy per-file mode ioctl takes its mode as the scalar third
     * syscall argument, not a pointer. Until per-open RAW/OTP state is
     * implemented, accept only the normal ECC-enabled mode. */
    if(command==MTD_IO('M',19))
        return (uintptr_t)argument==0u?0:-22;
    return -25;
}
