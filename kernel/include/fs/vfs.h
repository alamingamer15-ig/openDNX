#ifndef DNL_FS_VFS_H
#define DNL_FS_VFS_H
#include <stddef.h>
#include <stdint.h>
#include "fs/ext2.h"
#define DNL_VFS_O_RDONLY 0 /* Access mode occupies the low two flag bits. */
#define DNL_VFS_O_WRONLY 1
#define DNL_VFS_O_RDWR 2
#define DNL_VFS_O_CREAT 0x40
#define DNL_VFS_O_EXCL 0x80
#define DNL_VFS_O_TRUNC 0x200
#define DNL_VFS_O_APPEND 0x400
#define DNL_VFS_O_DIRECTORY 0x10000
#define DNL_VFS_O_NONBLOCK 0x800
#define DNL_VFS_O_CLOEXEC 0x80000
typedef struct {
 uint64_t st_dev, st_ino, st_nlink;
 uint32_t st_mode, st_uid, st_gid, __pad0;
 uint64_t st_rdev;
 int64_t st_size, st_blksize, st_blocks;
 int64_t st_atime; uint64_t st_atime_nsec;
 int64_t st_mtime; uint64_t st_mtime_nsec;
 int64_t st_ctime; uint64_t st_ctime_nsec;
 int64_t __reserved[3];
} dnl_linux_stat_t;
/* Initialize the in-memory namespace and descriptor tables. */
int dnl_vfs_init(void);
/* Attach an already-mounted ext2 volume at the VFS root lookup path. */
int dnl_vfs_mount_ext2(dnl_ext2_fs_t *filesystem);
int dnl_vfs_process_init(uint64_t pid);
int dnl_vfs_process_set_credentials(uint64_t pid,uint32_t uid,uint32_t gid);
void dnl_vfs_process_close_all(uint64_t pid);
void dnl_vfs_close_on_exec(uint64_t pid);
int dnl_vfs_self_test(void);
int64_t dnl_vfs_open(uint64_t pid,const char *path,uint32_t flags,uint32_t mode);
/* dirfd is a directory descriptor, or -100 (AT_FDCWD) for the process cwd. */
int64_t dnl_vfs_openat(uint64_t pid,int dirfd,const char *path,uint32_t flags,uint32_t mode);
int dnl_vfs_pipe2(uint64_t pid,uint32_t flags,int descriptors[2]);
int dnl_vfs_process_clone(uint64_t parent_pid,uint64_t child_pid);
int dnl_vfs_close(uint64_t pid,int fd);
int64_t dnl_vfs_ioctl(uint64_t pid,int fd,uint32_t command,void *argument);
int dnl_vfs_dup(uint64_t pid,int oldfd);
int dnl_vfs_dup2(uint64_t pid,int oldfd,int newfd);
int dnl_vfs_dup3(uint64_t pid,int oldfd,int newfd,uint32_t flags);
int64_t dnl_vfs_fcntl(uint64_t pid,int fd,int cmd,uint64_t arg);
int64_t dnl_vfs_read(uint64_t pid,int fd,void *buffer,size_t count);
int64_t dnl_vfs_write(uint64_t pid,int fd,const void *buffer,size_t count);
int64_t dnl_vfs_pread(uint64_t pid,int fd,void *buffer,size_t count,uint64_t offset);
int64_t dnl_vfs_pwrite(uint64_t pid,int fd,const void *buffer,size_t count,uint64_t offset);
int64_t dnl_vfs_lseek(uint64_t pid,int fd,int64_t offset,int whence);
int dnl_vfs_fstat(uint64_t pid,int fd,dnl_linux_stat_t *status);
int dnl_vfs_stat(uint64_t pid,const char *path,dnl_linux_stat_t *status);
int dnl_vfs_getcwd(uint64_t pid,char *buffer,size_t capacity);
int dnl_vfs_chdir(uint64_t pid,const char *path);
int dnl_vfs_statat(uint64_t pid,int dirfd,const char *path,uint32_t flags,dnl_linux_stat_t *status);
/* chmod family preserves inode type bits and enforces owner/root authorization. */
int dnl_vfs_chmod(uint64_t pid,const char *path,uint32_t mode);
int dnl_vfs_fchmod(uint64_t pid,int fd,uint32_t mode);
int dnl_vfs_fchmodat(uint64_t pid,int dirfd,const char *path,uint32_t mode,uint32_t flags);
uint32_t dnl_vfs_umask(uint64_t pid,uint32_t mask);
int64_t dnl_vfs_getdents64(uint64_t pid,int fd,void *buffer,size_t count);
int dnl_vfs_mkdir(uint64_t pid,const char *path,uint32_t mode);
int dnl_vfs_unlink(uint64_t pid,const char *path);
int dnl_vfs_rmdir(uint64_t pid,const char *path);
#endif
