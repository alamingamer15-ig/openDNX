#include "arch/x86_64/syscall.h"
#include "abi/linux_x86_64_syscalls.h"
#include "mm/uaccess.h"
#include "mm/vmm.h"
#include "mm/pmm.h"
#include "proc/process.h"
#include "proc/thread.h"
#include "sched/task.h"
#include "arch/x86_64/pit.h"
#include "fs/vfs.h"
#include "mm/heap.h"
#include "modules/kmod.h"
#include "drivers/serial/uart16550.h"
#include "sync/wait_queue.h"

#define LINUX_MAX_RW_COUNT 0x7ffff000ull
#define LINUX_EXEC_IMAGE_MAX (16u * 1024u * 1024u)

static int32_t console_foreground_pgid;

static void console_write(const char *data, size_t length) {
    for (size_t i = 0; i < length; ++i) {
        if (data[i] == '\n')
            (void)dnl_uart16550_putc('\r');
        (void)dnl_uart16550_putc((uint8_t)data[i]);
    }
}

static int copy_user_path(const dnl_address_space_t *space,uint64_t addr,char *path,size_t cap){if(!space||!addr||!path||cap<2)return -14;for(size_t i=0;i<cap;i++){if(addr>UINT64_MAX-i||copy_from_user(space,&path[i],addr+i,1))return -14;if(!path[i])return 0;}path[cap-1]=0;return -36;}
static int64_t linux_sys_write(uint64_t fd,uint64_t user,uint64_t count){if(!count)return 0;if(count>LINUX_MAX_RW_COUNT)count=LINUX_MAX_RW_COUNT;dnl_address_space_t *s=process_get_address_space(process_current_pid());if(!s||user>UINT64_MAX-count||vmm_user_range_valid(s,user,count,0))return -14;char buf[128];uint64_t done=0;while(done<count){size_t n=(size_t)(count-done);if(n>sizeof(buf))n=sizeof(buf);if(copy_from_user(s,buf,user+done,n))return done?(int64_t)done:-14;if(fd==1||fd==2)console_write(buf,n);else{if(fd<3||fd>=32)return done?(int64_t)done:-9;int64_t r=dnl_vfs_write(process_current_pid(),(int)fd,buf,n);if(r<0)return done?(int64_t)done:r;if(!r)break;n=(size_t)r;}done+=n;}return (int64_t)done;}
static int64_t linux_sys_read(uint64_t fd,uint64_t user,uint64_t count){if(!count)return 0;if(count>LINUX_MAX_RW_COUNT)count=LINUX_MAX_RW_COUNT;dnl_address_space_t *s=process_get_address_space(process_current_pid());if(!s||user>UINT64_MAX-count||vmm_user_range_valid(s,user,count,1))return -14;char buf[128];uint64_t done=0;if(fd==0){while(done<count){uint8_t c;int ready;do{ready=dnl_uart16550_try_getc(&c);if(ready<0)return done?(int64_t)done:-5;if(!ready)__asm__ volatile("pause");}while(!ready);if(c=='\r')c='\n';if(copy_to_user(s,user+done,&c,1))return done?(int64_t)done:-14;done++;if(c=='\n')break;}return (int64_t)done;}if(fd<3||fd>=32)return -9;while(done<count){size_t n=(size_t)(count-done);if(n>sizeof(buf))n=sizeof(buf);int64_t r=dnl_vfs_read(process_current_pid(),(int)fd,buf,n);if(r<0)return done?(int64_t)done:r;if(!r)break;if(copy_to_user(s,user+done,buf,(size_t)r))return done?(int64_t)done:-14;done+=(uint64_t)r;if((size_t)r<n)break;}return (int64_t)done;}
static int64_t linux_sys_open(uint64_t up,uint32_t flags,uint32_t mode){dnl_address_space_t *s=process_get_address_space(process_current_pid());char path[256];int r=copy_user_path(s,up,path,sizeof(path));return r?r:dnl_vfs_open(process_current_pid(),path,flags,mode);}
static int64_t linux_sys_stat(uint64_t up,uint64_t us){dnl_address_space_t *s=process_get_address_space(process_current_pid());char path[256];dnl_linux_stat_t st;int r=copy_user_path(s,up,path,sizeof(path));if(r)return r;r=dnl_vfs_stat(process_current_pid(),path,&st);if(r)return r;return copy_to_user(s,us,&st,sizeof(st))? -14:0;}


#define LINUX_PROT_READ  0x1u
#define LINUX_PROT_WRITE 0x2u
#define LINUX_PROT_EXEC  0x4u
#define LINUX_MAP_SHARED 0x01u
#define LINUX_MAP_PRIVATE 0x02u
#define LINUX_MAP_FIXED 0x10u
#define LINUX_MAP_ANONYMOUS 0x20u

static uint64_t page_align_up(uint64_t value) {
    return (value + DNL_PAGE_SIZE - 1u) & ~(DNL_PAGE_SIZE - 1u);
}

static int64_t linux_sys_mmap(uint64_t hint, uint64_t length,
                              uint64_t prot, uint64_t flags,
                              int64_t fd, uint64_t offset) {
    const uint64_t allowed = LINUX_MAP_PRIVATE | LINUX_MAP_ANONYMOUS |
                             LINUX_MAP_FIXED;
    if (!length || length > DNL_USER_VIRTUAL_LIMIT - DNL_USER_VIRTUAL_BASE ||
        length > UINT64_MAX - (DNL_PAGE_SIZE - 1u) ||
        (prot & ~(LINUX_PROT_READ | LINUX_PROT_WRITE | LINUX_PROT_EXEC)) ||
        ((prot & (LINUX_PROT_WRITE | LINUX_PROT_EXEC)) ==
         (LINUX_PROT_WRITE | LINUX_PROT_EXEC)) ||
        (flags & ~allowed) ||
        (flags & (LINUX_MAP_PRIVATE | LINUX_MAP_SHARED)) != LINUX_MAP_PRIVATE ||
        !(flags & LINUX_MAP_ANONYMOUS) || fd != -1 || offset != 0)
        return -22;
    const uint64_t size = page_align_up(length);
    dnl_address_space_t *space =
        process_get_address_space(process_current_pid());
    if (!space) return -14;
    uint64_t region_flags = DNL_VM_USER | DNL_VM_DEMAND_ZERO;
    if (prot & LINUX_PROT_WRITE) region_flags |= DNL_VM_WRITABLE;
    if (prot & LINUX_PROT_EXEC) region_flags |= DNL_VM_EXECUTABLE;

    uint64_t address = hint & ~(DNL_PAGE_SIZE - 1u);
    const uint64_t ceiling =
        DNL_USER_VIRTUAL_LIMIT - 0x10000ull - 4u * DNL_PAGE_SIZE;
    if (flags & LINUX_MAP_FIXED) {
        if (hint != address || address < DNL_USER_VIRTUAL_BASE ||
            size > ceiling - address)
            return -22;
        for (uint32_t i = 0; i < space->region_count; ++i)
            if (address < space->regions[i].end &&
                address + size > space->regions[i].start)
                return -22;
    } else {
        if (address < DNL_USER_VIRTUAL_BASE || address > ceiling ||
            size > ceiling - address)
            address = DNL_USER_VIRTUAL_BASE;
        for (;;) {
            int moved = 0;
            if (size > ceiling - address) return -12;
            for (uint32_t i = 0; i < space->region_count; ++i) {
                const dnl_vm_region_t *r = &space->regions[i];
                if (address < r->end && address + size > r->start) {
                    address = page_align_up(r->end);
                    moved = 1;
                    break;
                }
            }
            if (!moved) break;
        }
    }
    if (vmm_address_space_add_region(space, address, size, region_flags) != 0)
        return -12;
    return (int64_t)address;
}

static int64_t linux_sys_munmap(uint64_t address, uint64_t length) {
    if (!length || (address & (DNL_PAGE_SIZE - 1u)) ||
        length > UINT64_MAX - (DNL_PAGE_SIZE - 1u))
        return -22;
    const uint64_t size = page_align_up(length);
    if (address < DNL_USER_VIRTUAL_BASE ||
        size > DNL_USER_VIRTUAL_LIMIT - address)
        return -22;
    dnl_address_space_t *space =
        process_get_address_space(process_current_pid());
    if (!space) return -14;
    return vmm_address_space_remove_region(space, address, size) == 0 ? 0 : -22;
}

static int64_t linux_sys_mprotect(uint64_t address, uint64_t length,
                                  uint64_t prot) {
    if (!length || (address & (DNL_PAGE_SIZE - 1u)) ||
        length > UINT64_MAX - (DNL_PAGE_SIZE - 1u) ||
        (prot & ~(LINUX_PROT_READ | LINUX_PROT_WRITE | LINUX_PROT_EXEC)) ||
        ((prot & (LINUX_PROT_WRITE | LINUX_PROT_EXEC)) ==
         (LINUX_PROT_WRITE | LINUX_PROT_EXEC)) || prot == 0)
        return -22;
    const uint64_t size = page_align_up(length);
    if (address < DNL_USER_VIRTUAL_BASE ||
        size > DNL_USER_VIRTUAL_LIMIT - address)
        return -12;
    uint64_t flags = 0;
    if (prot & LINUX_PROT_WRITE) flags |= DNL_VM_WRITABLE;
    if (prot & LINUX_PROT_EXEC) flags |= DNL_VM_EXECUTABLE;
    dnl_address_space_t *space =
        process_get_address_space(process_current_pid());
    if (!space) return -14;
    return vmm_address_space_protect_region(space, address, size, flags) == 0
        ? 0 : -12;
}


static int64_t linux_sys_openat(uint64_t dirfd,uint64_t user_path,
                                uint32_t flags,uint32_t mode) {
    dnl_address_space_t *space=process_get_address_space(process_current_pid());
    char path[256];int r=copy_user_path(space,user_path,path,sizeof(path));
    if(r)return r;
    return dnl_vfs_openat(process_current_pid(),(int)dirfd,path,flags,mode);
}
static int64_t linux_sys_pipe2(uint64_t user_fds,uint32_t flags) {
    dnl_address_space_t *space=process_get_address_space(process_current_pid());
    if(!space)return -14;
    int descriptors[2];
    int r=dnl_vfs_pipe2(process_current_pid(),flags,descriptors);
    if(r)return r;
    if(copy_to_user(space,user_fds,descriptors,sizeof(descriptors))!=0){
        (void)dnl_vfs_close(process_current_pid(),descriptors[0]);
        (void)dnl_vfs_close(process_current_pid(),descriptors[1]);
        return -14;
    }
    return 0;
}

#define LINUX_AT_FDCWD (-100)
static int64_t linux_sys_chmod(uint64_t user_path,uint32_t mode){
 dnl_address_space_t *space=process_get_address_space(process_current_pid());char path[256];
 int r=copy_user_path(space,user_path,path,sizeof(path));return r?r:dnl_vfs_chmod(process_current_pid(),path,mode);
}
static int64_t linux_sys_fchmod(uint64_t fd,uint32_t mode){
 return dnl_vfs_fchmod(process_current_pid(),(int)fd,mode);
}
static int64_t linux_sys_umask(uint32_t mask){
 return (int64_t)dnl_vfs_umask(process_current_pid(),mask);
}
static int64_t linux_sys_fchmodat(uint64_t dirfd,uint64_t user_path,uint32_t mode,uint32_t flags){
 dnl_address_space_t *space=process_get_address_space(process_current_pid());char path[256];
 int r=copy_user_path(space,user_path,path,sizeof(path));if(r)return r;
 return dnl_vfs_fchmodat(process_current_pid(),(int)dirfd,path,mode,flags);
}
static int64_t linux_sys_newfstatat(uint64_t dirfd,uint64_t user_path,uint64_t user_stat,uint32_t flags){
 dnl_address_space_t *space=process_get_address_space(process_current_pid());if(!space)return -14;
 char path[256];dnl_linux_stat_t status;int r=copy_user_path(space,user_path,path,sizeof(path));if(r)return r;
 r=dnl_vfs_statat(process_current_pid(),(int)dirfd,path,flags,&status);if(r)return r;
 return copy_to_user(space,user_stat,&status,sizeof(status))?-14:0;
}

typedef struct { uint64_t current, maximum; } linux_rlimit_t;
#define LINUX_RLIMIT_STACK  3u
#define LINUX_RLIMIT_NOFILE 7u
#define DNL_PROCESS_FD_LIMIT 32ull

static int64_t linux_sys_access(uint64_t user_path, uint64_t mode) {
    if (mode & ~7ull) return -22;
    dnl_address_space_t *space = process_get_address_space(process_current_pid());
    if (!space) return -14;
    char path[256];
    dnl_linux_stat_t status;
    int result = copy_user_path(space, user_path, path, sizeof(path));
    if (result) return result;
    result = dnl_vfs_stat(process_current_pid(), path, &status);
    if (result) return result;
    /* Current tasks run as uid/gid 0. Root bypasses read/write checks,
       but Linux still requires an execute bit for X_OK. */
    if ((mode & 1u) && !(status.st_mode & 0111u)) return -13;
    return 0;
}

static int64_t linux_sys_getrlimit(uint64_t resource, uint64_t user_limit) {
    dnl_address_space_t *space = process_get_address_space(process_current_pid());
    if (!space) return -14;
    linux_rlimit_t limit;
    if (resource == LINUX_RLIMIT_NOFILE) {
        limit.current = DNL_PROCESS_FD_LIMIT;
        limit.maximum = DNL_PROCESS_FD_LIMIT;
    } else if (resource == LINUX_RLIMIT_STACK) {
        limit.current = 4u * DNL_PAGE_SIZE;
        limit.maximum = 4u * DNL_PAGE_SIZE;
    } else {
        return -22;
    }
    return copy_to_user(space, user_limit, &limit, sizeof(limit)) == 0 ? 0 : -14;
}

static int64_t linux_sys_prlimit64(uint64_t pid, uint64_t resource,
                                   uint64_t user_new, uint64_t user_old) {
    if (pid != 0 && pid != process_current_pid()) return -3;
    /* Changing limits is intentionally unsupported until per-process
       resource-limit state exists. Read-only queries share getrlimit(). */
    if (user_new) return -1;
    if (!user_old) return 0;
    return linux_sys_getrlimit(resource, user_old);
}

static int64_t linux_sys_fstat(uint64_t fd,uint64_t us){dnl_address_space_t *s=process_get_address_space(process_current_pid());dnl_linux_stat_t st;if(!s)return -14;int r=dnl_vfs_fstat(process_current_pid(),(int)fd,&st);if(r)return r;return copy_to_user(s,us,&st,sizeof(st))?-14:0;}
static int64_t linux_sys_getdents(uint64_t fd,uint64_t ub,uint64_t count){dnl_address_space_t *s=process_get_address_space(process_current_pid());if(!s||count>4096||ub>UINT64_MAX-count||vmm_user_range_valid(s,ub,count,1))return -14;uint8_t buf[512];uint64_t done=0;while(done<count){size_t n=(size_t)(count-done);if(n>sizeof(buf))n=sizeof(buf);int64_t r=dnl_vfs_getdents64(process_current_pid(),(int)fd,buf,n);if(r<0)return done?(int64_t)done:r;if(!r)break;if(copy_to_user(s,ub+done,buf,(size_t)r))return done?(int64_t)done:-14;done+=(uint64_t)r;if((size_t)r<n)break;}return (int64_t)done;}
static int64_t linux_sys_path(uint64_t up,uint32_t mode,uint32_t op){dnl_address_space_t *s=process_get_address_space(process_current_pid());char path[256];int r=copy_user_path(s,up,path,sizeof(path));if(r)return r;uint64_t pid=process_current_pid();if(op==0)return dnl_vfs_mkdir(pid,path,mode);if(op==1)return dnl_vfs_rmdir(pid,path);if(op==2)return dnl_vfs_unlink(pid,path);return -38;}


#define LINUX_UTS_FIELD_LEN 65u
typedef struct {
    char sysname[LINUX_UTS_FIELD_LEN], nodename[LINUX_UTS_FIELD_LEN];
    char release[LINUX_UTS_FIELD_LEN], version[LINUX_UTS_FIELD_LEN];
    char machine[LINUX_UTS_FIELD_LEN], domainname[LINUX_UTS_FIELD_LEN];
} linux_utsname_t;
typedef struct { int64_t tv_sec; int64_t tv_nsec; } linux_timespec_t;
static int64_t linux_sys_getppid(void) {
    return (int64_t)process_get_parent_pid(process_current_pid());
}
static int64_t linux_sys_gettid(void) { return (int64_t)process_current_tid(); }
/* DNX currently creates every userspace process with root credentials.
 * Until per-process credentials and set*id operations exist, these Linux
 * identity queries consistently report that initial credential set.
 */
static int64_t linux_sys_getuid(void) { return 0; }
static int64_t linux_sys_getgid(void) { return 0; }
static int64_t linux_sys_geteuid(void) { return 0; }
static int64_t linux_sys_getegid(void) { return 0; }
static int64_t linux_sys_uname(uint64_t user_name) {
    static const linux_utsname_t name = {
        "Linux", "def-not-linux", "7.2.0-dnl", "#1 SMP", "x86_64", "(none)"
    };
    dnl_address_space_t *space = process_get_address_space(process_current_pid());
    if (!space || copy_to_user(space, user_name, &name, sizeof(name)) != 0)
        return -14;
    return 0;
}
static int64_t linux_sys_getcpu(uint64_t user_cpu, uint64_t user_node) {
    dnl_address_space_t *space = process_get_address_space(process_current_pid());
    if (!space) return -14;
    const uint32_t cpu = scheduler_current_cpu_id(), node = 0;
    if (user_cpu && copy_to_user(space, user_cpu, &cpu, sizeof(cpu)) != 0)
        return -14;
    if (user_node && copy_to_user(space, user_node, &node, sizeof(node)) != 0)
        return -14;
    return 0;
}
static int64_t linux_sys_clock_gettime(int64_t clock_id, uint64_t user_timespec) {
    if (clock_id != 0 && clock_id != 1 && clock_id != 4) return -22;
    dnl_address_space_t *space = process_get_address_space(process_current_pid());
    if (!space) return -14;
    const uint64_t ticks = scheduler_ticks();
    const linux_timespec_t value = {
        (int64_t)(ticks / PIT_FREQUENCY),
        (int64_t)((ticks % PIT_FREQUENCY) * (1000000000ull / PIT_FREQUENCY))
    };
    return copy_to_user(space, user_timespec, &value, sizeof(value)) == 0 ? 0 : -14;
}
static int64_t linux_sys_nanosleep(uint64_t user_request, uint64_t user_remaining) {
    (void)user_remaining;
    dnl_address_space_t *space = process_get_address_space(process_current_pid());
    if (!space) return -14;
    linux_timespec_t request;
    if (copy_from_user(space, &request, user_request, sizeof(request)) != 0)
        return -14;
    if (request.tv_sec < 0 || request.tv_nsec < 0 ||
        request.tv_nsec >= 1000000000ll) return -22;
    const uint64_t seconds = (uint64_t)request.tv_sec;
    if (seconds > UINT64_MAX / PIT_FREQUENCY) return -22;
    uint64_t ticks = seconds * PIT_FREQUENCY;
    const uint64_t fractional =
        ((uint64_t)request.tv_nsec * PIT_FREQUENCY + 999999999ull) / 1000000000ull;
    if (ticks > UINT64_MAX - fractional) return -22;
    ticks += fractional;
    if (!ticks && (request.tv_sec || request.tv_nsec)) ticks = 1;
    if (!ticks) return 0;
    return scheduler_sleep_ticks(ticks) == 0 ? 0 : -4;
}

#define LINUX_MODULE_PARAMS_MAX 256u

static int copy_module_parameters(dnl_address_space_t *space,
                                  uint64_t user_parameters,
                                  char output[LINUX_MODULE_PARAMS_MAX]) {
    if (!space || !output) return -14;
    if (!user_parameters) {
        output[0] = '\0';
        return 0;
    }
    if (user_parameters > UINT64_MAX - LINUX_MODULE_PARAMS_MAX)
        return -14;
    for (size_t i = 0; i < LINUX_MODULE_PARAMS_MAX; ++i) {
        if (copy_from_user(space, &output[i], user_parameters + i, 1u) != 0)
            return -14;
        if (!output[i]) return 0;
    }
    output[LINUX_MODULE_PARAMS_MAX - 1u] = '\0';
    return -7; /* -E2BIG */
}

static int64_t linux_sys_init_module(uint64_t user_image,
                                      uint64_t image_size,
                                      uint64_t user_parameters) {
    if (!user_image || !image_size || image_size > 512u * 1024u)
        return -22;
    dnl_address_space_t *space =
        process_get_address_space(process_current_pid());
    if (!space || user_image > UINT64_MAX - image_size ||
        vmm_user_range_valid(space, user_image, image_size, 0))
        return -14;
    char parameters[LINUX_MODULE_PARAMS_MAX];
    const int parameter_result =
        copy_module_parameters(space, user_parameters, parameters);
    if (parameter_result) return parameter_result;
    void *image = kmalloc((size_t)image_size);
    if (!image)
        return -12;
    if (copy_from_user(space, image, user_image, (size_t)image_size)) {
        (void)kfree(image);
        return -14;
    }
    const int result = dnl_kmod_load_with_params(image, (size_t)image_size,
                                                   parameters, 0, 0);
    (void)kfree(image);
    return result == 0 ? 0 : -8; /* -ENOEXEC */
}

#define LINUX_MODULE_IMAGE_MAX (512u * 1024u)
#define LINUX_S_IFMT  0170000u
#define LINUX_S_IFREG 0100000u

/*
 * finit_module(2): read a relocatable image from an already-open VFS file.
 * The descriptor offset is restored on every exit path. The current RAM VFS
 * has a 4 KiB per-file limit, so larger images require the future disk VFS.
 */
static int64_t linux_sys_finit_module(uint64_t fd, uint64_t user_parameters,
                                     uint32_t flags) {
    if (fd >= 32u)
        return -9;
    if (flags != 0)
        return -22;

    dnl_address_space_t *space =
        process_get_address_space(process_current_pid());
    if (!space)
        return -14;

    char parameters[LINUX_MODULE_PARAMS_MAX];
    const int parameter_result =
        copy_module_parameters(space, user_parameters, parameters);
    if (parameter_result) return parameter_result;

    const uint64_t pid = process_current_pid();
    dnl_linux_stat_t status;
    int result = dnl_vfs_fstat(pid, (int)fd, &status);
    if (result)
        return result;
    if ((status.st_mode & LINUX_S_IFMT) != LINUX_S_IFREG ||
        status.st_size <= 0 ||
        (uint64_t)status.st_size > LINUX_MODULE_IMAGE_MAX)
        return -22;

    const int64_t original_offset =
        dnl_vfs_lseek(pid, (int)fd, 0, 1);
    if (original_offset < 0)
        return original_offset;

    result = (int)dnl_vfs_lseek(pid, (int)fd, 0, 0);
    if (result < 0)
        return result;

    const size_t image_size = (size_t)status.st_size;
    void *image = kmalloc(image_size);
    if (!image) {
        (void)dnl_vfs_lseek(pid, (int)fd, original_offset, 0);
        return -12;
    }

    size_t done = 0;
    result = 0;
    while (done < image_size) {
        int64_t n = dnl_vfs_read(pid, (int)fd,
                                 (uint8_t *)image + done,
                                 image_size - done);
        if (n < 0) {
            result = (int)n;
            break;
        }
        if (n == 0) {
            result = -5;
            break;
        }
        done += (size_t)n;
    }

    const int64_t restore =
        dnl_vfs_lseek(pid, (int)fd, original_offset, 0);
    if (restore < 0 && result == 0)
        result = (int)restore;
    if (done == image_size && result == 0)
        result = dnl_kmod_load_with_params(image, image_size, parameters, 0, 0) == 0 ? 0 : -8;

    (void)kfree(image);
    return result;
}

static int64_t linux_sys_delete_module(uint64_t user_name, uint64_t flags) {
    if (flags)
        return -22; /* Only flags == 0 is supported. */
    dnl_address_space_t *space =
        process_get_address_space(process_current_pid());
    char name[64];
    const int copied = copy_user_path(space, user_name, name, sizeof(name));
    if (copied)
        return copied;
    dnl_kmod_status_info_t status;
    if (dnl_kmod_find(name, &status) != 0)
        return -2; /* -ENOENT */
    if (status.references)
        return -16; /* -EBUSY */
    return dnl_kmod_unload(name) == 0 ? 0 : -16;
}



static int64_t linux_sys_execve(dnl_x86_64_syscall_frame_t *frame) {
    const uint64_t pid=process_current_pid();
    dnl_address_space_t *space=process_get_address_space(pid);
    if(!space)return -14;
    char path[256];
    int copied=copy_user_path(space,frame->rdi,path,sizeof(path));
    if(copied)return copied;
    int64_t fd=dnl_vfs_open(pid,path,DNL_VFS_O_RDONLY,0);
    if(fd<0)return fd;
    dnl_linux_stat_t st;
    int result=dnl_vfs_fstat(pid,(int)fd,&st);
    if(!result&&!(st.st_mode&0111u))result=-13;
    if(result||st.st_size<=0||(uint64_t)st.st_size>LINUX_EXEC_IMAGE_MAX){
        (void)dnl_vfs_close(pid,(int)fd);
        return result?result:-8;
    }
    size_t size=(size_t)st.st_size;
    uint8_t *image=(uint8_t *)kmalloc(size);
    if(!image){(void)dnl_vfs_close(pid,(int)fd);return -12;}
    size_t done=0;
    while(done<size){
        int64_t n=dnl_vfs_read(pid,(int)fd,image+done,size-done);
        if(n<0){result=(int)n;break;}
        if(!n){result=-8;break;}
        done+=(size_t)n;
    }
    (void)dnl_vfs_close(pid,(int)fd);
    if(done==size){
        dnl_elf64_load_segment_t segments[DNL_ELF64_MAX_LOAD_SEGMENTS];
        uint32_t count=0;uint64_t entry=0;
        result=elf64_parse_image(image,size,segments,&count,&entry);
        if(!result)
            result=process_exec_elf(frame,image,size,segments,count,entry,
                                    frame->rsi,frame->rdx);
    }
    (void)kfree(image);
    return result;
}

static int64_t linux_sys_clone(const dnl_x86_64_syscall_frame_t *frame) {
    if (!frame) return -22;
    const uint64_t flags = frame->rdi;
    /* CLONE_VM | CLONE_SIGHAND | CLONE_THREAD: a shared-address-space
       userspace thread. Other optional clone features remain unsupported. */
    if (flags == (0x100ull | 0x800ull | 0x10000ull)) {
        const uint64_t stack = frame->rsi;
        if (frame->rdx || frame->r10 || frame->r8 ||
            stack < DNL_USER_VIRTUAL_BASE + sizeof(uint64_t) ||
            stack >= DNL_USER_VIRTUAL_LIMIT)
            return -22;
        dnl_address_space_t *space =
            process_get_address_space(process_current_pid());
        if (!space || vmm_user_range_valid(space,stack-sizeof(uint64_t),
                                           sizeof(uint64_t),1) != 0)
            return -14;
        dnl_x86_64_syscall_frame_t child = *frame;
        child.rax = 0;
        child.user_rsp = stack;
        uint64_t tid = 0;
        if (dnl_thread_create_user_context(process_current_pid(),&child,
                DNL_TASK_PRIORITY_NORMAL,&tid) != 0)
            return -11;
        return (int64_t)tid;
    }
    /* Process-style clone is fork with an optional SIGCHLD exit signal. */
    if ((flags != 0 && flags != 17u) || frame->rsi || frame->rdx ||
        frame->r10 || frame->r8)
        return -22;
    return process_fork(frame);
}
static int64_t linux_sys_wait4(int64_t selector,uint64_t user_status,
                               uint64_t options,uint64_t user_usage) {
    if ((options & ~1ull) || user_usage)
        return -22;
    dnl_address_space_t *space =
        process_get_address_space(process_current_pid());
    if (!space) return -14;
    if (user_status &&
        vmm_user_range_valid(space,user_status,sizeof(int),1) != 0)
        return -14;
    for (;;) {
        int status=0;
        int64_t result=process_wait4(process_current_pid(),selector,&status);
        if (result==DNL_PROCESS_WAIT_RUNNING) {
            if (options & 1u) return 0;
            if (scheduler_sleep_ticks(1u)!=0) scheduler_yield();
            continue;
        }
        if (result<0) return result;
        if (user_status && copy_to_user(space,user_status,&status,sizeof(status))!=0)
            return -14;
        return result;
    }
}


/* --- BusyBox hush / static musl ELF64 compatibility syscalls --- */
#define LINUX_ARCH_SET_FS 0x1002u
#define LINUX_ARCH_GET_FS 0x1003u
#define IA32_FS_BASE_MSR  0xC0000100u
#define LINUX_TCGETS      0x5401u
#define LINUX_TIOCGWINSZ  0x5413u

typedef struct {
    uint64_t iov_base;
    uint64_t iov_len;
} linux_iovec_t;

typedef struct {
    uint16_t ws_row;
    uint16_t ws_col;
    uint16_t ws_xpixel;
    uint16_t ws_ypixel;
} linux_winsize_t;

typedef struct {
    uint32_t c_iflag, c_oflag, c_cflag, c_lflag;
    uint8_t c_line;
    uint8_t c_cc[32];
    uint32_t c_ispeed, c_ospeed;
} linux_termios_t;

static void wrmsr_u64(uint32_t msr, uint64_t val) {
    uint32_t lo = (uint32_t)(val & 0xffffffffu);
    uint32_t hi = (uint32_t)(val >> 32);
    __asm__ volatile("wrmsr" : : "c"(msr), "a"(lo), "d"(hi));
}

static uint64_t rdmsr_u64(uint32_t msr) {
    uint32_t lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((uint64_t)hi << 32) | (uint64_t)lo;
}

static int64_t linux_sys_arch_prctl(uint64_t code, uint64_t addr) {
    dnl_address_space_t *s = process_get_address_space(process_current_pid());
    if (code == LINUX_ARCH_SET_FS) {
        /* Canonical lower-half user address check. */
        if (addr >= 0x0000800000000000ull)
            return -22; /* -EINVAL */
        wrmsr_u64(IA32_FS_BASE_MSR, addr);
        return 0;
    }
    if (code == LINUX_ARCH_GET_FS) {
        uint64_t fs = rdmsr_u64(IA32_FS_BASE_MSR);
        if (!s || copy_to_user(s, addr, &fs, sizeof(fs)) != 0)
            return -14; /* -EFAULT */
        return 0;
    }
    return -22; /* -EINVAL */
}

static int64_t linux_sys_writev(uint64_t fd, uint64_t user_iov, uint64_t iovcnt) {
    dnl_address_space_t *s = process_get_address_space(process_current_pid());
    if (!s) return -14;
    if (iovcnt == 0u) return 0;
    if (iovcnt > 1024u) return -22;
    int64_t total = 0;
    for (uint64_t i = 0; i < iovcnt; ++i) {
        linux_iovec_t iov;
        if (user_iov > UINT64_MAX - i * sizeof(iov) ||
            copy_from_user(s, &iov, user_iov + i * sizeof(iov), sizeof(iov)) != 0)
            return total > 0 ? total : -14;
        if (iov.iov_len == 0u) continue;
        int64_t w = linux_sys_write(fd, iov.iov_base, iov.iov_len);
        if (w < 0) return total > 0 ? total : w;
        total += w;
        if ((uint64_t)w < iov.iov_len) break;
    }
    return total;
}

static int64_t linux_sys_readv(uint64_t fd, uint64_t user_iov, uint64_t iovcnt) {
    dnl_address_space_t *s = process_get_address_space(process_current_pid());
    if (!s) return -14;
    if (iovcnt == 0u) return 0;
    if (iovcnt > 1024u) return -22;
    int64_t total = 0;
    for (uint64_t i = 0; i < iovcnt; ++i) {
        linux_iovec_t iov;
        if (user_iov > UINT64_MAX - i * sizeof(iov) ||
            copy_from_user(s, &iov, user_iov + i * sizeof(iov), sizeof(iov)) != 0)
            return total > 0 ? total : -14;
        if (iov.iov_len == 0u) continue;
        int64_t r = linux_sys_read(fd, iov.iov_base, iov.iov_len);
        if (r < 0) return total > 0 ? total : r;
        total += r;
        if ((uint64_t)r < iov.iov_len) break;
    }
    return total;
}

static int64_t linux_sys_ioctl(uint64_t fd, uint64_t req, uint64_t arg) {
    dnl_address_space_t *s = process_get_address_space(process_current_pid());
    if (!s) return -14;
    if (fd >= 3u) {
        /* Linux _IOC encoding: direction in bits 30..31 and size in 16..29.
         * Copy the ioctl payload into kernel memory before dispatch; drivers
         * never receive an unchecked userspace pointer. Nested user pointers
         * are handled by the individual ioctl implementation, not here. */
        uint32_t direction = (uint32_t)((req >> 30) & 3u);
        uint32_t size = (uint32_t)((req >> 16) & 0x3fffu);
        typedef struct {
            uint8_t payload[512];
            uint8_t oob_data[4096];
            uint8_t mtd_data[4096];
            uint8_t mtd_oob[4096];
        } linux_ioctl_workspace_t;
        linux_ioctl_workspace_t *workspace =
            (linux_ioctl_workspace_t *)kmalloc(sizeof(*workspace));
        if (!workspace) return -12; /* -ENOMEM */
        uint8_t *payload = workspace->payload;
        uint8_t *oob_data = workspace->oob_data;
        uint8_t *mtd_data = workspace->mtd_data;
        uint8_t *mtd_oob = workspace->mtd_oob;
#define IOCTL_RETURN(value) do { int64_t ioctl_result_ = (value); \
            (void)kfree(workspace); return ioctl_result_; } while (0)
        if (size > sizeof(workspace->payload)) IOCTL_RETURN(-22);
        if (((req >> 8) & 0xffu) == (uint64_t)'M') {
            uint32_t nr=(uint32_t)(req & 0xffu);
            if ((nr==24u&&size==48u)||(nr==26u&&size==64u)) {
                if(!arg||copy_from_user(s,payload,arg,size)!=0)IOCTL_RETURN(-14);
                uint64_t data_len=*(uint64_t*)(void*)(payload+8);
                uint64_t oob_len=*(uint64_t*)(void*)(payload+16);
                uint64_t data_user=*(uint64_t*)(void*)(payload+24);
                uint64_t oob_user=*(uint64_t*)(void*)(payload+32);
                if(data_len>4096u||oob_len>4096u||
                   (data_len&&!data_user)||(oob_len&&!oob_user)||
                   (!data_user&&!oob_user))IOCTL_RETURN(-22);
                if(nr==24u){
                    if(data_len&&copy_from_user(s,mtd_data,data_user,(size_t)data_len)!=0)IOCTL_RETURN(-14);
                    if(oob_len&&copy_from_user(s,mtd_oob,oob_user,(size_t)oob_len)!=0)IOCTL_RETURN(-14);
                }
                if(data_user)*(uint64_t*)(void*)(payload+24)=(uint64_t)(uintptr_t)mtd_data;
                if(oob_user)*(uint64_t*)(void*)(payload+32)=(uint64_t)(uintptr_t)mtd_oob;
                int64_t result=dnl_vfs_ioctl(process_current_pid(),(int)fd,(uint32_t)req,payload);
                if(result<0)IOCTL_RETURN(result);
                if(nr==26u){
                    if(data_len&&copy_to_user(s,data_user,mtd_data,(size_t)data_len)!=0)IOCTL_RETURN(-14);
                    if(oob_len&&copy_to_user(s,oob_user,mtd_oob,(size_t)oob_len)!=0)IOCTL_RETURN(-14);
                }
                *(uint64_t*)(void*)(payload+24)=data_user;
                *(uint64_t*)(void*)(payload+32)=oob_user;
                if(copy_to_user(s,arg,payload,size)!=0)IOCTL_RETURN(-14);
                IOCTL_RETURN(result);
            }
            if ((nr==3u&&size==8u+sizeof(uintptr_t))||
                (nr==4u&&size==8u+sizeof(uintptr_t))||
                (nr==21u&&size==24u)||(nr==22u&&size==24u)) {
                if (!arg || copy_from_user(s,payload,arg,size)!=0) IOCTL_RETURN(-14);
                uint32_t length, nested_read=(nr==4u||nr==22u);
                uint64_t nested;
                if (nr==3u||nr==4u) {
                    length=*(uint32_t*)(void*)(payload+4);
                    nested=(uint64_t)*(uintptr_t*)(void*)(payload+8);
                    *(uintptr_t*)(void*)(payload+8)=(uintptr_t)oob_data;
                } else {
                    length=*(uint32_t*)(void*)(payload+12);
                    nested=*(uint64_t*)(void*)(payload+16);
                    *(uint64_t*)(void*)(payload+16)=(uint64_t)(uintptr_t)oob_data;
                }
                if (!nested || !length || length>sizeof(workspace->oob_data)) IOCTL_RETURN(-22);
                if (!nested_read && copy_from_user(s,oob_data,nested,length)!=0)
                    IOCTL_RETURN(-14);
                int64_t result=dnl_vfs_ioctl(process_current_pid(),(int)fd,
                                             (uint32_t)req,payload);
                if (result<0) IOCTL_RETURN(result);
                if (nested_read && copy_to_user(s,nested,oob_data,length)!=0)
                    IOCTL_RETURN(-14);
                /* Restore the userspace pointer in the returned ABI struct;
                 * never disclose the temporary kernel-stack address. */
                if (nr==3u||nr==4u)
                    *(uintptr_t*)(void*)(payload+8)=(uintptr_t)nested;
                else
                    *(uint64_t*)(void*)(payload+16)=nested;
                if (copy_to_user(s,arg,payload,size)!=0) IOCTL_RETURN(-14);
                IOCTL_RETURN(result);
            }
        }
        if (size && (direction & 1u)) {
            if (!arg || copy_from_user(s, payload, arg, size) != 0)
                IOCTL_RETURN(-14);
        } else if (size) {
            for (uint32_t i=0;i<size;i++) payload[i]=0;
        }
        int64_t result = dnl_vfs_ioctl(process_current_pid(), (int)fd,
                                       (uint32_t)req, size ? payload : (void *)(uintptr_t)arg);
        if (result < 0) IOCTL_RETURN(result);
        if (size && (direction & 2u) &&
            copy_to_user(s, arg, payload, size) != 0)
            IOCTL_RETURN(-14);
        IOCTL_RETURN(result);
#undef IOCTL_RETURN
    }
    if (fd > 2u) return -9;
    if (req == LINUX_TIOCGWINSZ) {
        linux_winsize_t ws = { 25u, 80u, 0u, 0u };
        return copy_to_user(s, arg, &ws, sizeof(ws)) == 0 ? 0 : -14;
    }
    if (req == LINUX_TCGETS) {
        linux_termios_t tio;
        uint8_t *p = (uint8_t *)&tio;
        for (size_t i = 0; i < sizeof(tio); ++i) p[i] = 0;
        tio.c_iflag = 0x0500u; /* ICRNL | IXON */
        tio.c_oflag = 0x0005u; /* OPOST | ONLCR */
        tio.c_cflag = 0x00bfu; /* B38400 | CS8 | CREAD | HUPCL */
        tio.c_lflag = 0x8a3bu; /* ISIG | ICANON | ECHO | ... */
        tio.c_cc[0] = 3u;  /* VINTR */
        tio.c_cc[2] = 127u;/* VERASE */
        tio.c_cc[4] = 4u;  /* VEOF */
        return copy_to_user(s, arg, &tio, sizeof(tio)) == 0 ? 0 : -14;
    }
    if (req == 0x540fu) { /* TIOCGPGRP */
        int32_t pgid = __atomic_load_n(&console_foreground_pgid, __ATOMIC_ACQUIRE);
        if (!pgid) {
            int32_t current = (int32_t)process_current_pid();
            (void)__atomic_compare_exchange_n(&console_foreground_pgid, &pgid,
                current, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
            pgid = __atomic_load_n(&console_foreground_pgid, __ATOMIC_ACQUIRE);
        }
        return copy_to_user(s, arg, &pgid, sizeof(pgid)) == 0 ? 0 : -14;
    }
    if (req == 0x5410u) { /* TIOCSPGRP */
        int32_t pgid;
        if (copy_from_user(s, &pgid, arg, sizeof(pgid)) != 0) return -14;
        if (pgid <= 0) return -22;
        __atomic_store_n(&console_foreground_pgid, pgid, __ATOMIC_RELEASE);
        return 0;
    }
    return -25; /* -ENOTTY */
}


#undef IOCTL_RETURN
static int64_t linux_sys_getcwd(uint64_t user_buf,uint64_t size){
    const uint64_t pid=process_current_pid();
    dnl_address_space_t *space=process_get_address_space(pid);
    if(!space||!user_buf)return -14;
    char cwd[256];int length=dnl_vfs_getcwd(pid,cwd,sizeof(cwd));
    if(length<0)return length;
    if(size<(uint64_t)length)return -34;
    return copy_to_user(space,user_buf,cwd,(size_t)length)==0?length:-14;
}

static int64_t linux_sys_chdir(uint64_t user_path){
    dnl_address_space_t *space=process_get_address_space(process_current_pid());
    char path[256];int result=copy_user_path(space,user_path,path,sizeof(path));
    if(result)return result;
    return dnl_vfs_chdir(process_current_pid(),path);
}

static int64_t linux_sys_rt_sigaction(int64_t sig, uint64_t act,
                                      uint64_t oldact, uint64_t sigsetsize) {
    dnl_address_space_t *s = process_get_address_space(process_current_pid());
    (void)act;
    if (!s) return -14;
    if (sigsetsize != 8u || sig < 1 || sig > 64) return -22;
    if (oldact) {
        uint8_t zero[32];
        for (size_t i = 0; i < sizeof(zero); ++i) zero[i] = 0;
        if (copy_to_user(s, oldact, zero, sizeof(zero)) != 0) return -14;
    }
    return 0;
}

static int64_t linux_sys_rt_sigprocmask(int64_t how, uint64_t set,
                                        uint64_t oldset, uint64_t sigsetsize) {
    dnl_address_space_t *s = process_get_address_space(process_current_pid());
    (void)how;
    (void)set;
    if (!s) return -14;
    if (sigsetsize != 8u) return -22;
    if (oldset) {
        uint64_t zero = 0u;
        if (copy_to_user(s, oldset, &zero, sizeof(zero)) != 0) return -14;
    }
    return 0;
}


static int64_t linux_sys_time(uint64_t user_tloc) {
    const int64_t secs = (int64_t)(scheduler_ticks() / PIT_FREQUENCY);
    if (user_tloc) {
        dnl_address_space_t *s = process_get_address_space(process_current_pid());
        if (!s || copy_to_user(s, user_tloc, &secs, sizeof(secs)) != 0)
            return -14;
    }
    return secs;
}

static int64_t linux_sys_getrandom(uint64_t user_buf, uint64_t len, uint32_t flags) {
    (void)flags;
    dnl_address_space_t *s = process_get_address_space(process_current_pid());
    if (!s || (len && !user_buf)) return -14;
    if (len > 4096u) len = 4096u;
    uint64_t state = scheduler_ticks() ^ (process_current_pid() * 0x9e3779b97f4a7c15ull) ^ 0x517cc1b727220a95ull;
    uint8_t buf[128];
    uint64_t done = 0;
    while (done < len) {
        size_t chunk = (size_t)(len - done);
        if (chunk > sizeof(buf)) chunk = sizeof(buf);
        for (size_t i = 0; i < chunk; ++i) {
            state ^= state << 13;
            state ^= state >> 7;
            state ^= state << 17;
            buf[i] = (uint8_t)(state & 0xffu);
        }
        if (copy_to_user(s, user_buf + done, buf, chunk) != 0)
            return done ? (int64_t)done : -14;
        done += chunk;
    }
    return (int64_t)done;
}

static int64_t linux_sys_pread64(uint64_t fd,uint64_t user,uint64_t count,int64_t offset){
    if(offset<0||fd<3||fd>=32)return fd<3?-29:-22;
    if(!count)return 0;if(count>LINUX_MAX_RW_COUNT)count=LINUX_MAX_RW_COUNT;
    dnl_address_space_t *space=process_get_address_space(process_current_pid());
    if(!space||user>UINT64_MAX-count||vmm_user_range_valid(space,user,count,1))return -14;
    uint8_t buffer[128];uint64_t done=0,pid=process_current_pid();
    while(done<count){size_t chunk=(size_t)(count-done);if(chunk>sizeof(buffer))chunk=sizeof(buffer);
        int64_t got=dnl_vfs_pread(pid,(int)fd,buffer,chunk,(uint64_t)offset+done);
        if(got<0)return done?(int64_t)done:got;if(!got)break;
        if(copy_to_user(space,user+done,buffer,(size_t)got))return done?(int64_t)done:-14;
        done+=(uint64_t)got;if((size_t)got<chunk)break;
    }
    return (int64_t)done;
}

static int64_t linux_sys_pwrite64(uint64_t fd,uint64_t user,uint64_t count,int64_t offset){
    if(offset<0||fd<3||fd>=32)return fd<3?-29:-22;
    if(!count)return 0;if(count>LINUX_MAX_RW_COUNT)count=LINUX_MAX_RW_COUNT;
    dnl_address_space_t *space=process_get_address_space(process_current_pid());
    if(!space||user>UINT64_MAX-count||vmm_user_range_valid(space,user,count,0))return -14;
    uint8_t buffer[128];uint64_t done=0,pid=process_current_pid();
    while(done<count){size_t chunk=(size_t)(count-done);if(chunk>sizeof(buffer))chunk=sizeof(buffer);
        if(copy_from_user(space,buffer,user+done,chunk))return done?(int64_t)done:-14;
        int64_t wrote=dnl_vfs_pwrite(pid,(int)fd,buffer,chunk,(uint64_t)offset+done);
        if(wrote<0)return done?(int64_t)done:wrote;if(!wrote)break;
        done+=(uint64_t)wrote;if((size_t)wrote<chunk)break;
    }
    return (int64_t)done;
}

#define DNL_FUTEX_TABLE_SIZE 64u
typedef struct {
    uint64_t address_space;
    uint64_t address;
    uint8_t used;
    dnl_wait_queue_t waiters;
} dnl_futex_entry_t;
static dnl_futex_entry_t futex_table[DNL_FUTEX_TABLE_SIZE];
static volatile uint32_t futex_table_lock;

static uint64_t futex_lock(void) {
    uint64_t flags;
    __asm__ volatile("pushfq; popq %0" : "=r"(flags) : : "memory");
    for (;;) {
        while (__atomic_load_n(&futex_table_lock, __ATOMIC_ACQUIRE))
            __asm__ volatile("pause");
        __asm__ volatile("cli" ::: "memory");
        uint32_t expected = 0;
        if (__atomic_compare_exchange_n(&futex_table_lock, &expected, 1u, 0,
                __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
            return flags;
        if (flags & (1ull << 9))
            __asm__ volatile("sti" ::: "memory");
    }
}
static void futex_unlock(uint64_t flags) {
    __atomic_store_n(&futex_table_lock, 0u, __ATOMIC_RELEASE);
    if (flags & (1ull << 9))
        __asm__ volatile("sti" ::: "memory");
}
static dnl_futex_entry_t *futex_find_locked(uint64_t space,uint64_t address,
                                             int create) {
    dnl_futex_entry_t *reusable=0;
    for (uint32_t i=0;i<DNL_FUTEX_TABLE_SIZE;i++) {
        dnl_futex_entry_t *entry=&futex_table[i];
        if (entry->used && entry->address_space==space &&
            entry->address==address)
            return entry;
        if (!entry->used || entry->waiters.count==0u) {
            if (!reusable) reusable=entry;
        }
    }
    if (!create || !reusable) return 0;
    reusable->address_space=space;
    reusable->address=address;
    reusable->used=1u;
    wait_queue_init(&reusable->waiters);
    return reusable;
}

static int64_t linux_sys_futex(uint64_t uaddr,int32_t op,uint32_t val) {
    const int32_t cmd=op&0x7f;
    const uint64_t pid=process_current_pid();
    dnl_address_space_t *space=process_get_address_space(pid);
    if(!space||!uaddr||(uaddr&3u)||
       vmm_user_range_valid(space,uaddr,sizeof(uint32_t),0))
        return -14;
    if(cmd==0) {
        uint32_t current=0;
        if(copy_from_user(space,&current,uaddr,sizeof(current))!=0)return -14;
        if(current!=val)return -11;
        const uint64_t flags=futex_lock();
        dnl_futex_entry_t *entry=futex_find_locked(
            space->root_physical,uaddr,1);
        if(!entry){futex_unlock(flags);return -12;}
        if(copy_from_user(space,&current,uaddr,sizeof(current))!=0){
            futex_unlock(flags);return -14;
        }
        if(current!=val){futex_unlock(flags);return -11;}
        if(wait_queue_prepare_sleep(&entry->waiters)!=0){
            futex_unlock(flags);return -11;
        }
        futex_unlock(flags);
        scheduler_yield();
        return 0;
    }
    if(cmd==1) {
        const uint64_t flags=futex_lock();
        dnl_futex_entry_t *entry=futex_find_locked(
            space->root_physical,uaddr,0);
        uint32_t woken=0;
        while(entry&&woken<val&&wait_queue_wake_one(&entry->waiters)==0)
            ++woken;
        futex_unlock(flags);
        return (int64_t)woken;
    }
    return -38;
}

int64_t dnl_x86_64_syscall_dispatch(
    dnl_x86_64_syscall_frame_t *frame) {
    if (!frame)
        return -38; /* -ENOSYS */

    switch ((uint32_t)frame->rax) {
    case DNL_LINUX_X86_64_NR_INIT_MODULE:
        return linux_sys_init_module(frame->rdi, frame->rsi, frame->rdx);
    case DNL_LINUX_X86_64_NR_DELETE_MODULE:
        return linux_sys_delete_module(frame->rdi, frame->rsi);
    case DNL_LINUX_X86_64_NR_FINIT_MODULE:
        return linux_sys_finit_module(frame->rdi, frame->rsi,
                                      (uint32_t)frame->rdx);
    case DNL_LINUX_X86_64_NR_READ:
        return linux_sys_read(frame->rdi, frame->rsi, frame->rdx);
    case DNL_LINUX_X86_64_NR_MMAP:
        return linux_sys_mmap(frame->rdi, frame->rsi, frame->rdx,
                              frame->r10, (int64_t)frame->r8, frame->r9);
    case DNL_LINUX_X86_64_NR_MUNMAP:
        return linux_sys_munmap(frame->rdi, frame->rsi);
    case DNL_LINUX_X86_64_NR_MPROTECT:
        return linux_sys_mprotect(frame->rdi, frame->rsi, frame->rdx);
    case DNL_LINUX_X86_64_NR_BRK:
        return (int64_t)process_brk(frame->rdi);
    case DNL_LINUX_X86_64_NR_OPEN:
        return linux_sys_open(frame->rdi,(uint32_t)frame->rsi,(uint32_t)frame->rdx);
    case DNL_LINUX_X86_64_NR_OPENAT:
        return linux_sys_openat(frame->rdi,frame->rsi,(uint32_t)frame->rdx,(uint32_t)frame->r10);
    case DNL_LINUX_X86_64_NR_ARCH_PRCTL:
        return linux_sys_arch_prctl(frame->rdi, frame->rsi);
    case DNL_LINUX_X86_64_NR_SET_TID_ADDRESS:
        return (int64_t)process_current_tid();
    case DNL_LINUX_X86_64_NR_SET_ROBUST_LIST:
        return (frame->rsi == 0u || frame->rsi == 24u) ? 0 : -22;
    case DNL_LINUX_X86_64_NR_WRITEV:
        return linux_sys_writev(frame->rdi, frame->rsi, frame->rdx);
    case DNL_LINUX_X86_64_NR_READV:
        return linux_sys_readv(frame->rdi, frame->rsi, frame->rdx);
    case DNL_LINUX_X86_64_NR_IOCTL:
        return linux_sys_ioctl(frame->rdi, frame->rsi, frame->rdx);
    case DNL_LINUX_X86_64_NR_PIPE:
        return linux_sys_pipe2(frame->rdi, 0u);
    case DNL_LINUX_X86_64_NR_DUP:
        return dnl_vfs_dup(process_current_pid(), (int)frame->rdi);
    case DNL_LINUX_X86_64_NR_DUP2:
        return dnl_vfs_dup2(process_current_pid(), (int)frame->rdi, (int)frame->rsi);
    case DNL_LINUX_X86_64_NR_DUP3:
        return dnl_vfs_dup3(process_current_pid(), (int)frame->rdi, (int)frame->rsi, (uint32_t)frame->rdx);
    case DNL_LINUX_X86_64_NR_FCNTL:
        return dnl_vfs_fcntl(process_current_pid(), (int)frame->rdi, (int)frame->rsi, frame->rdx);
    case DNL_LINUX_X86_64_NR_GETCWD:
        return linux_sys_getcwd(frame->rdi, frame->rsi);
    case DNL_LINUX_X86_64_NR_CHDIR:
        return linux_sys_chdir(frame->rdi);
    case DNL_LINUX_X86_64_NR_RT_SIGACTION:
        return linux_sys_rt_sigaction((int64_t)frame->rdi, frame->rsi, frame->rdx, frame->r10);
    case DNL_LINUX_X86_64_NR_RT_SIGPROCMASK:
        return linux_sys_rt_sigprocmask((int64_t)frame->rdi, frame->rsi, frame->rdx, frame->r10);
    case DNL_LINUX_X86_64_NR_VFORK:
        return process_fork(frame);
    case DNL_LINUX_X86_64_NR_FACCESSAT:
        if ((int64_t)frame->rdi != -100) return -38;
        return linux_sys_access(frame->rsi, frame->rdx);
    case DNL_LINUX_X86_64_NR_SETPGID:
        return 0;
    case DNL_LINUX_X86_64_NR_GETPGRP:
        return (int64_t)process_current_pid();
    case DNL_LINUX_X86_64_NR_SETSID:
        return (int64_t)process_current_pid();
    case DNL_LINUX_X86_64_NR_PIPE2:
        return linux_sys_pipe2(frame->rdi,(uint32_t)frame->rsi);
    case DNL_LINUX_X86_64_NR_CLOSE:
        return dnl_vfs_close(process_current_pid(),(int)frame->rdi);
    case DNL_LINUX_X86_64_NR_STAT:
    case DNL_LINUX_X86_64_NR_LSTAT:
        return linux_sys_stat(frame->rdi,frame->rsi);
    case DNL_LINUX_X86_64_NR_FSTAT:
        return linux_sys_fstat(frame->rdi,frame->rsi);
    case DNL_LINUX_X86_64_NR_CHMOD:
        return linux_sys_chmod(frame->rdi,(uint32_t)frame->rsi);
    case DNL_LINUX_X86_64_NR_FCHMOD:
        return linux_sys_fchmod(frame->rdi,(uint32_t)frame->rsi);
    case DNL_LINUX_X86_64_NR_UMASK:
        return linux_sys_umask((uint32_t)frame->rdi);
    case DNL_LINUX_X86_64_NR_FCHMODAT:
        return linux_sys_fchmodat(frame->rdi,frame->rsi,(uint32_t)frame->rdx,(uint32_t)frame->r10);
    case DNL_LINUX_X86_64_NR_NEWFSTATAT:
        return linux_sys_newfstatat(frame->rdi,frame->rsi,frame->rdx,(uint32_t)frame->r10);
    case DNL_LINUX_X86_64_NR_ACCESS:
        return linux_sys_access(frame->rdi, frame->rsi);
    case DNL_LINUX_X86_64_NR_GETRLIMIT:
        return linux_sys_getrlimit(frame->rdi, frame->rsi);
    case DNL_LINUX_X86_64_NR_PRLIMIT64:
        return linux_sys_prlimit64(frame->rdi, frame->rsi, frame->rdx, frame->r10);
    case DNL_LINUX_X86_64_NR_LSEEK:
        return dnl_vfs_lseek(process_current_pid(),(int)frame->rdi,(int64_t)frame->rsi,(int)frame->rdx);
    case DNL_LINUX_X86_64_NR_MKDIR:
        return linux_sys_path(frame->rdi,(uint32_t)frame->rsi,0);
    case DNL_LINUX_X86_64_NR_RMDIR:
        return linux_sys_path(frame->rdi,0,1);
    case DNL_LINUX_X86_64_NR_CREAT:
        return linux_sys_open(frame->rdi,DNL_VFS_O_CREAT|DNL_VFS_O_TRUNC|DNL_VFS_O_WRONLY,(uint32_t)frame->rsi);
    case DNL_LINUX_X86_64_NR_UNLINK:
        return linux_sys_path(frame->rdi,0,2);
    case DNL_LINUX_X86_64_NR_GETDENTS64:
        return linux_sys_getdents(frame->rdi,frame->rsi,frame->rdx);
    case DNL_LINUX_X86_64_NR_WRITE:
        return linux_sys_write(frame->rdi, frame->rsi, frame->rdx);
    case DNL_LINUX_X86_64_NR_SCHED_YIELD:
        scheduler_yield();
        return 0;
    case DNL_LINUX_X86_64_NR_GETPID:
        return (int64_t)process_current_pid();
    case DNL_LINUX_X86_64_NR_GETPPID: return linux_sys_getppid();
    case DNL_LINUX_X86_64_NR_GETTID: return linux_sys_gettid();
    case DNL_LINUX_X86_64_NR_GETUID: return linux_sys_getuid();
    case DNL_LINUX_X86_64_NR_GETGID: return linux_sys_getgid();
    case DNL_LINUX_X86_64_NR_GETEUID: return linux_sys_geteuid();
    case DNL_LINUX_X86_64_NR_GETEGID: return linux_sys_getegid();
    case DNL_LINUX_X86_64_NR_UNAME: return linux_sys_uname(frame->rdi);
    case DNL_LINUX_X86_64_NR_GETCPU: return linux_sys_getcpu(frame->rdi, frame->rsi);
    case DNL_LINUX_X86_64_NR_TIME:
        return linux_sys_time(frame->rdi);
    case DNL_LINUX_X86_64_NR_PREAD64:
        return linux_sys_pread64(frame->rdi, frame->rsi, frame->rdx, (int64_t)frame->r10);
    case DNL_LINUX_X86_64_NR_PWRITE64:
        return linux_sys_pwrite64(frame->rdi, frame->rsi, frame->rdx, (int64_t)frame->r10);
    case DNL_LINUX_X86_64_NR_GETRANDOM:
        return linux_sys_getrandom(frame->rdi, frame->rsi, (uint32_t)frame->rdx);
    case DNL_LINUX_X86_64_NR_FUTEX:
        return linux_sys_futex(frame->rdi, (int32_t)frame->rsi, (uint32_t)frame->rdx);
    case DNL_LINUX_X86_64_NR_SIGALTSTACK:
        return 0;
    case DNL_LINUX_X86_64_NR_KILL:
    case DNL_LINUX_X86_64_NR_TKILL:
    case DNL_LINUX_X86_64_NR_TGKILL:
        return 0;
    case DNL_LINUX_X86_64_NR_CLOCK_GETTIME:
        return linux_sys_clock_gettime((int64_t)frame->rdi, frame->rsi);
    case DNL_LINUX_X86_64_NR_NANOSLEEP:
        return linux_sys_nanosleep(frame->rdi, frame->rsi);
    case DNL_LINUX_X86_64_NR_EXECVE:
        return linux_sys_execve(frame);
    case DNL_LINUX_X86_64_NR_FORK:
        return process_fork(frame);
    case DNL_LINUX_X86_64_NR_CLONE:
        return linux_sys_clone(frame);
    case DNL_LINUX_X86_64_NR_WAIT4:
        return linux_sys_wait4((int64_t)frame->rdi,frame->rsi,
                               frame->rdx,frame->r10);
    case DNL_LINUX_X86_64_NR_EXIT_GROUP:
        process_exit_current((int)(frame->rdi & 0xffu));
        __builtin_unreachable();
    case DNL_LINUX_X86_64_NR_EXIT:
        if (process_current_tid() != process_current_pid())
            dnl_thread_exit_current((int)(frame->rdi & 0xffu));
        process_exit_current((int)(frame->rdi & 0xffu));
        __builtin_unreachable();
    default:
        return -38; /* -ENOSYS */
    }
}
