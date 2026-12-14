#ifndef DNL_FS_EXT2_H
#define DNL_FS_EXT2_H
#include "fs/block.h"
#include <stddef.h>
#include <stdint.h>
#define DNL_EXT2_NAME_MAX 255u
typedef struct {
 dnl_block_device_t *device;
 uint32_t block_size,inodes_per_group,blocks_per_group,inode_size,groups_count;
 uint32_t blocks_count,inodes_count;
 uint32_t first_data_block,feature_compat,feature_incompat,feature_ro_compat;
 uint32_t mounted;
} dnl_ext2_fs_t;
typedef struct {
 uint16_t mode,uid;
 uint32_t size,atime,ctime,mtime,dtime,gid,links,blocks,flags;
 uint32_t block[15];
 uint32_t generation,file_acl,dir_acl,faddr;
} dnl_ext2_inode_t;
int dnl_ext2_mount(dnl_ext2_fs_t *fs,dnl_block_device_t *device);
int dnl_ext2_mkdir(dnl_ext2_fs_t *fs,const char *path,uint16_t mode,uint32_t uid,uint32_t gid,uint32_t *inode_number);
int dnl_ext2_rmdir(dnl_ext2_fs_t *fs,const char *path);
int dnl_ext2_unlink(dnl_ext2_fs_t *fs,const char *path);
int dnl_ext2_create(dnl_ext2_fs_t *fs,const char *path,uint16_t mode,uint32_t uid,uint32_t gid,uint32_t *inode_number);
int dnl_ext2_lookup(dnl_ext2_fs_t *fs,const char *path,dnl_ext2_inode_t *inode,uint32_t *inode_number);
int64_t dnl_ext2_read(dnl_ext2_fs_t *fs,const dnl_ext2_inode_t *inode,uint64_t offset,void *buffer,size_t count);
int dnl_ext2_writable(dnl_ext2_fs_t *fs);
int dnl_ext2_chmod(dnl_ext2_fs_t *fs,uint32_t inode_number,uint16_t mode);
int dnl_ext2_truncate(dnl_ext2_fs_t *fs,dnl_ext2_inode_t *inode,uint32_t inode_number,uint32_t size);
int64_t dnl_ext2_write(dnl_ext2_fs_t *fs,dnl_ext2_inode_t *inode,uint32_t inode_number,uint64_t offset,const void *buffer,size_t count);
#endif
