#include "mtd/mtd.h"
#include "fs/vfs.h"

static char proc_buffer[1024];

static size_t append_text(char *out,size_t cap,size_t used,const char *s) {
    while (*s && used < cap) out[used++] = *s++;
    return used;
}
static size_t append_dec(char *out,size_t cap,size_t used,uint32_t value) {
    char digits[10];size_t n=0;
    do { digits[n++]=(char)('0'+value%10u);value/=10u; } while(value&&n<sizeof(digits));
    while(n&&used<cap)out[used++]=digits[--n];
    return used;
}
static size_t append_hex32(char *out,size_t cap,size_t used,uint32_t value) {
    static const char digits[] = "0123456789abcdef";
    for (int shift=28; shift>=0 && used<cap; shift-=4)
        out[used++] = digits[(value >> shift) & 15u];
    return used;
}
int dnl_mtd_procfs_sync(void) {
    size_t used=0;
    used=append_text(proc_buffer,sizeof(proc_buffer),used,
        "dev:    size   erasesize  name\n");
    for(uint32_t i=0;i<DNL_MTD_MAX_DEVICES;i++) {
        char name[DNL_MTD_NAME_MAX+1u];
        dnl_mtd_info_user_t info;
        int found=dnl_mtd_snapshot(i,name,sizeof(name),&info);
        if(found<0)return found;
        if(!found)continue;
        used=append_text(proc_buffer,sizeof(proc_buffer),used,"mtd");
        used=append_dec(proc_buffer,sizeof(proc_buffer),used,i);
        used=append_text(proc_buffer,sizeof(proc_buffer),used,": ");
        used=append_hex32(proc_buffer,sizeof(proc_buffer),used,info.size);
        used=append_text(proc_buffer,sizeof(proc_buffer),used," ");
        used=append_hex32(proc_buffer,sizeof(proc_buffer),used,info.erasesize);
        used=append_text(proc_buffer,sizeof(proc_buffer),used," ");
        used=append_text(proc_buffer,sizeof(proc_buffer),used," \"");
        used=append_text(proc_buffer,sizeof(proc_buffer),used,name);
        used=append_text(proc_buffer,sizeof(proc_buffer),used,"\"\n");
        if(used>=sizeof(proc_buffer))return -28;
    }
    int64_t fd=dnl_vfs_open(1u,"/proc/mtd",
        DNL_VFS_O_CREAT|DNL_VFS_O_TRUNC|DNL_VFS_O_WRONLY,0444u);
    if(fd<3)return (int)fd;
    int64_t written=dnl_vfs_write(1u,(int)fd,proc_buffer,used);
    int closed=dnl_vfs_close(1u,(int)fd);
    return written==(int64_t)used&&closed==0?0:-5;
}
