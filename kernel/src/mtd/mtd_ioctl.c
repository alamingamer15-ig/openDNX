#include "mtd/mtd.h"

#define MTD_IOC(dir,type,nr,size) (((dir)<<30)|((type)<<8)|(nr)|((size)<<16))
#define MTD_IOR(type,nr,obj) MTD_IOC(2u,(type),(nr),sizeof(obj))
#define MTD_IOW(type,nr,obj) MTD_IOC(1u,(type),(nr),sizeof(obj))
#define MTD_IOWR(type,nr,obj) MTD_IOC(3u,(type),(nr),sizeof(obj))
#define MTD_IO(type,nr) MTD_IOC(0u,(type),(nr),0u)

typedef struct { uint64_t start,length; } erase64_t;
typedef struct { uint32_t offset,erasesize,numblocks,regionindex; } region_info_t;
typedef struct { uint32_t corrected,failed,badblocks,bbtblocks; } ecc_stats_t;
typedef struct { uint32_t useecc,eccbytes,oobfree[8][2],eccpos[32]; } oob_info_t;
typedef struct { uint32_t offset,length; } mtd_oobfree_t;
typedef struct { uint32_t eccbytes,eccpos[64],oobavail; mtd_oobfree_t oobfree[8]; } ecc_layout_t;
typedef struct { uint32_t start,length; uintptr_t ptr; } oob_buf_t;
typedef struct { uint64_t start,len,ooblen,usr_data,usr_oob; uint8_t mode,padding[7]; } mtd_write_req_t;
typedef struct { uint32_t uncorrectable_errors,corrected_bitflips,max_bitflips; } read_ecc_stats_t;
typedef struct { uint64_t start,len,ooblen,usr_data,usr_oob; uint8_t mode,padding[7]; read_ecc_stats_t ecc_stats; } mtd_read_req_t;
typedef struct { uint64_t start; uint32_t pad,length; uint64_t usr_ptr; } oob_buf64_t;

static void fill_info(const dnl_mtd_device_t *mtd,dnl_mtd_info_user_t *info) {
    info->type=(uint8_t)mtd->type;
    info->flags=mtd->flags;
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
        const dnl_mtd_erase_info_user_t *e=argument;
        if(!e)return -14;
        return dnl_mtd_erase(mtd,e->start,e->length);
    }
    if(command==MTD_IOW('M',20,erase64_t)) {
        const erase64_t *e=argument;
        if(!e)return -14;
        return dnl_mtd_erase(mtd,e->start,e->length);
    }
    if(command==MTD_IOW('M',11,int64_t)||
       command==MTD_IOW('M',12,int64_t)) {
        const int64_t *address=argument;
        if(!address||*address<0)return -14;
        return command==MTD_IOW('M',11,int64_t)
            ? dnl_mtd_is_bad(mtd,(uint64_t)*address)
            : dnl_mtd_mark_bad(mtd,(uint64_t)*address);
    }
    if(command==MTD_IOR('M',7,int)) {
        if(!argument)return -14;
        *(int*)argument=1;
        return 0;
    }
    if(command==MTD_IOWR('M',8,region_info_t)) {
        region_info_t *region=argument;
        if(!region)return -14;
        if(region->regionindex!=0)return -22;
        region->offset=0;
        region->erasesize=mtd->erasesize;
        region->numblocks=mtd->erasesize?(uint32_t)(mtd->size/mtd->erasesize):0;
        return 0;
    }
    if(command==MTD_IOWR('M',24,mtd_write_req_t)) {
        const mtd_write_req_t *r=argument;
        if(!r||r->mode>2u||(!r->usr_data&&!r->usr_oob)||
           r->len>4096u||r->ooblen>4096u||
           (r->len&&!r->usr_data)||(r->ooblen&&!r->usr_oob))return -22;
        if(r->mode==1u)return -95;
        size_t done=0;
        if(r->len){int rc=dnl_mtd_write(mtd,r->start,(size_t)r->len,&done,(const void*)(uintptr_t)r->usr_data);if(rc)return rc;if(done!=r->len)return -5;}
        if(r->ooblen){
            if(!mtd->writesize||!mtd->oobsize)return -95;
            uint64_t page=r->start-(r->start%mtd->writesize);
            size_t left=(size_t)r->ooblen,offset=0;
            while(left){size_t chunk=left<mtd->oobsize?left:mtd->oobsize;size_t wrote=0;
                int rc=dnl_mtd_write_oob(mtd,page,0,chunk,&wrote,(const uint8_t*)(uintptr_t)r->usr_oob+offset);
                if(rc)return rc;
                if(wrote!=chunk)return -5;
                left-=chunk;offset+=chunk;page+=mtd->writesize;}
        }
        return 0;
    }
    if(command==MTD_IOWR('M',26,mtd_read_req_t)) {
        mtd_read_req_t *r=argument;
        if(!r||r->mode>2u||(!r->usr_data&&!r->usr_oob)||
           r->len>4096u||r->ooblen>4096u||
           (r->len&&!r->usr_data)||(r->ooblen&&!r->usr_oob))return -22;
        if(r->mode==1u)return -95;
        size_t done=0;
        if(r->len){int rc=dnl_mtd_read(mtd,r->start,(size_t)r->len,&done,(void*)(uintptr_t)r->usr_data);if(rc)return rc;if(done!=r->len)return -5;}
        if(r->ooblen){
            if(!mtd->writesize||!mtd->oobsize)return -95;
            uint64_t page=r->start-(r->start%mtd->writesize);
            size_t left=(size_t)r->ooblen,offset=0;
            while(left){size_t chunk=left<mtd->oobsize?left:mtd->oobsize;size_t got=0;
                int rc=dnl_mtd_read_oob(mtd,page,0,chunk,&got,(uint8_t*)(uintptr_t)r->usr_oob+offset);
                if(rc)return rc;
                if(got!=chunk)return -5;
                left-=chunk;offset+=chunk;page+=mtd->writesize;}
        }
        r->ecc_stats.uncorrectable_errors=mtd->ecc_failed;
        r->ecc_stats.corrected_bitflips=mtd->ecc_corrected;
        r->ecc_stats.max_bitflips=0;
        return 0;
    }
    if(command==MTD_IOWR('M',3,oob_buf_t)||command==MTD_IOWR('M',4,oob_buf_t)) {
        oob_buf_t *oob=argument;
        if(!oob||!oob->ptr||!oob->length||oob->length>4096u)return -22;
        if(!mtd->writesize||!mtd->oobsize)return -95;
        uint64_t page=(uint64_t)oob->start-(oob->start%mtd->writesize);
        uint32_t offset=oob->start%mtd->writesize;
        size_t done=0;
        int rc=command==MTD_IOWR('M',4,oob_buf_t)
            ?dnl_mtd_read_oob(mtd,page,offset,oob->length,&done,(void*)oob->ptr)
            :dnl_mtd_write_oob(mtd,page,offset,oob->length,&done,(const void*)oob->ptr);
        oob->length=(uint32_t)done;
        return rc;
    }
    if(command==MTD_IOWR('M',21,oob_buf64_t)||command==MTD_IOWR('M',22,oob_buf64_t)) {
        oob_buf64_t *oob=argument;
        if(!oob||!oob->usr_ptr||!oob->length||oob->length>4096u)return -22;
        if(!mtd->writesize||!mtd->oobsize)return -95;
        uint64_t page=oob->start-(oob->start%mtd->writesize);
        uint32_t offset=(uint32_t)(oob->start%mtd->writesize);
        size_t done=0;
        int rc=command==MTD_IOWR('M',22,oob_buf64_t)
            ?dnl_mtd_read_oob(mtd,page,offset,oob->length,&done,(void*)(uintptr_t)oob->usr_ptr)
            :dnl_mtd_write_oob(mtd,page,offset,oob->length,&done,(const void*)(uintptr_t)oob->usr_ptr);
        oob->length=(uint32_t)done;
        return rc;
    }
    if(command==MTD_IOR('M',18,ecc_stats_t)) {
        if(!argument)return -14;
        *(ecc_stats_t*)argument=(ecc_stats_t){
            .corrected=mtd->ecc_corrected,.failed=mtd->ecc_failed,
            .badblocks=mtd->ecc_badblocks,.bbtblocks=mtd->ecc_bbtblocks
        };
        return 0;
    }
    if(command==MTD_IOR('M',10,oob_info_t)) {
        if(!argument)return -14;
        oob_info_t *layout=argument;*layout=(oob_info_t){0};
        if(mtd->oobsize){layout->useecc=0;layout->oobfree[0][0]=0;layout->oobfree[0][1]=mtd->oobsize;}
        return 0;
    }
    if(command==MTD_IOR('M',17,ecc_layout_t)) {
        if(!argument)return -14;
        ecc_layout_t *layout=argument;*layout=(ecc_layout_t){0};
        if(mtd->oobsize){layout->oobavail=mtd->oobsize;layout->oobfree[0].offset=0;layout->oobfree[0].length=mtd->oobsize;}
        return 0;
    }
    if(command==MTD_IOR('M',23,dnl_mtd_erase_info_user_t)) {
        const dnl_mtd_erase_info_user_t *range=argument;
        if(!range)return -14;
        if(range->start>mtd->size||range->length>mtd->size-range->start)
            return -22;
        return 0; /* No lock operation is implemented by this device. */
    }
    if(command==MTD_IO('M',19)) {
        /* This interface has per-open descriptor state. Only normal mode is
         * valid for this first implementation; VFS owns that state. */
        return (uintptr_t)argument==0u?0:-22;
    }
    if(command==MTD_IOW('M',5,dnl_mtd_erase_info_user_t)||
       command==MTD_IOW('M',6,dnl_mtd_erase_info_user_t))
        return -95;

    if(command==MTD_IOW('M',25,uint8_t[12])||
       command==MTD_IOR('M',13,int)||
       command==MTD_IOW('M',14,int)||
       command==MTD_IOW('M',15,uint8_t[12])||
       command==MTD_IOR('M',16,uint8_t[12]))
        return -95; /* OTP is not present on generic NOR/NAND devices. */
    return -25;
}
