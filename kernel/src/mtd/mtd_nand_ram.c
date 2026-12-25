#include "mtd/mtd.h"

#define NAND_SIZE (256u * 1024u)
#define NAND_PAGE_SIZE 512u
#define NAND_OOB_SIZE 16u
#define NAND_ERASE_SIZE 16384u
#define NAND_PAGES (NAND_SIZE / NAND_PAGE_SIZE)
#define NAND_BLOCKS (NAND_SIZE / NAND_ERASE_SIZE)

static uint8_t nand_data[NAND_SIZE];
static uint8_t nand_oob[NAND_PAGES * NAND_OOB_SIZE];
static uint8_t nand_bad[NAND_BLOCKS];
static dnl_mtd_device_t nand_device;
static uint32_t nand_ready;
static volatile uint32_t nand_lock;

static void lock_nand(void){while(__atomic_test_and_set(&nand_lock,__ATOMIC_ACQUIRE))__asm__ volatile("pause");}
static void unlock_nand(void){__atomic_clear(&nand_lock,__ATOMIC_RELEASE);}
static int nand_range(uint64_t a,uint64_t n){return a<=NAND_SIZE&&n<=NAND_SIZE-a;}
static int nand_read(dnl_mtd_device_t *m,uint64_t from,size_t len,size_t *done,void *buf){
    (void)m;if(!done||(!buf&&len)||!nand_range(from,len))return -22;
    lock_nand();for(size_t i=0;i<len;i++)((uint8_t*)buf)[i]=nand_data[from+i];
    *done=len;unlock_nand();return 0;
}
static int nand_write(dnl_mtd_device_t *m,uint64_t to,size_t len,size_t *done,const void *buf){
    (void)m;if(!done)return -22;*done=0;if((!buf&&len)||!nand_range(to,len))return -22;
    if(to%NAND_PAGE_SIZE||len%NAND_PAGE_SIZE)return -22;
    lock_nand();
    for(size_t i=0;i<len;i++){
        uint64_t a=to+i;uint32_t block=(uint32_t)(a/NAND_ERASE_SIZE);
        uint8_t v=((const uint8_t*)buf)[i];
        if(nand_bad[block]||(nand_data[a]&v)!=v){*done=i;unlock_nand();return -5;}
    }
    for(size_t i=0;i<len;i++)nand_data[to+i]&=((const uint8_t*)buf)[i];
    *done=len;unlock_nand();return 0;
}
static int nand_erase(dnl_mtd_device_t *m,uint64_t a,uint64_t len){
    (void)m;if(!nand_range(a,len)||a%NAND_ERASE_SIZE||len%NAND_ERASE_SIZE)return -22;
    lock_nand();
    for(uint64_t b=a/NAND_ERASE_SIZE;b<(a+len)/NAND_ERASE_SIZE;b++)if(nand_bad[b]){unlock_nand();return -5;}
    for(uint64_t i=a;i<a+len;i++)nand_data[i]=0xffu;
    uint64_t first=(a/NAND_PAGE_SIZE)*NAND_OOB_SIZE;
    uint64_t count=(len/NAND_PAGE_SIZE)*NAND_OOB_SIZE;
    for(uint64_t i=first;i<first+count;i++)nand_oob[i]=0xffu;
    unlock_nand();return 0;
}
static int nand_is_bad(dnl_mtd_device_t *m,uint64_t a){
    (void)m;if(a>=NAND_SIZE)return -22;lock_nand();int bad=nand_bad[a/NAND_ERASE_SIZE]?1:0;unlock_nand();return bad;
}
static int nand_mark_bad(dnl_mtd_device_t *m,uint64_t a){
    (void)m;if(a>=NAND_SIZE)return -22;lock_nand();
    uint32_t b=(uint32_t)(a/NAND_ERASE_SIZE);
    if(!nand_bad[b]){nand_bad[b]=1u;nand_device.ecc_badblocks++;}
    unlock_nand();return 0;
}
static int nand_read_oob(dnl_mtd_device_t *m,uint64_t from,uint32_t offset,size_t len,size_t *done,void *buf){
    (void)m;if(!done||(!buf&&len)||from>=NAND_SIZE||from%NAND_PAGE_SIZE||
       offset>NAND_OOB_SIZE||len>NAND_OOB_SIZE-offset)return -22;
    uint64_t base=(from/NAND_PAGE_SIZE)*NAND_OOB_SIZE+offset;
    lock_nand();for(size_t i=0;i<len;i++)((uint8_t*)buf)[i]=nand_oob[base+i];
    *done=len;unlock_nand();return 0;
}
static int nand_write_oob(dnl_mtd_device_t *m,uint64_t to,uint32_t offset,size_t len,size_t *done,const void *buf){
    (void)m;if(!done)return -22;*done=0;if((!buf&&len)||to>=NAND_SIZE||to%NAND_PAGE_SIZE||
       offset>NAND_OOB_SIZE||len>NAND_OOB_SIZE-offset)return -22;
    uint32_t block=(uint32_t)(to/NAND_ERASE_SIZE);uint64_t base=(to/NAND_PAGE_SIZE)*NAND_OOB_SIZE+offset;
    lock_nand();
    for(size_t i=0;i<len;i++){uint8_t v=((const uint8_t*)buf)[i];if(nand_bad[block]||(nand_oob[base+i]&v)!=v){*done=i;unlock_nand();return -5;}}
    for(size_t i=0;i<len;i++)nand_oob[base+i]&=((const uint8_t*)buf)[i];
    *done=len;unlock_nand();return 0;
}
static int nand_sync(dnl_mtd_device_t *m){(void)m;__atomic_thread_fence(__ATOMIC_SEQ_CST);return 0;}
static const dnl_mtd_ops_t nand_ops={
    .read=nand_read,.write=nand_write,.erase=nand_erase,
    .is_bad=nand_is_bad,.mark_bad=nand_mark_bad,.sync=nand_sync,
    .read_oob=nand_read_oob,.write_oob=nand_write_oob
};
int dnl_mtd_ram_nand_init(void){
    if(nand_ready)return 0;
    for(size_t i=0;i<NAND_SIZE;i++)nand_data[i]=0xffu;
    for(size_t i=0;i<NAND_PAGES*NAND_OOB_SIZE;i++)nand_oob[i]=0xffu;
    for(size_t i=0;i<NAND_BLOCKS;i++)nand_bad[i]=0;
    if(dnl_mtd_init(&nand_device,"ramnand0",&nand_ops,0,NAND_SIZE,
       NAND_ERASE_SIZE,NAND_PAGE_SIZE,NAND_OOB_SIZE,DNL_MTD_TYPE_NAND,
       DNL_MTD_WRITEABLE)!=0)return -1;
    if(dnl_mtd_register(&nand_device)!=0)return -1;
    nand_ready=1u;return 0;
}
