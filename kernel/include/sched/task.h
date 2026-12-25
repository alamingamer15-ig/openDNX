#ifndef DNL_SCHED_TASK_H
#define DNL_SCHED_TASK_H

#include <stdint.h>
#include "mm/vmm.h"

#define DNL_TASK_MAX 16u
#define DNL_TASK_STACK_SIZE 4096u
#define DNL_TASK_PRIORITY_IDLE 0u
#define DNL_TASK_PRIORITY_NORMAL 1u

typedef enum {
    DNL_TASK_UNUSED = 0,
    DNL_TASK_READY,
    DNL_TASK_RUNNING,
    DNL_TASK_BLOCKED,
    DNL_TASK_TERMINATED
} dnl_task_state_t;

typedef void (*dnl_task_entry_t)(void *argument);

typedef struct {
    uint64_t id;
    dnl_task_state_t state;
    uint8_t priority;
    uint8_t cpu_id;
    uint64_t affinity;
    uint64_t stack_physical;
    uint64_t privilege_stack_top;
    uint64_t saved_stack_pointer;
    uint64_t fs_base;
    dnl_address_space_t *address_space;
    uint64_t wake_deadline;
    dnl_task_entry_t entry;
    void *argument;
    uint32_t run_prev;
    uint32_t run_next;
    uint8_t queued;
} dnl_task_t;

void scheduler_init(void);
int scheduler_create_task(dnl_task_entry_t entry, void *argument,
                          uint8_t priority, uint64_t affinity);
void scheduler_tick(void);
int scheduler_block_current(void);
int scheduler_block_current_deferred(void);
int scheduler_wake(uint64_t task_id);
int scheduler_sleep_ticks(uint64_t ticks);
void scheduler_yield(void);
void scheduler_exit_current(void);
uint64_t scheduler_current_id(void);
uint32_t scheduler_current_cpu_id(void);
uint64_t scheduler_ticks(void);
uint64_t scheduler_task_count(void);
uint64_t scheduler_completed_count(void);
uint64_t scheduler_reaped_count(void);
int scheduler_terminate_task(uint64_t task_id);
int scheduler_task_stopped(uint64_t task_id);
int scheduler_set_affinity(uint64_t task_id, uint64_t affinity);
int scheduler_configure_task(uint64_t task_id, dnl_address_space_t *space,
                             uint64_t kernel_stack_top);
void scheduler_ap_idle(void);
_Noreturn void scheduler_task_trampoline(void);

#endif
