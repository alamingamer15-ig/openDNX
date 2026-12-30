#ifndef DNL_CPU_LOCAL_H
#define DNL_CPU_LOCAL_H

#include <stdint.h>

#define DNL_MAX_CPUS 16u
#define DNL_CPU_LOCAL_KERNEL_STACK_TOP_OFFSET 16
#define DNL_CPU_LOCAL_SYSCALL_USER_RSP_OFFSET 48

typedef struct {
    uint32_t logical_id;
    uint32_t apic_id;
    volatile uint32_t online;
    uint32_t reserved;
    uint64_t kernel_stack_top;
    void *current_task;
    volatile uint64_t reschedule_pending;
    volatile uint64_t ticks;
    uint64_t syscall_user_rsp;
} dnl_cpu_local_t;

int cpu_local_init_bsp(void);
int cpu_local_register_ap(uint32_t apic_id, uint64_t kernel_stack_top,
                          uint32_t *logical_id);
int cpu_local_mark_online(uint32_t logical_id);
uint32_t cpu_local_current_id(void);
uint32_t cpu_local_current_apic_id(void);
dnl_cpu_local_t *cpu_local_get(uint32_t logical_id);
uint32_t cpu_local_online_count(void);
uint64_t cpu_local_online_mask(void);

#endif
