#include "mtd/mtd.h"

static dnl_mtd_device_t *mtd_devices[DNL_MTD_MAX_DEVICES];
static volatile uint32_t mtd_lock;
typedef struct { dnl_mtd_device_t mtd; dnl_mtd_device_t *parent; uint64_t offset; uint32_t used; } mtd_partition_t;
static mtd_partition_t mtd_partitions[DNL_MTD_MAX_PARTITIONS];
typedef struct { dnl_device_t device; dnl_mtd_device_t *target; uint32_t readonly; } mtd_alias_t;
static mtd_alias_t mtd_aliases[DNL_MTD_MAX_DEVICES][2];

static void lock_mtd(void) {
    while (__atomic_test_and_set(&mtd_lock, __ATOMIC_ACQUIRE))
        __asm__ volatile("pause");
}
static void unlock_mtd(void) {
    __atomic_clear(&mtd_lock, __ATOMIC_RELEASE);
}
static int range_valid(const dnl_mtd_device_t *mtd, uint64_t address,
                       uint64_t length) {
    return mtd && address <= mtd->size &&
           length <= mtd->size - address;
}
static int mtd_dev_open(dnl_device_t *device, uint32_t flags) {
    if (!device || !device->driver_data) return -19;
    dnl_mtd_device_t *mtd = (dnl_mtd_device_t *)device->driver_data;
    if ((flags & 3u) != 0u &&
        !(mtd->flags & DNL_MTD_WRITEABLE)) return -13;
    return 0;
}
static int mtd_dev_close(dnl_device_t *device) {
    return device && device->driver_data ? 0 : -1;
}
static int64_t mtd_dev_read(dnl_device_t *device, uint64_t offset,
                            void *buffer, uint64_t length) {
    dnl_mtd_device_t *mtd = device ? device->driver_data : 0;
    size_t done = 0;
    int rc;
    if (!mtd || mtd->magic != DNL_MTD_MAGIC) return -19;
    if (length > (uint64_t)(size_t)-1)
        return -22;
    if (offset >= mtd->size) return 0;
    if (length > mtd->size - offset) length = mtd->size - offset;
    rc = dnl_mtd_read(mtd, offset, (size_t)length, &done, buffer);
    return rc ? rc : (int64_t)done;
}
static int64_t mtd_dev_write(dnl_device_t *device, uint64_t offset,
                             const void *buffer, uint64_t length) {
    dnl_mtd_device_t *mtd = device ? device->driver_data : 0;
    size_t done = 0;
    int rc;
    if (!mtd || mtd->magic != DNL_MTD_MAGIC) return -19;
    if (!(mtd->flags & DNL_MTD_WRITEABLE)) return -30;
    if (length > (uint64_t)(size_t)-1)
        return -22;
    if (offset >= mtd->size) return -28;
    if (length > mtd->size - offset) length = mtd->size - offset;
    rc = dnl_mtd_write(mtd, offset, (size_t)length, &done, buffer);
    return rc ? rc : (int64_t)done;
}
static uint64_t mtd_dev_size(dnl_device_t *device) {
    dnl_mtd_device_t *mtd = device ? device->driver_data : 0;
    return mtd && mtd->magic == DNL_MTD_MAGIC ? mtd->size : 0;
}
static int mtd_dev_control(dnl_device_t *device, uint32_t command,
                           void *argument) {
    return dnl_mtd_ioctl(device ? device->driver_data : 0, command, argument);
}
static void mtd_alias_destroy(dnl_kernel_object_t *object) {
    mtd_alias_t *alias=(mtd_alias_t*)object;
    dnl_mtd_device_t *target=alias->target;
    alias->target=0;
    alias->device.state=DNL_DEVICE_DEAD;
    if(target)dnl_object_put(&target->device.object);
}
static int alias_open(dnl_device_t *device,uint32_t flags) {
    mtd_alias_t *a=device?(mtd_alias_t*)device->driver_data:0;
    if(!a||!a->target||a->target->magic!=DNL_MTD_MAGIC)return -19;
    if((flags&3u)!=0u&&(a->readonly||!(a->target->flags&DNL_MTD_WRITEABLE)))return -13;
    return 0;
}
static int alias_close(dnl_device_t *device){mtd_alias_t*a=device?(mtd_alias_t*)device->driver_data:0;return a&&a->target?0:-19;}
static int64_t alias_read(dnl_device_t *device,uint64_t off,void *buf,uint64_t len){
    mtd_alias_t*a=device?(mtd_alias_t*)device->driver_data:0;
    return a&&a->target?mtd_dev_read(&a->target->device,off,buf,len):-19;
}
static int64_t alias_write(dnl_device_t *device,uint64_t off,const void *buf,uint64_t len){
    mtd_alias_t*a=device?(mtd_alias_t*)device->driver_data:0;
    if(!a||!a->target)return -19;
    if(a->readonly)return -30;
    return mtd_dev_write(&a->target->device,off,buf,len);
}
static int alias_control(dnl_device_t *device,uint32_t cmd,void *arg){
    mtd_alias_t*a=device?(mtd_alias_t*)device->driver_data:0;
    if(!a||!a->target)return -19;
    if(a->readonly&&((cmd>>8)&0xffu)=='M'){
        uint32_t nr=cmd&0xffu;
        if(nr==2u||nr==3u||nr==5u||nr==6u||nr==12u||nr==20u||
           nr==21u||nr==24u||nr==25u)return -30;
    }
    return dnl_mtd_ioctl(a->target,cmd,arg);
}
static uint64_t alias_size(dnl_device_t *device){
    mtd_alias_t*a=device?(mtd_alias_t*)device->driver_data:0;
    return a&&a->target?a->target->size:0;
}
static const dnl_device_ops_t mtd_alias_ops={
    .open=alias_open,.close=alias_close,.read=alias_read,.write=alias_write,
    .control=alias_control,.get_size=alias_size
};
static const dnl_device_ops_t mtd_device_ops = {
    .open = mtd_dev_open,
    .close = mtd_dev_close,
    .read = mtd_dev_read,
    .write = mtd_dev_write,
    .control = mtd_dev_control,
    .get_size = mtd_dev_size
};

int dnl_mtd_init(dnl_mtd_device_t *mtd, const char *name,
                 const dnl_mtd_ops_t *ops, void *priv,
                 uint64_t size, uint32_t erasesize,
                 uint32_t writesize, uint32_t oobsize,
                 uint32_t type, uint32_t flags) {
    if (!mtd || !name || !ops || !ops->read || !size ||
        (flags & ~(DNL_MTD_WRITEABLE | DNL_MTD_BIT_WRITEABLE |
                   DNL_MTD_NO_ERASE)))
        return -22;
    if (!(flags & DNL_MTD_NO_ERASE) && (!erasesize || size % erasesize))
        return -22;
    if (!writesize || size % writesize)
        return -22;
    if ((flags & DNL_MTD_WRITEABLE) && !ops->write)
        return -22;
    if (!(flags & DNL_MTD_NO_ERASE) && (flags & DNL_MTD_WRITEABLE) &&
        !ops->erase)
        return -22;
    if (type != DNL_MTD_TYPE_RAM && type != DNL_MTD_TYPE_ROM &&
        type != DNL_MTD_TYPE_NOR && type != DNL_MTD_TYPE_NAND &&
        type != DNL_MTD_TYPE_DATAFLASH && type != DNL_MTD_TYPE_UBIVOLUME &&
        type != DNL_MTD_TYPE_MLC_NAND)
        return -22;
    if (dnl_device_init(&mtd->device, name, DNL_DEVICE_CLASS_CHARACTER,
                        &mtd_device_ops, mtd) != 0)
        return -22;
    mtd->magic = DNL_MTD_MAGIC;
    mtd->ops = ops;
    mtd->priv = priv;
    mtd->size = size;
    mtd->erasesize = erasesize;
    mtd->writesize = writesize;
    mtd->oobsize = oobsize;
    mtd->type = type;
    mtd->flags = flags;
    mtd->registered = 0;
    return 0;
}

int dnl_mtd_register(dnl_mtd_device_t *mtd) {
    if (!mtd || mtd->magic != DNL_MTD_MAGIC || mtd->registered)
        return -22;
    lock_mtd();
    uint32_t slot = DNL_MTD_MAX_DEVICES;
    for (uint32_t i = 0; i < DNL_MTD_MAX_DEVICES; ++i) {
        if (mtd_devices[i] == mtd) {
            unlock_mtd();
            return -17;
        }
        if (!mtd_devices[i] && slot == DNL_MTD_MAX_DEVICES)
            slot = i;
    }
    if (slot == DNL_MTD_MAX_DEVICES) {
        unlock_mtd();
        return -28;
    }
    if (dnl_device_register(&mtd->device) != 0) {
        unlock_mtd();
        return -17;
    }
    mtd_devices[slot] = mtd;
    mtd->registered = 1;
    unlock_mtd();
    /* Linux exposes both /dev/mtdN and the read-only /dev/mtdNro node.
     * Keep descriptive names too (for example /dev/ramnand0). */
    char rw_name[8]={'m','t','d','0',0,0,0,0};
    char ro_name[8]={'m','t','d','0','r','o',0,0};
    if(slot>=10u){rw_name[3]=(char)('0'+slot/10u);rw_name[4]=(char)('0'+slot%10u);rw_name[5]=0;
        ro_name[3]=rw_name[3];ro_name[4]=rw_name[4];ro_name[5]='r';ro_name[6]='o';ro_name[7]=0;}
    else{rw_name[3]=(char)('0'+slot);ro_name[3]=(char)('0'+slot);}
    mtd_alias_t *rw=&mtd_aliases[slot][0],*ro=&mtd_aliases[slot][1];
    rw->target=mtd;rw->readonly=0;ro->target=mtd;ro->readonly=1;
    int alias_result=dnl_device_init(&rw->device,rw_name,DNL_DEVICE_CLASS_CHARACTER,&mtd_alias_ops,rw);
    if(!alias_result){if(dnl_object_get(&mtd->device.object)!=0)alias_result=-19;else rw->device.object.destroy=mtd_alias_destroy;}
    if(!alias_result)alias_result=dnl_device_register(&rw->device);
    if(!alias_result){alias_result=dnl_device_init(&ro->device,ro_name,DNL_DEVICE_CLASS_CHARACTER,&mtd_alias_ops,ro);
        if(!alias_result){if(dnl_object_get(&mtd->device.object)!=0)alias_result=-19;else ro->device.object.destroy=mtd_alias_destroy;}}
    if(!alias_result)alias_result=dnl_device_register(&ro->device);
    if(alias_result){
        if(rw->device.state==DNL_DEVICE_REGISTERED)(void)dnl_device_unregister(&rw->device);
        dnl_object_put(&rw->device.object);
        if(ro->device.object.type==DNL_OBJECT_DEVICE)dnl_object_put(&ro->device.object);
        (void)dnl_device_unregister(&mtd->device);
        lock_mtd();mtd_devices[slot]=0;mtd->registered=0;unlock_mtd();
        return alias_result;
    }
    (void)dnl_mtd_procfs_sync();
    return 0;
}

int dnl_mtd_unregister(dnl_mtd_device_t *mtd) {
    if (!mtd || mtd->magic != DNL_MTD_MAGIC)
        return -22;
    if (mtd->child_count) return -16;
    lock_mtd();
    uint32_t slot = DNL_MTD_MAX_DEVICES;
    for (uint32_t i = 0; i < DNL_MTD_MAX_DEVICES; ++i)
        if (mtd_devices[i] == mtd) { slot = i; break; }
    if (slot == DNL_MTD_MAX_DEVICES || !mtd->registered) {
        unlock_mtd();
        return -2;
    }
    mtd_devices[slot] = 0;
    mtd->registered = 0;
    unlock_mtd();
    (void)dnl_device_unregister(&mtd_aliases[slot][1].device);
    (void)dnl_device_unregister(&mtd_aliases[slot][0].device);
    dnl_object_put(&mtd_aliases[slot][1].device.object);
    dnl_object_put(&mtd_aliases[slot][0].device.object);
    int result = dnl_device_unregister(&mtd->device);
    (void)dnl_mtd_procfs_sync();
    return result;
}

static int partition_read(dnl_mtd_device_t *mtd,uint64_t from,size_t length,size_t *done,void *buffer) {
    mtd_partition_t *part=mtd?(mtd_partition_t*)mtd->priv:0;
    if(!part||!part->used||from>mtd->size||length>mtd->size-from)return -22;
    return dnl_mtd_read(part->parent,part->offset+from,length,done,buffer);
}
static int partition_write(dnl_mtd_device_t *mtd,uint64_t to,size_t length,size_t *done,const void *buffer) {
    mtd_partition_t *part=mtd?(mtd_partition_t*)mtd->priv:0;
    if(!part||!part->used||to>mtd->size||length>mtd->size-to)return -22;
    return dnl_mtd_write(part->parent,part->offset+to,length,done,buffer);
}
static int partition_erase(dnl_mtd_device_t *mtd,uint64_t address,uint64_t length) {
    mtd_partition_t *part=mtd?(mtd_partition_t*)mtd->priv:0;
    if(!part||!part->used||address>mtd->size||length>mtd->size-address)return -22;
    return dnl_mtd_erase(part->parent,part->offset+address,length);
}
static int partition_is_bad(dnl_mtd_device_t *mtd,uint64_t address) {
    mtd_partition_t *part=mtd?(mtd_partition_t*)mtd->priv:0;
    if(!part||!part->used||address>=mtd->size)return -22;
    return dnl_mtd_is_bad(part->parent,part->offset+address);
}
static int partition_mark_bad(dnl_mtd_device_t *mtd,uint64_t address) {
    mtd_partition_t *part=mtd?(mtd_partition_t*)mtd->priv:0;
    if(!part||!part->used||address>=mtd->size)return -22;
    return dnl_mtd_mark_bad(part->parent,part->offset+address);
}
static int partition_read_oob(dnl_mtd_device_t *mtd,uint64_t from,uint32_t offset,size_t length,size_t *done,void *buffer) {
    mtd_partition_t *part=mtd?(mtd_partition_t*)mtd->priv:0;
    if(!part||!part->used||from>mtd->size||from>=mtd->size)return -22;
    return dnl_mtd_read_oob(part->parent,part->offset+from,offset,length,done,buffer);
}
static int partition_write_oob(dnl_mtd_device_t *mtd,uint64_t to,uint32_t offset,size_t length,size_t *done,const void *buffer) {
    mtd_partition_t *part=mtd?(mtd_partition_t*)mtd->priv:0;
    if(!part||!part->used||to>=mtd->size)return -22;
    return dnl_mtd_write_oob(part->parent,part->offset+to,offset,length,done,buffer);
}
static int partition_sync(dnl_mtd_device_t *mtd) {
    mtd_partition_t *part=mtd?(mtd_partition_t*)mtd->priv:0;
    return part&&part->used?dnl_mtd_sync(part->parent):-22;
}
static const dnl_mtd_ops_t partition_ops={
    .read=partition_read,.write=partition_write,.erase=partition_erase,
    .is_bad=partition_is_bad,.mark_bad=partition_mark_bad,.sync=partition_sync,
    .read_oob=partition_read_oob,.write_oob=partition_write_oob
};
int dnl_mtd_add_partition(dnl_mtd_device_t *parent,const char *name,uint64_t offset,uint64_t size) {
    if(!parent||parent->magic!=DNL_MTD_MAGIC||!parent->registered||!name||!size||
       offset>parent->size||size>parent->size-offset)return -22;
    if(parent->erasesize&&(offset%parent->erasesize||size%parent->erasesize))return -22;
    if(parent->writesize&&(offset%parent->writesize||size%parent->writesize))return -22;
    lock_mtd();
    mtd_partition_t *slot=0;
    for(uint32_t i=0;i<DNL_MTD_MAX_PARTITIONS;i++){
        if(mtd_partitions[i].used&&mtd_partitions[i].parent==parent&&
           mtd_partitions[i].offset<offset+size&&offset<mtd_partitions[i].offset+mtd_partitions[i].mtd.size){
            unlock_mtd();return -17;
        }
        if(!mtd_partitions[i].used&&!slot)slot=&mtd_partitions[i];
    }
    if(!slot){unlock_mtd();return -28;}
    slot->used=1;slot->parent=parent;slot->offset=offset;
    unlock_mtd();
    int result=dnl_mtd_init(&slot->mtd,name,&partition_ops,slot,size,
        parent->erasesize,parent->writesize,parent->oobsize,parent->type,parent->flags);
    if(!result)result=dnl_mtd_register(&slot->mtd);
    if(result){
        lock_mtd();slot->used=0;slot->parent=0;slot->offset=0;unlock_mtd();
        return result;
    }
    lock_mtd();parent->child_count++;unlock_mtd();
    return 0;
}
int dnl_mtd_del_partition(const char *name) {
    if(!name)return -22;
    lock_mtd();mtd_partition_t *slot=0;
    for(uint32_t i=0;i<DNL_MTD_MAX_PARTITIONS;i++)
        if(mtd_partitions[i].used&&mtd_partitions[i].mtd.device.name[0]){
            const char *a=mtd_partitions[i].mtd.device.name;size_t j=0;
            while(a[j]&&name[j]&&a[j]==name[j])j++;
            if(!a[j]&&!name[j]){slot=&mtd_partitions[i];break;}
        }
    unlock_mtd();if(!slot)return -2;
    /* A registered partition owns one base reference plus two alias refs. */
    if(slot->mtd.device.object.references>3u)return -16;
    int result=slot->mtd.registered?dnl_mtd_unregister(&slot->mtd):0;if(result)return result;
    lock_mtd();if(slot->parent&&slot->parent->child_count)slot->parent->child_count--;
    slot->used=0;slot->parent=0;slot->offset=0;unlock_mtd();return 0;
}

int dnl_mtd_snapshot(uint32_t index,char *name,size_t name_capacity,
                    dnl_mtd_info_user_t *info) {
    if (!name || !name_capacity || !info || index >= DNL_MTD_MAX_DEVICES)
        return -22;
    lock_mtd();
    dnl_mtd_device_t *mtd = mtd_devices[index];
    if (!mtd || !mtd->registered) {
        unlock_mtd();
        return 0;
    }
    size_t n = 0;
    while (mtd->device.name[n] && n + 1u < name_capacity) {
        name[n] = mtd->device.name[n];
        ++n;
    }
    name[n] = 0;
    if (mtd->device.name[n] != 0) {
        unlock_mtd();
        return -36;
    }
    info->type = (uint8_t)mtd->type;
    info->flags = mtd->flags;
    info->size = mtd->size > UINT32_MAX ? UINT32_MAX : (uint32_t)mtd->size;
    info->erasesize = mtd->erasesize;
    info->writesize = mtd->writesize;
    info->oobsize = mtd->oobsize;
    info->padding = 0;
    unlock_mtd();
    return 1;
}

dnl_mtd_device_t *dnl_mtd_find(const char *name) {
    dnl_device_t *device = dnl_device_find_ref(name);
    if (!device)
        return 0;
    if (device->device_class != DNL_DEVICE_CLASS_CHARACTER ||
        !device->driver_data) {
        dnl_device_put(device);
        return 0;
    }
    dnl_mtd_device_t *mtd = device->driver_data;
    if (mtd->magic != DNL_MTD_MAGIC || !mtd->registered) {
        dnl_device_put(device);
        return 0;
    }
    return mtd;
}
void dnl_mtd_put(dnl_mtd_device_t *mtd) {
    if (mtd)
        dnl_device_put(&mtd->device);
}

int dnl_mtd_read(dnl_mtd_device_t *mtd, uint64_t from, size_t length,
                 size_t *retlen, void *buffer) {
    if (retlen) *retlen = 0;
    if (!mtd || mtd->magic != DNL_MTD_MAGIC || !mtd->registered || !retlen || (!buffer && length) ||
        !range_valid(mtd, from, length))
        return -22;
    if (!length)
        return 0;
    int rc = mtd->ops->read(mtd, from, length, retlen, buffer);
    if (*retlen > length) {
        *retlen = 0;
        return -5;
    }
    return rc;
}
int dnl_mtd_write(dnl_mtd_device_t *mtd, uint64_t to, size_t length,
                 size_t *retlen, const void *buffer) {
    if (retlen) *retlen = 0;
    if (!mtd || mtd->magic != DNL_MTD_MAGIC || !mtd->registered || !retlen || (!buffer && length) ||
        !(mtd->flags & DNL_MTD_WRITEABLE) ||
        !range_valid(mtd, to, length))
        return -22;
    if (!length)
        return 0;
    if (!(mtd->flags & DNL_MTD_BIT_WRITEABLE) &&
        (to % mtd->writesize || length % mtd->writesize))
        return -22;
    int rc = mtd->ops->write(mtd, to, length, retlen, buffer);
    if (*retlen > length) {
        *retlen = 0;
        return -5;
    }
    return rc;
}
int dnl_mtd_erase(dnl_mtd_device_t *mtd, uint64_t address, uint64_t length) {
    if (!mtd || mtd->magic != DNL_MTD_MAGIC || !mtd->registered || !(mtd->flags & DNL_MTD_WRITEABLE) ||
        (mtd->flags & DNL_MTD_NO_ERASE) || !mtd->ops->erase ||
        !range_valid(mtd, address, length) ||
        address % mtd->erasesize || length % mtd->erasesize)
        return -22;
    return mtd->ops->erase(mtd, address, length);
}
int dnl_mtd_is_bad(dnl_mtd_device_t *mtd, uint64_t address) {
    if (!mtd || mtd->magic != DNL_MTD_MAGIC || !mtd->registered || address >= mtd->size)
        return -22;
    if (!mtd->ops->is_bad)
        return 0;
    return mtd->ops->is_bad(mtd, address);
}
int dnl_mtd_mark_bad(dnl_mtd_device_t *mtd, uint64_t address) {
    if (!mtd || mtd->magic != DNL_MTD_MAGIC || !mtd->registered || address >= mtd->size ||
        !(mtd->flags & DNL_MTD_WRITEABLE) || !mtd->ops->mark_bad)
        return -22;
    return mtd->ops->mark_bad(mtd, address);
}
int dnl_mtd_read_oob(dnl_mtd_device_t *mtd,uint64_t from,uint32_t offset,size_t length,size_t *retlen,void *buffer) {
    if(retlen)*retlen=0;
    if(!mtd||mtd->magic!=DNL_MTD_MAGIC||!mtd->registered||!retlen||
       (!buffer&&length)||!mtd->oobsize||!mtd->ops->read_oob||
       from>=mtd->size||from%mtd->writesize||offset>mtd->oobsize||
       length>mtd->oobsize-offset)return -22;
    if(!length)return 0;
    int rc=mtd->ops->read_oob(mtd,from,offset,length,retlen,buffer);
    if(*retlen>length){*retlen=0;return -5;}
    return rc;
}
int dnl_mtd_write_oob(dnl_mtd_device_t *mtd,uint64_t to,uint32_t offset,size_t length,size_t *retlen,const void *buffer) {
    if(retlen)*retlen=0;
    if(!mtd||mtd->magic!=DNL_MTD_MAGIC||!mtd->registered||!retlen||
       (!buffer&&length)||!(mtd->flags&DNL_MTD_WRITEABLE)||!mtd->oobsize||
       !mtd->ops->write_oob||to>=mtd->size||to%mtd->writesize||
       offset>mtd->oobsize||length>mtd->oobsize-offset)return -22;
    if(!length)return 0;
    int rc=mtd->ops->write_oob(mtd,to,offset,length,retlen,buffer);
    if(*retlen>length){*retlen=0;return -5;}
    return rc;
}
int dnl_mtd_sync(dnl_mtd_device_t *mtd) {
    if (!mtd || mtd->magic != DNL_MTD_MAGIC || !mtd->registered)
        return -22;
    return mtd->ops->sync ? mtd->ops->sync(mtd) : 0;
}
