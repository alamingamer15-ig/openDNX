#ifndef DNL_PROC_PROCESS_H
#define DNL_PROC_PROCESS_H

#include <stdint.h>
#include "exec/elf64.h"
#include "kernel/object.h"
#include "mm/vmm.h"
#include "arch/x86_64/syscall.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DNL_PROCESS_KERNEL_PID 1ull
#define DNL_PROCESS_WAIT_RUNNING 1

int process_init(void);
void process_exit_current(int status);
uint64_t process_current_pid(void);
uint64_t process_current_tid(void);
uint64_t process_get_parent_pid(uint64_t pid);
uint64_t process_brk(uint64_t requested);
int64_t process_fork(const dnl_x86_64_syscall_frame_t *frame);
int process_exec_elf(dnl_x86_64_syscall_frame_t *frame,
                     const uint8_t *image, uint64_t image_size,
                     const dnl_elf64_load_segment_t *segments,
                     uint32_t segment_count, uint64_t entry,
                     uint64_t user_argv, uint64_t user_envp);
int64_t process_wait4(uint64_t parent_pid, int64_t selector, int *status);
int process_create_user(uint64_t parent_pid, const uint8_t *image,
                        uint64_t image_size, uint8_t priority,
                        uint64_t *pid_out);
int process_create_user_elf(uint64_t parent_pid, const uint8_t *image,
                            uint64_t image_size,
                            const dnl_elf64_load_segment_t *segments,
                            uint32_t segment_count, uint64_t entry,
                            uint8_t priority, uint64_t *pid_out);
int process_terminate(uint64_t pid, int exit_status);
int process_wait(uint64_t parent_pid, uint64_t child_pid, int *exit_status);
int process_read_u32(uint64_t pid, uint64_t user_address, uint32_t *value);
dnl_address_space_t *process_get_address_space(uint64_t pid);
dnl_handle_table_t *process_get_handle_table(uint64_t pid);

#ifdef __cplusplus
}
#endif

#endif
