#ifndef DNL_FS_EXT2_H
#define DNL_FS_EXT2_H

#include "fs/block.h"
#include <stddef.h>
#include <stdint.h>

#define DNL_EXT2_NAME_MAX 255u

#define DNL_EXT2_FT_UNKNOWN 0u
#define DNL_EXT2_FT_REG_FILE 1u
#define DNL_EXT2_FT_DIR 2u
#define DNL_EXT2_FT_CHRDEV 3u
#define DNL_EXT2_FT_BLKDEV 4u
#define DNL_EXT2_FT_FIFO 5u
#define DNL_EXT2_FT_SOCK 6u
#define DNL_EXT2_FT_SYMLINK 7u

typedef struct {
    dnl_block_device_t *device;
    uint32_t block_size;
    uint32_t inodes_per_group;
    uint32_t blocks_per_group;
    uint32_t inode_size;
    uint32_t groups_count;
    uint32_t blocks_count;
    uint32_t inodes_count;
    uint32_t first_data_block;
    uint32_t feature_compat;
    uint32_t feature_incompat;
    uint32_t feature_ro_compat;
    uint32_t mounted;
    void *fs_private;
} dnl_ext2_fs_t;

typedef struct {
    uint16_t mode;
    uint16_t reserved_pad;
    uint32_t uid;
    uint32_t size;
    uint32_t atime;
    uint32_t ctime;
    uint32_t mtime;
    uint32_t dtime;
    uint32_t gid;
    uint32_t links;
    uint32_t blocks;
    uint32_t flags;
    uint32_t block[15];
    uint32_t generation;
    uint32_t file_acl;
    uint32_t dir_acl;
    uint32_t faddr;
} dnl_ext2_inode_t;

typedef struct {
    uint32_t inode;
    uint32_t next_offset;
    uint8_t file_type;
    uint8_t name_len;
    char name[DNL_EXT2_NAME_MAX + 1u];
} dnl_ext2_dirent_t;

int dnl_ext2_mount(dnl_ext2_fs_t *fs, dnl_block_device_t *device);
int dnl_ext2_umount(dnl_ext2_fs_t *fs);
int dnl_ext2_mkdir(dnl_ext2_fs_t *fs, const char *path, uint16_t mode,
                   uint32_t uid, uint32_t gid, uint32_t *inode_number);
int dnl_ext2_rmdir(dnl_ext2_fs_t *fs, const char *path);
int dnl_ext2_unlink(dnl_ext2_fs_t *fs, const char *path);
int dnl_ext2_create(dnl_ext2_fs_t *fs, const char *path, uint16_t mode,
                    uint32_t uid, uint32_t gid, uint32_t *inode_number);
int dnl_ext2_lookup(dnl_ext2_fs_t *fs, const char *path,
                    dnl_ext2_inode_t *inode, uint32_t *inode_number);
int dnl_ext2_readdir(dnl_ext2_fs_t *fs, const dnl_ext2_inode_t *dir,
                     uint64_t offset, dnl_ext2_dirent_t *out);
int64_t dnl_ext2_read(dnl_ext2_fs_t *fs, const dnl_ext2_inode_t *inode,
                      uint64_t offset, void *buffer, size_t count);
int dnl_ext2_writable(dnl_ext2_fs_t *fs);
int dnl_ext2_chmod(dnl_ext2_fs_t *fs, uint32_t inode_number, uint16_t mode);
int dnl_ext2_truncate(dnl_ext2_fs_t *fs, dnl_ext2_inode_t *inode,
                      uint32_t inode_number, uint32_t size);
int64_t dnl_ext2_write(dnl_ext2_fs_t *fs, dnl_ext2_inode_t *inode,
                       uint32_t inode_number, uint64_t offset,
                       const void *buffer, size_t count);

#endif
