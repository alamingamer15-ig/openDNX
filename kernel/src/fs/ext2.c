#include "fs/ext2.h"
#include <stdint.h>

/* ext2 stores all multi-byte fields little-endian. Keep decoding explicit so
 * the filesystem format does not depend on the CPU's native byte order. */
#define EXT2_SUPER_MAGIC 0xef53u
#define EXT2_FEATURE_COMPAT_HAS_JOURNAL 0x4u
#define EXT2_FEATURE_RO_COMPAT_SUPPORTED 0x3u
#define EXT2_FEATURE_INCOMPAT_FILETYPE 0x2u
#define EXT2_FEATURE_INCOMPAT_RECOVER 0x4u
#define EXT2_FEATURE_INCOMPAT_JOURNAL_DEV 0x8u
#define EXT2_FEATURE_INCOMPAT_META_BG 0x10u
#define EXT2_FEATURE_INCOMPAT_EXTENTS 0x40u
#define EXT2_S_IFMT 0xf000u
#define EXT2_S_IFDIR 0x4000u
static uint8_t io[4096];
static uint8_t sector_io[512];
static uint8_t inode_io[4096];
static uint8_t dir_io[4096];
static uint8_t bitmap_io[4096];
static uint8_t zero_io[4096];
static void zero(void *p,size_t n){uint8_t *b=p;for(size_t i=0;i<n;i++)b[i]=0;}
static uint16_t rd16(const uint8_t*p){return (uint16_t)p[0]|((uint16_t)p[1]<<8);}
static uint32_t rd32(const uint8_t*p){return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);}
static void wr16(uint8_t*p,uint16_t v){p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);}
static void wr32(uint8_t*p,uint32_t v){p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);p[2]=(uint8_t)(v>>16);p[3]=(uint8_t)(v>>24);}
/* The block layer exposes sectors, while ext2 metadata can start at any byte
 * offset. This helper bridges the two and handles unaligned reads safely. */
static int read_bytes(dnl_ext2_fs_t*f,uint64_t off,void*out,size_t n){
 uint8_t*d=out;while(n){uint64_t lba=off/512u;uint32_t in=(uint32_t)(off%512u);if(dnl_block_read(f->device,lba,1,sector_io)!=0)return -1;size_t take=512u-in;if(take>n)take=n;for(size_t i=0;i<take;i++)d[i]=sector_io[in+i];d+=take;off+=take;n-=take;}return 0;
}
static int read_block(dnl_ext2_fs_t*f,uint32_t block,void*out){if(block==0)return -1;return read_bytes(f,(uint64_t)block*f->block_size,out,f->block_size);}
/* Writes may cover only part of a 512-byte sector. Read-modify-write keeps
 * neighbouring metadata/data intact; callers must serialize filesystem I/O. */
static int write_bytes(dnl_ext2_fs_t*f,uint64_t off,const void*input,size_t n){
 if(!f||!f->device||!input||(f->device->flags&DNL_BLOCK_READ_ONLY)||!f->device->ops->write)return -30;
 const uint8_t*s=input;
 while(n){
  uint64_t lba=off/512u;uint32_t in=(uint32_t)(off%512u);
  if(dnl_block_read(f->device,lba,1,sector_io)!=0)return -5;
  size_t take=512u-in;if(take>n)take=n;
  for(size_t i=0;i<take;i++)sector_io[in+i]=s[i];
  if(dnl_block_write(f->device,lba,1,sector_io)!=0)return -5;
  s+=take;off+=take;n-=take;
 }
 return 0;
}
/* ext2 inode numbers are one-based. The group descriptor points to that
 * group's inode table; each inode then occupies inode_size bytes in it. */
static int inode_location(dnl_ext2_fs_t*f,uint32_t ino,uint64_t*out){
 if(!f||!out||!ino||ino>f->inodes_per_group*f->groups_count)return -2;
 uint32_t group=(ino-1u)/f->inodes_per_group,index=(ino-1u)%f->inodes_per_group;
 uint64_t gd_off=(uint64_t)(f->first_data_block+1u)*f->block_size+(uint64_t)group*32u;
 uint8_t gd[32];if(read_bytes(f,gd_off,gd,sizeof(gd))!=0)return -5;
 uint32_t table=rd32(gd+8);*out=(uint64_t)table*f->block_size+(uint64_t)index*f->inode_size;
 return 0;
}

static int inode_read(dnl_ext2_fs_t*f,uint32_t ino,dnl_ext2_inode_t*out){
 if(!ino||ino>f->inodes_per_group*f->groups_count)return -1;
 uint32_t group=(ino-1u)/f->inodes_per_group,index=(ino-1u)%f->inodes_per_group;
 uint64_t gd_off=(uint64_t)(f->first_data_block+1u)*f->block_size+(uint64_t)group*32u;
 uint8_t gd[32];if(read_bytes(f,gd_off,gd,sizeof(gd))!=0)return -1;
 uint32_t table=rd32(gd+8);uint64_t off=(uint64_t)table*f->block_size+(uint64_t)index*f->inode_size;
 if(f->inode_size>sizeof(inode_io)||read_bytes(f,off,inode_io,f->inode_size)!=0)return -1;
 const uint8_t*p=inode_io;out->mode=rd16(p);out->uid=rd16(p+2);if(f->inode_size>=128u)out->uid|=(uint32_t)rd16(p+120)<<16;out->size=rd32(p+4);out->atime=rd32(p+8);out->ctime=rd32(p+12);out->mtime=rd32(p+16);out->dtime=rd32(p+20);out->gid=rd16(p+24);if(f->inode_size>=128u)out->gid|=(uint32_t)rd16(p+122)<<16;out->links=rd16(p+26);out->blocks=rd32(p+28);out->flags=rd32(p+32);
 for(unsigned i=0;i<15;i++)out->block[i]=rd32(p+40+i*4u);
 out->generation=rd32(p+100);out->file_acl=rd32(p+104);out->dir_acl=rd32(p+108);out->faddr=rd32(p+112);if((out->mode&EXT2_S_IFMT)==EXT2_S_IFMT)return -1;return 0;
}
/* Persist the fields this driver owns without overwriting newer ext2 inode
 * extensions (for example, high UID/GID words in larger inode records). */
static int inode_store(dnl_ext2_fs_t*f,uint32_t ino,const dnl_ext2_inode_t*in){
 uint64_t off;int r=inode_location(f,ino,&off);if(r)return r;
 uint8_t raw[4];
 wr16(raw,in->mode);if((r=write_bytes(f,off,raw,2))!=0)return r;
 wr16(raw,(uint16_t)in->uid);if((r=write_bytes(f,off+2,raw,2))!=0)return r;
 wr32(raw,in->size);if((r=write_bytes(f,off+4,raw,4))!=0)return r;
 wr32(raw,in->atime);if((r=write_bytes(f,off+8,raw,4))!=0)return r;
 wr32(raw,in->ctime);if((r=write_bytes(f,off+12,raw,4))!=0)return r;
 wr32(raw,in->mtime);if((r=write_bytes(f,off+16,raw,4))!=0)return r;
 wr32(raw,in->dtime);if((r=write_bytes(f,off+20,raw,4))!=0)return r;
 wr16(raw,(uint16_t)in->gid);if((r=write_bytes(f,off+24,raw,2))!=0)return r;
 if(f->inode_size>=128u){wr16(raw,(uint16_t)(in->uid>>16));if((r=write_bytes(f,off+120,raw,2))!=0)return r;wr16(raw,(uint16_t)(in->gid>>16));if((r=write_bytes(f,off+122,raw,2))!=0)return r;}
 wr16(raw,(uint16_t)in->links);if((r=write_bytes(f,off+26,raw,2))!=0)return r;
 wr32(raw,in->blocks);if((r=write_bytes(f,off+28,raw,4))!=0)return r;
 wr32(raw,in->flags);if((r=write_bytes(f,off+32,raw,4))!=0)return r;
 for(unsigned i=0;i<15;i++){wr32(raw,in->block[i]);if((r=write_bytes(f,off+40+i*4u,raw,4))!=0)return r;}
 return 0;
}

/* Allocate one physical data block by setting its group bitmap bit before
 * returning it. ext2 stores free-block counters in both the group descriptor
 * and superblock, so both copies are updated as part of the same operation. */
static int alloc_block(dnl_ext2_fs_t*f,uint32_t*out){
 if(!f||!out||!dnl_ext2_writable(f))return -30;
 for(uint32_t g=0;g<f->groups_count;g++){
  uint64_t gd=(uint64_t)(f->first_data_block+1u)*f->block_size+(uint64_t)g*32u;
  uint8_t desc[32];if(read_bytes(f,gd,desc,sizeof(desc))!=0)return -5;
  uint32_t free_count=rd16(desc+12),bitmap=rd32(desc);
  if(!free_count||!bitmap)continue;
  if(read_block(f,bitmap,bitmap_io)!=0)return -5;
  uint32_t group_first=f->first_data_block+g*f->blocks_per_group;
  uint32_t group_blocks=f->blocks_count-group_first;
  if(group_blocks>f->blocks_per_group)group_blocks=f->blocks_per_group;
  uint32_t limit=group_blocks;if(limit>f->block_size*8u)limit=f->block_size*8u;
  for(uint32_t bit=0;bit<limit;bit++){
   if(bitmap_io[bit>>3]&(1u<<(bit&7u)))continue;
   uint32_t block=group_first+bit;if(!block||block>=f->blocks_count)continue;
   bitmap_io[bit>>3]|=(uint8_t)(1u<<(bit&7u));
   if(write_bytes(f,(uint64_t)bitmap*f->block_size,bitmap_io,f->block_size)!=0)return -5;
   uint8_t count_raw[2];wr16(count_raw,(uint16_t)(free_count-1u));
   if(write_bytes(f,gd+12,count_raw,2)!=0)return -5;
   uint8_t sb_raw[4];uint8_t sb[4];
   if(read_bytes(f,1024u+12u,sb,4)!=0)return -5;
   uint32_t total_free=rd32(sb);if(total_free)wr32(sb_raw,total_free-1u);else wr32(sb_raw,0);
   if(write_bytes(f,1024u+12u,sb_raw,4)!=0)return -5;
   for(uint32_t j=0;j<f->block_size;j++)zero_io[j]=0;
   if(write_bytes(f,(uint64_t)block*f->block_size,zero_io,f->block_size)!=0)return -5;
   *out=block;return 0;
  }
 }
 return -28;
}

/* Return a data block to its group's bitmap and restore both free-block
 * counters. Reserved blocks are never freed by callers. */
static int free_block(dnl_ext2_fs_t*f,uint32_t block){
 if(!f||block<=f->first_data_block||block>=f->blocks_count)return -22;
 uint32_t relative=block-f->first_data_block;
 uint32_t group=relative/f->blocks_per_group,bit=relative%f->blocks_per_group;
 if(group>=f->groups_count||bit>=f->block_size*8u)return -22;
 uint64_t gd=(uint64_t)(f->first_data_block+1u)*f->block_size+(uint64_t)group*32u;
 uint8_t desc[32];if(read_bytes(f,gd,desc,sizeof(desc))!=0)return -5;
 uint32_t bitmap=rd32(desc);if(!bitmap||read_block(f,bitmap,bitmap_io)!=0)return -5;
 uint8_t mask=(uint8_t)(1u<<(bit&7u));
 if(!(bitmap_io[bit>>3]&mask))return -5;
 bitmap_io[bit>>3]&=(uint8_t)~mask;
 if(write_bytes(f,(uint64_t)bitmap*f->block_size,bitmap_io,f->block_size)!=0)return -5;
 uint16_t free_count=rd16(desc+12);if(free_count==0xffffu)return -5;
 uint8_t raw[4];wr16(raw,(uint16_t)(free_count+1u));
 if(write_bytes(f,gd+12,raw,2)!=0)return -5;
 if(read_bytes(f,1024u+12u,raw,4)!=0)return -5;
 uint32_t total=rd32(raw);if(total==0xffffffffu)return -5;
 wr32(raw,total+1u);return write_bytes(f,1024u+12u,raw,4);
}

/* Release all storage for a regular file and set its length to zero. Files
 * using double/triple-indirect trees are rejected until those trees can be
 * walked and reclaimed safely. */
int dnl_ext2_truncate(dnl_ext2_fs_t*f,dnl_ext2_inode_t*in,uint32_t ino,uint32_t size){
 if(!dnl_ext2_writable(f))return -30;
 if(!in||(in->mode&EXT2_S_IFMT)!=0x8000u||size!=0)return -22;
 if(in->block[13]||in->block[14])return -95;
 for(unsigned i=0;i<12;i++)if(in->block[i]){
  if(free_block(f,in->block[i])!=0)return -5;
  in->block[i]=0;
 }
 if(in->block[12]){
  uint32_t table=in->block[12];
  if(read_block(f,table,io)!=0)return -5;
  for(uint32_t i=0;i<f->block_size/4u;i++){
   uint32_t block=rd32(io+i*4u);
   if(block&&free_block(f,block)!=0)return -5;
  }
  if(free_block(f,table)!=0)return -5;
  in->block[12]=0;
 }
 in->size=0;in->blocks=0;
 if(inode_store(f,ino,in)!=0)return -5;
 return dnl_block_flush(f->device)==0?0:-5;
}

/* Add a block to an inode. This implementation supports ext2 direct and
 * single-indirect addressing; it refuses double/triple-indirect growth rather
 * than corrupting pointer tables it cannot yet manage. */
static int map_block_alloc(dnl_ext2_fs_t*f,dnl_ext2_inode_t*in,uint32_t ino,uint32_t logical,uint32_t*out){
 uint32_t per=f->block_size/4u,block=0;
 if(logical<12u){
  block=in->block[logical];
  if(!block){if(alloc_block(f,&block)!=0)return -28;in->block[logical]=block;in->blocks+=f->block_size/512u;if(inode_store(f,ino,in)!=0)return -5;}
 }else{
  logical-=12u;if(logical>=per)return -27;
  uint32_t table=in->block[12];
  if(!table){if(alloc_block(f,&table)!=0)return -28;in->block[12]=table;in->blocks+=f->block_size/512u;if(inode_store(f,ino,in)!=0)return -5;}
  if(read_block(f,table,io)!=0)return -5;
  block=rd32(io+logical*4u);
  if(!block){if(alloc_block(f,&block)!=0)return -28;wr32(io+logical*4u,block);if(write_bytes(f,(uint64_t)table*f->block_size,io,f->block_size)!=0)return -5;in->blocks+=f->block_size/512u;if(inode_store(f,ino,in)!=0)return -5;}
 }
 *out=block;return 0;
}

/* Translate a file-relative block number into a disk block. ext2's first
 * twelve pointers are direct; the remaining pointers add one, two, or three
 * levels of indirection. A zero pointer represents a hole/unallocated block. */
static int map_block(dnl_ext2_fs_t*f,const dnl_ext2_inode_t*in,uint32_t logical,uint32_t*out){
 uint32_t per=f->block_size/4u;uint32_t b=0;
 if(logical<12){b=in->block[logical];}
 else{
  logical-=12;
  if(logical<per){if(!in->block[12])return -1;if(read_block(f,in->block[12],io)!=0)return -1;b=rd32(io+logical*4u);}
  else{
   logical-=per;
   if(logical<per*per){if(!in->block[13])return -1;if(read_block(f,in->block[13],io)!=0)return -1;uint32_t a=rd32(io+(logical/per)*4u);if(!a)return -1;if(read_block(f,a,io)!=0)return -1;b=rd32(io+(logical%per)*4u);}
   else{logical-=per*per;if(logical>=per*per*per||!in->block[14])return -1;if(read_block(f,in->block[14],io)!=0)return -1;uint32_t a=rd32(io+(logical/(per*per))*4u);if(!a||read_block(f,a,io)!=0)return -1;uint32_t c=rd32(io+((logical/per)%per)*4u);if(!c||read_block(f,c,io)!=0)return -1;b=rd32(io+(logical%per)*4u);}
  }
 }
 if(!b)return -1;*out=b;return 0;
}
/* Mount only the ext2 feature subset this implementation understands.
 * In particular, journaled and extent-based filesystems are rejected rather
 * than being interpreted with the wrong on-disk layout. */
int dnl_ext2_mount(dnl_ext2_fs_t*f,dnl_block_device_t*d){
 if(!f||!d||d->block_size!=512u)return -1;
 uint8_t sb[1024];if(read_bytes(&(dnl_ext2_fs_t){.device=d},1024,sb,sizeof(sb))!=0)return -1;
 if(rd16(sb+56)!=EXT2_SUPER_MAGIC)return -1;
 uint32_t log=rd32(sb+24);if(log>2)return -1;
 uint32_t block_size=1024u<<log;uint32_t incompat=rd32(sb+96);
 if(incompat&~EXT2_FEATURE_INCOMPAT_FILETYPE)return -1;
 uint32_t compat=rd32(sb+92),ro_compat=rd32(sb+100);
 if((compat&EXT2_FEATURE_COMPAT_HAS_JOURNAL)||(ro_compat&~EXT2_FEATURE_RO_COMPAT_SUPPORTED))return -1;
 uint32_t blocks=rd32(sb+4);
 f->device=d;f->block_size=block_size;f->inodes_per_group=rd32(sb+40);f->blocks_per_group=rd32(sb+32);f->inode_size=rd16(sb+88);if(!f->inode_size)f->inode_size=128;
 f->first_data_block=rd32(sb+20);f->blocks_count=blocks;f->inodes_count=rd32(sb);f->feature_compat=compat;f->feature_incompat=incompat;f->feature_ro_compat=ro_compat;
 if(!f->blocks_per_group||blocks<=f->first_data_block)return -1;
 uint32_t groups=(blocks-f->first_data_block+f->blocks_per_group-1u)/f->blocks_per_group;
 f->groups_count=groups;f->mounted=(f->inodes_per_group&&f->blocks_per_group&&groups&&f->inode_size>=128&&f->inode_size<=block_size)?1u:0u;return f->mounted?0:-1;
}
/* Directory entries are variable-length records. rec_len advances to the
 * next record; name_len is format-dependent on the FILETYPE feature bit. */
static int dir_find(dnl_ext2_fs_t*f,const dnl_ext2_inode_t*dir,const char*name,uint32_t*out){
 if((dir->mode&EXT2_S_IFMT)!=EXT2_S_IFDIR)return -1;size_t nl=0;while(name[nl]){if(++nl>DNL_EXT2_NAME_MAX)return -1;}
 uint32_t blocks=(dir->size+f->block_size-1u)/f->block_size;
 for(uint32_t i=0;i<blocks;i++){uint32_t phys;if(map_block(f,dir,i,&phys)!=0||read_block(f,phys,dir_io)!=0)return -1;uint32_t pos=0,limit=f->block_size;
  while(pos+8u<=limit){uint8_t*p=dir_io+pos;uint32_t ino=rd32(p);uint16_t rec=rd16(p+4);uint8_t namelen=(f->feature_incompat&EXT2_FEATURE_INCOMPAT_FILETYPE)?p[6]:(uint8_t)rd16(p+6);
   if(rec<8u||(rec&3u)||pos+rec>limit||namelen>rec-8u)return -1;
   if(ino&&namelen==nl){size_t k=0;while(k<nl&&p[8+k]==(uint8_t)name[k])k++;if(k==nl){*out=ino;return 0;}}
   pos+=rec;
  }
 }
 return -1;
}
/* Remove one regular-file name from a directory. Reclaiming a record by
 * extending its predecessor's rec_len keeps the remaining walk contiguous. */
static int dir_remove(dnl_ext2_fs_t*f,dnl_ext2_inode_t*dir,
                      uint32_t dir_ino,const char*name,uint32_t expected){
 size_t nl=0;while(name[nl]){if(++nl>DNL_EXT2_NAME_MAX)return -36;}
 uint32_t blocks=(dir->size+f->block_size-1u)/f->block_size;
 for(uint32_t i=0;i<blocks;i++){
  uint32_t phys;if(map_block(f,dir,i,&phys)!=0||read_block(f,phys,dir_io)!=0)return -5;
  uint32_t pos=0,previous=UINT32_MAX;
  while(pos+8u<=f->block_size){
   uint8_t*p=dir_io+pos;uint32_t ino=rd32(p);uint16_t rec=rd16(p+4);
   uint8_t nlen=(f->feature_incompat&EXT2_FEATURE_INCOMPAT_FILETYPE)?p[6]:(uint8_t)rd16(p+6);
   if(rec<8u||(rec&3u)||pos+rec>f->block_size||nlen>rec-8u)return -5;
   if(ino==expected&&nlen==nl){
    size_t k=0;while(k<nl&&p[8+k]==(uint8_t)name[k])k++;
    if(k==nl){
     if(previous!=UINT32_MAX)wr16(dir_io+previous+4,
         (uint16_t)(rd16(dir_io+previous+4)+rec));
     else wr32(p,0u);
     if(write_bytes(f,(uint64_t)phys*f->block_size,dir_io,f->block_size)!=0)return -5;
     (void)dir_ino;return 0;
    }
   }
   previous=pos;pos+=rec;
  }
 }
 return -2;
}

/* Return an inode number to its group's bitmap after all its data and
 * indirect blocks have been released. */
static int free_inode(dnl_ext2_fs_t*f,uint32_t ino){
 if(!ino||ino>f->inodes_count)return -22;
 uint32_t group=(ino-1u)/f->inodes_per_group,bit=(ino-1u)%f->inodes_per_group;
 if(group>=f->groups_count||bit>=f->block_size*8u)return -22;
 uint64_t gd=(uint64_t)(f->first_data_block+1u)*f->block_size+(uint64_t)group*32u;
 uint8_t desc[32];if(read_bytes(f,gd,desc,sizeof(desc))!=0)return -5;
 uint32_t bitmap=rd32(desc+4);if(!bitmap||read_block(f,bitmap,bitmap_io)!=0)return -5;
 uint8_t mask=(uint8_t)(1u<<(bit&7u));if(!(bitmap_io[bit>>3]&mask))return -5;
 bitmap_io[bit>>3]&=(uint8_t)~mask;
 if(write_bytes(f,(uint64_t)bitmap*f->block_size,bitmap_io,f->block_size)!=0)return -5;
 uint8_t raw[4];wr16(raw,(uint16_t)(rd16(desc+14)+1u));
 if(write_bytes(f,gd+14u,raw,2)!=0)return -5;
 if(read_bytes(f,1024u+16u,raw,4)!=0)return -5;
 wr32(raw,rd32(raw)+1u);
 return write_bytes(f,1024u+16u,raw,4);
}

/* Allocate an inode from a group's inode bitmap. ext2 reserves low inode
 * numbers for filesystem metadata, so ordinary allocations start at
 * s_first_ino (or inode 11 on old revision-0 filesystems). */
static int alloc_inode(dnl_ext2_fs_t *f,uint32_t *out){
 uint8_t sb[4];if(read_bytes(f,1024u+84u,sb,4)!=0)return -5;
 uint32_t first=rd32(sb);if(first<11u)first=11u;
 for(uint32_t g=0;g<f->groups_count;g++){
  uint64_t gd=(uint64_t)(f->first_data_block+1u)*f->block_size+(uint64_t)g*32u;
  uint8_t desc[32];if(read_bytes(f,gd,desc,sizeof(desc))!=0)return -5;
  uint32_t bitmap=rd32(desc+4),free_count=rd16(desc+14);
  if(!bitmap||!free_count||read_block(f,bitmap,bitmap_io)!=0)continue;
  uint32_t group_first=g*f->inodes_per_group+1u;
  uint32_t limit=f->inodes_per_group;if(limit>f->block_size*8u)limit=f->block_size*8u;
  for(uint32_t bit=0;bit<limit;bit++){
   uint32_t ino=group_first+bit;
   if(ino<first||ino>f->inodes_count)continue;
   if(bitmap_io[bit>>3]&(1u<<(bit&7u)))continue;
   bitmap_io[bit>>3]|=(uint8_t)(1u<<(bit&7u));
   if(write_bytes(f,(uint64_t)bitmap*f->block_size,bitmap_io,f->block_size)!=0)return -5;
   uint8_t raw[4];wr16(raw,(uint16_t)(free_count-1u));
   if(write_bytes(f,gd+14u,raw,2)!=0)return -5;
   if(read_bytes(f,1024u+16u,raw,4)!=0)return -5;
   uint32_t total=rd32(raw);wr32(raw,total?total-1u:0u);
   if(write_bytes(f,1024u+16u,raw,4)!=0)return -5;
   uint64_t off;if(inode_location(f,ino,&off)!=0)return -5;
   for(uint32_t j=0;j<f->inode_size;j++)zero_io[j]=0;
   if(write_bytes(f,off,zero_io,f->inode_size)!=0)return -5;
   *out=ino;return 0;
  }
 }
 return -28;
}

/* Insert a new name into an existing directory record's slack, or append a
 * fresh directory block. Existing record lengths are preserved exactly so
 * ext2 readers can continue walking the directory after the insertion. */
static int dir_insert(dnl_ext2_fs_t*f,dnl_ext2_inode_t*dir,uint32_t dir_ino,
                      const char*name,uint32_t child,uint8_t type){
 size_t nl=0;while(name[nl]){if(++nl>DNL_EXT2_NAME_MAX)return -36;}
 if(!nl||dir_find(f,dir,name,&child)==0)return -17;
 uint32_t need=(uint32_t)((8u+nl+3u)&~3u);
 uint32_t blocks=(dir->size+f->block_size-1u)/f->block_size;
 for(uint32_t i=0;i<blocks;i++){
  uint32_t phys;if(map_block(f,dir,i,&phys)!=0||read_block(f,phys,dir_io)!=0)return -5;
  uint32_t pos=0;
  while(pos+8u<=f->block_size){
   uint8_t*p=dir_io+pos;uint16_t rec=rd16(p+4);
   uint8_t nlen=(f->feature_incompat&EXT2_FEATURE_INCOMPAT_FILETYPE)?p[6]:(uint8_t)rd16(p+6);
   if(rec<8u||(rec&3u)||pos+rec>f->block_size||nlen>rec-8u)return -5;
   uint32_t used=(uint32_t)((8u+nlen+3u)&~3u);
   if(rd32(p)==0u&&rec>=need){
    wr32(p,child);wr16(p+4,rec);
    if(f->feature_incompat&EXT2_FEATURE_INCOMPAT_FILETYPE){p[6]=(uint8_t)nl;p[7]=type;}
    else wr16(p+6,(uint16_t)nl);
    for(size_t k=0;k<nl;k++)p[8+k]=(uint8_t)name[k];
    return write_bytes(f,(uint64_t)phys*f->block_size,dir_io,f->block_size);
   }
   if(rd32(p)!=0u&&rec>=used+need){
    wr16(p+4,(uint16_t)used);
    uint8_t*q=p+used;zero(q,rec-used);wr32(q,child);wr16(q+4,(uint16_t)(rec-used));
    if(f->feature_incompat&EXT2_FEATURE_INCOMPAT_FILETYPE){q[6]=(uint8_t)nl;q[7]=type;}
    else wr16(q+6,(uint16_t)nl);
    for(size_t k=0;k<nl;k++)q[8+k]=(uint8_t)name[k];
    return write_bytes(f,(uint64_t)phys*f->block_size,dir_io,f->block_size);
   }
   pos+=rec;
  }
 }
 /* Directory blocks are appended only at a block boundary. */
 if(dir->size%f->block_size)return -5;
 uint32_t phys;int r=map_block_alloc(f,dir,dir_ino,blocks,&phys);if(r)return r;
 zero(dir_io,f->block_size);wr32(dir_io,child);wr16(dir_io+4,(uint16_t)f->block_size);
 if(f->feature_incompat&EXT2_FEATURE_INCOMPAT_FILETYPE){dir_io[6]=(uint8_t)nl;dir_io[7]=type;}
 else wr16(dir_io+6,(uint16_t)nl);
 for(size_t k=0;k<nl;k++)dir_io[8+k]=(uint8_t)name[k];
 if(write_bytes(f,(uint64_t)phys*f->block_size,dir_io,f->block_size)!=0)return -5;
 dir->size+=f->block_size;return inode_store(f,dir_ino,dir);
}

/* Create an empty regular file in an existing directory. Inode and directory
 * metadata are written before success is reported; callers flush the device
 * after the operation. */
int dnl_ext2_create(dnl_ext2_fs_t*f,const char*path,uint16_t mode,
                    uint32_t uid,uint32_t gid,uint32_t*out_ino){
 if(!dnl_ext2_writable(f)||!path||!out_ino)return -30;
 size_t len=0;while(path[len]){if(++len>255u)return -36;}
 if(!len)return -22;
 char parent_path_buf[256],name[256];size_t split=len;
 while(split&&path[split-1]!='/')split--;
 size_t nl=len-split;if(!nl||nl>DNL_EXT2_NAME_MAX)return -22;
 for(size_t i=0;i<nl;i++)name[i]=path[split+i];name[nl]=0;
 if(split==0){parent_path_buf[0]='/';parent_path_buf[1]=0;}
 else if(split==1){parent_path_buf[0]='/';parent_path_buf[1]=0;}
 else{for(size_t i=0;i<split-1;i++)parent_path_buf[i]=path[i];parent_path_buf[split-1]=0;}
 dnl_ext2_inode_t parent;uint32_t parent_ino;
 if(dnl_ext2_lookup(f,parent_path_buf,&parent,&parent_ino)!=0||
    (parent.mode&EXT2_S_IFMT)!=EXT2_S_IFDIR)return -20;
 uint32_t existing;if(dir_find(f,&parent,name,&existing)==0)return -17;
 uint32_t ino;int r=alloc_inode(f,&ino);if(r)return r;
 dnl_ext2_inode_t in;zero(&in,sizeof(in));in.mode=(uint16_t)(0x8000u|(mode&07777u));
 in.uid=uid;in.gid=gid;in.links=1;
 if(inode_store(f,ino,&in)!=0)return -5;
 r=dir_insert(f,&parent,parent_ino,name,ino,1u);if(r)return r;
 if(dnl_block_flush(f->device)!=0)return -5;
 *out_ino=ino;return 0;
}

/* Create a one-block ext2 directory with valid '.' and '..' entries.
 * Parent link counts are updated because each new directory contributes one
 * additional link to its parent. */
int dnl_ext2_mkdir(dnl_ext2_fs_t*f,const char*path,uint16_t mode,
                   uint32_t uid,uint32_t gid,uint32_t*out_ino){
 if(!dnl_ext2_writable(f)||!path||!out_ino)return -30;
 size_t len=0;while(path[len]){if(++len>255u)return -36;}
 if(!len||path[0]!='/')return -22;
 char parent_path_buf[256],name[256];size_t split=len;
 while(split&&path[split-1]!='/')split--;
 size_t nl=len-split;if(!nl||nl>DNL_EXT2_NAME_MAX)return -22;
 for(size_t i=0;i<nl;i++)name[i]=path[split+i];name[nl]=0;
 if(split<=1){parent_path_buf[0]='/';parent_path_buf[1]=0;}
 else{for(size_t i=0;i<split-1;i++)parent_path_buf[i]=path[i];parent_path_buf[split-1]=0;}
 dnl_ext2_inode_t parent;uint32_t parent_ino;
 if(dnl_ext2_lookup(f,parent_path_buf,&parent,&parent_ino)!=0||
    (parent.mode&EXT2_S_IFMT)!=EXT2_S_IFDIR)return -20;
 uint32_t existing;if(dir_find(f,&parent,name,&existing)==0)return -17;
 uint32_t ino,block;int r=alloc_inode(f,&ino);if(r)return r;
 r=alloc_block(f,&block);if(r){(void)free_inode(f,ino);return r;}
 zero(dir_io,f->block_size);
 wr32(dir_io,ino);wr16(dir_io+4,12u);
 if(f->feature_incompat&EXT2_FEATURE_INCOMPAT_FILETYPE){dir_io[6]=1u;dir_io[7]=2u;}
 else wr16(dir_io+6,1u);
 dir_io[8]='.';
 wr32(dir_io+12,parent_ino);wr16(dir_io+16,(uint16_t)(f->block_size-12u));
 if(f->feature_incompat&EXT2_FEATURE_INCOMPAT_FILETYPE){dir_io[18]=2u;dir_io[19]=2u;}
 else wr16(dir_io+18,2u);
 dir_io[20]='.';dir_io[21]='.';
 if(write_bytes(f,(uint64_t)block*f->block_size,dir_io,f->block_size)!=0){
  (void)free_block(f,block);(void)free_inode(f,ino);return -5;
 }
 dnl_ext2_inode_t in;zero(&in,sizeof(in));
 in.mode=(uint16_t)(EXT2_S_IFDIR|(mode&07777u));in.uid=uid;in.gid=gid;
 in.links=2u;in.size=f->block_size;in.blocks=f->block_size/512u;in.block[0]=block;
 if(inode_store(f,ino,&in)!=0){(void)free_block(f,block);(void)free_inode(f,ino);return -5;}
 r=dir_insert(f,&parent,parent_ino,name,ino,2u);
 if(r){(void)free_block(f,block);(void)free_inode(f,ino);return r;}
 parent.links++;
 if(inode_store(f,parent_ino,&parent)!=0)return -5;
 if(dnl_block_flush(f->device)!=0)return -5;
 *out_ino=ino;return 0;
}

/* A directory is removable only when it contains no live entries other than
 * '.' and '..'. This conservative implementation reclaims single-block
 * directories and rejects larger block trees instead of leaking storage. */
int dnl_ext2_rmdir(dnl_ext2_fs_t*f,const char*path){
 if(!dnl_ext2_writable(f)||!path||path[0]!='/')return -30;
 size_t len=0;while(path[len]){if(++len>255u)return -36;}
 char parent_path_buf[256],name[256];size_t split=len;
 while(split&&path[split-1]!='/')split--;
 size_t nl=len-split;if(!nl||nl>DNL_EXT2_NAME_MAX)return -22;
 for(size_t i=0;i<nl;i++)name[i]=path[split+i];name[nl]=0;
 if(split<=1){parent_path_buf[0]='/';parent_path_buf[1]=0;}
 else{for(size_t i=0;i<split-1;i++)parent_path_buf[i]=path[i];parent_path_buf[split-1]=0;}
 dnl_ext2_inode_t parent,dir;uint32_t parent_ino,ino;
 if(dnl_ext2_lookup(f,parent_path_buf,&parent,&parent_ino)!=0||
    dir_find(f,&parent,name,&ino)!=0||inode_read(f,ino,&dir)!=0)return -2;
 if((dir.mode&EXT2_S_IFMT)!=EXT2_S_IFDIR)return -20;
 if(dir.block[1]||dir.block[2]||dir.block[3]||dir.block[4]||
    dir.block[5]||dir.block[6]||dir.block[7]||dir.block[8]||
    dir.block[9]||dir.block[10]||dir.block[11]||dir.block[12]||
    dir.block[13]||dir.block[14])return -95;
 if(!dir.block[0])return -5;
 if(read_block(f,dir.block[0],dir_io)!=0)return -5;
 uint32_t pos=0;
 while(pos+8u<=f->block_size){
  uint8_t*p=dir_io+pos;uint32_t child=rd32(p);uint16_t rec=rd16(p+4);
  uint8_t nlen=(f->feature_incompat&EXT2_FEATURE_INCOMPAT_FILETYPE)?p[6]:(uint8_t)rd16(p+6);
  if(rec<8u||(rec&3u)||pos+rec>f->block_size||nlen>rec-8u)return -5;
  if(child){
   int dot=nlen==1u&&p[8]=='.';
   int dotdot=nlen==2u&&p[8]=='.'&&p[9]=='.';
   if(!dot&&!dotdot)return -39;
  }
  pos+=rec;
 }
 if(dir_remove(f,&parent,parent_ino,name,ino)!=0)return -5;
 if(parent.links)parent.links--;
 if(inode_store(f,parent_ino,&parent)!=0)return -5;
 if(free_block(f,dir.block[0])!=0)return -5;
 dir.block[0]=0;dir.size=0;dir.blocks=0;dir.links=0;dir.dtime=1u;
 if(inode_store(f,ino,&dir)!=0||free_inode(f,ino)!=0)return -5;
 return dnl_block_flush(f->device)==0?0:-5;
}

int dnl_ext2_lookup(dnl_ext2_fs_t*f,const char*path,dnl_ext2_inode_t*out,uint32_t*number){
 if(!f||!f->mounted||!path||!out)return -1;uint32_t ino=2;dnl_ext2_inode_t cur;if(inode_read(f,ino,&cur)!=0)return -1;
 const char*s=path;while(*s=='/')s++;while(*s){char part[256];size_t n=0;while(s[n]&&s[n]!='/'){if(n>=255)return -1;part[n]=s[n];n++;}part[n]=0;s+=n;while(*s=='/')s++;if(!n)break;if(n==1&&part[0]=='.')continue;if(n==2&&part[0]=='.'&&part[1]=='.'){uint32_t parent;if(dir_find(f,&cur,"..",&parent)!=0||inode_read(f,parent,&cur)!=0)return -1;ino=parent;continue;}uint32_t child;if(dir_find(f,&cur,part,&child)!=0||inode_read(f,child,&cur)!=0)return -1;ino=child;}
 *out=cur;if(number)*number=ino;return 0;
}
int64_t dnl_ext2_read(dnl_ext2_fs_t*f,const dnl_ext2_inode_t*in,uint64_t off,void*buffer,size_t count){
 if(!f||!f->mounted||!in||(!buffer&&count)||(in->mode&EXT2_S_IFMT)==EXT2_S_IFDIR)return -1;if(off>=in->size)return 0;if(count>in->size-off)count=(size_t)(in->size-off);
 uint8_t*d=buffer;size_t done=0;while(done<count){uint64_t pos=off+done;uint32_t logical=(uint32_t)(pos/f->block_size),within=(uint32_t)(pos%f->block_size),phys;if(map_block(f,in,logical,&phys)!=0)return done?(int64_t)done:-1;if(read_block(f,phys,dir_io)!=0)return done?(int64_t)done:-1;size_t take=f->block_size-within;if(take>count-done)take=count-done;for(size_t i=0;i<take;i++)d[done+i]=dir_io[within+i];done+=take;}return (int64_t)done;
}

int dnl_ext2_writable(dnl_ext2_fs_t*f){
 return f&&f->mounted&&f->device&&!(f->device->flags&DNL_BLOCK_READ_ONLY)&&f->device->ops&&f->device->ops->write;
}
/* ext2 keeps permission/type bits in the inode's 16-bit mode field. This
 * low-level helper writes that field; ownership/authorization belongs in VFS. */
/* Unlink a regular file with exactly one directory link. The VFS rejects
 * unlink while an open description references this inode, avoiding a
 * dangling inode until deferred-delete accounting is implemented. */
int dnl_ext2_unlink(dnl_ext2_fs_t*f,const char*path){
 if(!dnl_ext2_writable(f)||!path||path[0]!='/')return -30;
 size_t len=0;while(path[len]){if(++len>255u)return -36;}
 char parent_path_buf[256],name[256];size_t split=len;while(split&&path[split-1]!='/')split--;
 size_t nl=len-split;if(!nl||nl>DNL_EXT2_NAME_MAX)return -22;
 for(size_t i=0;i<nl;i++)name[i]=path[split+i];name[nl]=0;
 if(split<=1){parent_path_buf[0]='/';parent_path_buf[1]=0;}
 else{for(size_t i=0;i<split-1;i++)parent_path_buf[i]=path[i];parent_path_buf[split-1]=0;}
 dnl_ext2_inode_t parent,in;uint32_t parent_ino,ino;
 if(dnl_ext2_lookup(f,parent_path_buf,&parent,&parent_ino)!=0||
    (parent.mode&EXT2_S_IFMT)!=0x4000u||
    dir_find(f,&parent,name,&ino)!=0||inode_read(f,ino,&in)!=0)return -2;
 if((in.mode&EXT2_S_IFMT)!=0x8000u||in.links!=1u)return -21;
 if(in.block[13]||in.block[14])return -95;
 if(dir_remove(f,&parent,parent_ino,name,ino)!=0)return -5;
 if(dnl_ext2_truncate(f,&in,ino,0u)!=0)return -5;
 in.links=0;in.dtime=1u;
 if(inode_store(f,ino,&in)!=0)return -5;
 if(free_inode(f,ino)!=0)return -5;
 return dnl_block_flush(f->device)==0?0:-5;
}

int dnl_ext2_chmod(dnl_ext2_fs_t*f,uint32_t ino,uint16_t mode){
 if(!dnl_ext2_writable(f))return -30;
 uint64_t off;int r=inode_location(f,ino,&off);if(r)return r;
 uint8_t raw[2]={(uint8_t)mode,(uint8_t)(mode>>8)};
 r=write_bytes(f,off,raw,sizeof(raw));if(r)return r;
 return dnl_block_flush(f->device)==0?0:-5;
}
/* Write file data, allocating direct/single-indirect blocks as needed.
 * This extends regular files at EOF and supports sparse offsets by allocating
 * and zero-filling the intervening blocks. */
int64_t dnl_ext2_write(dnl_ext2_fs_t*f,dnl_ext2_inode_t*in,uint32_t ino,uint64_t off,const void*buffer,size_t count){
 if(!dnl_ext2_writable(f))return -30;
 if(!in||(!buffer&&count)||(in->mode&EXT2_S_IFMT)!=0x8000u)return -22;
 if(off>0xffffffffu||count>0xffffffffu-off)return -27;
 if(!count)return 0;
 uint64_t end=off+count;
 if(end>0xffffffffu)return -27;
 /* Zero any gap between the previous EOF and the new write position. */
 uint64_t cursor=in->size;
 while(cursor<off){
  uint32_t logical=(uint32_t)(cursor/f->block_size),within=(uint32_t)(cursor%f->block_size),phys;
  int r=map_block_alloc(f,in,ino,logical,&phys);if(r)return r;
  if(read_block(f,phys,dir_io)!=0)return -5;
  size_t n=f->block_size-within;if(n>off-cursor)n=(size_t)(off-cursor);
  for(size_t i=0;i<n;i++)dir_io[within+i]=0;
  if(write_bytes(f,(uint64_t)phys*f->block_size,dir_io,f->block_size)!=0)return -5;
  cursor+=n;
 }
 const uint8_t*s=buffer;size_t done=0;
 while(done<count){
  uint64_t pos=off+done;uint32_t logical=(uint32_t)(pos/f->block_size);
  uint32_t within=(uint32_t)(pos%f->block_size),phys;
  int r=map_block_alloc(f,in,ino,logical,&phys);if(r)return done?(int64_t)done:r;
  if(read_block(f,phys,dir_io)!=0)return done?(int64_t)done:-5;
  size_t take=f->block_size-within;if(take>count-done)take=count-done;
  for(size_t i=0;i<take;i++)dir_io[within+i]=s[done+i];
  if(write_bytes(f,(uint64_t)phys*f->block_size,dir_io,f->block_size)!=0)return done?(int64_t)done:-5;
  done+=take;
 }
 if(end>in->size)in->size=(uint32_t)end;
 /* Timestamp updates are deferred until the kernel exposes a wall-clock API. */
 if(inode_store(f,ino,in)!=0)return done?(int64_t)done:-5;
 if(dnl_block_flush(f->device)!=0)return done?(int64_t)done:-5;
 return (int64_t)done;
}
