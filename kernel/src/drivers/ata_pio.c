#include "drivers/ata_pio.h"
#include "sync/spinlock.h"

#define ATA_DATA 0x1f0u
#define ATA_ERROR 0x1f1u
#define ATA_COUNT 0x1f2u
#define ATA_LBA0 0x1f3u
#define ATA_LBA1 0x1f4u
#define ATA_LBA2 0x1f5u
#define ATA_DRIVE 0x1f6u
#define ATA_STATUS 0x1f7u
#define ATA_COMMAND 0x1f7u
#define ATA_ALT_STATUS 0x3f6u
#define ATA_CMD_IDENTIFY 0xecu
#define ATA_CMD_READ 0x20u
#define ATA_CMD_WRITE 0x30u
#define ATA_CMD_FLUSH 0xe7u
#define ATA_STATUS_ERR 0x01u
#define ATA_STATUS_DRQ 0x08u
#define ATA_STATUS_DF 0x20u
#define ATA_STATUS_BSY 0x80u
#define ATA_TIMEOUT 1000000u

static dnl_block_device_t primary;
static uint32_t ready;
static uint32_t sectors;
static dnl_spinlock_t ata_lock = DNL_SPINLOCK_INITIALIZER;

static inline void outb(uint16_t p,uint8_t v){__asm__ volatile("outb %0,%1"::"a"(v),"Nd"(p));}
static inline uint8_t inb(uint16_t p){uint8_t v;__asm__ volatile("inb %1,%0":"=a"(v):"Nd"(p));return v;}
static inline void insw(uint16_t p,void *b,uint32_t n){__asm__ volatile("cld; rep insw":"+D"(b),"+c"(n):"d"(p):"memory");}
static inline void outsw(uint16_t p,const void *b,uint32_t n){__asm__ volatile("cld; rep outsw":"+S"(b),"+c"(n):"d"(p));}
static void delay400(void){for(unsigned i=0;i<4;i++)(void)inb(ATA_ALT_STATUS);}
static int wait_status(uint8_t set,uint8_t clear){
 for(uint32_t i=0;i<ATA_TIMEOUT;i++){uint8_t s=inb(ATA_STATUS);if(s==0xffu)return -1;if(s&ATA_STATUS_ERR||s&ATA_STATUS_DF)return -1;if((s&set)==set&&(s&clear)==0)return 0;}
 return -1;
}
static int ata_transfer(uint64_t lba,uint32_t count,void *buffer,int write){
 if(!ready||!buffer||!count||count>255u||lba>=sectors||(uint64_t)count>sectors-lba||lba+count>0x10000000ull)return -1;
 uint64_t flags=dnl_spin_lock_irqsave(&ata_lock);
 const uint8_t *src=(const uint8_t*)buffer;uint8_t *dst=(uint8_t*)buffer;int result=0;
 for(uint32_t n=0;n<count;n++){
  uint32_t at=(uint32_t)(lba+n);
  if(wait_status(0,ATA_STATUS_BSY)!=0){result=-1;break;}
  outb(ATA_DRIVE,(uint8_t)(0xe0u|((at>>24)&0x0fu)));delay400();
  outb(ATA_COUNT,1);outb(ATA_LBA0,(uint8_t)at);outb(ATA_LBA1,(uint8_t)(at>>8));outb(ATA_LBA2,(uint8_t)(at>>16));
  outb(ATA_COMMAND,write?ATA_CMD_WRITE:ATA_CMD_READ);
  if(wait_status(ATA_STATUS_DRQ,ATA_STATUS_BSY)!=0){result=-1;break;}
  if(write)outsw(ATA_DATA,src+n*512u,256u);else insw(ATA_DATA,dst+n*512u,256u);
  if(write){delay400();if(wait_status(0,ATA_STATUS_BSY)!=0){result=-1;break;}}
 }
 if(result==0&&write){outb(ATA_COMMAND,ATA_CMD_FLUSH);if(wait_status(0,ATA_STATUS_BSY)!=0)result=-1;}
 dnl_spin_unlock_irqrestore(&ata_lock,flags);return result;
}
static int ata_read(void *ctx,uint64_t lba,uint32_t count,void *buf){(void)ctx;return ata_transfer(lba,count,buf,0);}
static int ata_write(void *ctx,uint64_t lba,uint32_t count,const void *buf){(void)ctx;return ata_transfer(lba,count,(void*)buf,1);}
static int ata_flush(void *ctx){(void)ctx;if(!ready)return -1;uint64_t f=dnl_spin_lock_irqsave(&ata_lock);outb(ATA_DRIVE,0xe0);outb(ATA_COMMAND,ATA_CMD_FLUSH);int r=wait_status(0,ATA_STATUS_BSY);dnl_spin_unlock_irqrestore(&ata_lock,f);return r;}
static const dnl_block_ops_t ops={ata_read,ata_write,ata_flush};

int dnl_ata_primary_init(void){
 ready=0;outb(ATA_DRIVE,0xa0);delay400();outb(ATA_COUNT,0);outb(ATA_LBA0,0);outb(ATA_LBA1,0);outb(ATA_LBA2,0);outb(ATA_COMMAND,ATA_CMD_IDENTIFY);delay400();
 uint8_t status=inb(ATA_STATUS);if(status==0||status==0xffu)return -1;
 if(wait_status(ATA_STATUS_DRQ,ATA_STATUS_BSY)!=0)return -1;
 uint16_t identify[256];insw(ATA_DATA,identify,256);
 if(identify[49]&(1u<<9)){}else return -1;
 uint32_t capacity=(uint32_t)identify[60]|((uint32_t)identify[61]<<16);
 if(!capacity)return -1;
 sectors=capacity;ready=1;
 if(dnl_block_device_init(&primary,&ops,0,sectors,512u,0)!=0){ready=0;return -1;}
 return 0;
}
dnl_block_device_t *dnl_ata_primary_device(void){return ready?&primary:0;}
