#include "gpu/scheduler.h"

#include <stddef.h>

typedef struct {
    dnl_gpu_job_t job;
    uint64_t sequence;
    uint8_t state; /* 0 free, 1 pending, 2 dispatched */
} gpu_slot_t;

static gpu_slot_t slots[DNL_GPU_QUEUE_CAPACITY];
static uint64_t next_sequence;

static volatile uint32_t gpu_scheduler_lock;
static uint64_t irq_save(void) {
    uint64_t flags;
    __asm__ volatile("pushfq; popq %0" : "=r"(flags) : : "memory");
    for (;;) {
        while (__atomic_load_n(&gpu_scheduler_lock, __ATOMIC_ACQUIRE))
            __asm__ volatile("pause");
        __asm__ volatile("cli" ::: "memory");
        uint32_t expected = 0;
        if (__atomic_compare_exchange_n(&gpu_scheduler_lock, &expected, 1u, 0,
                                        __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
            return flags;
        if (flags & (1ull << 9))
            __asm__ volatile("sti" ::: "memory");
    }
}

static void irq_restore(uint64_t flags) {
    __atomic_store_n(&gpu_scheduler_lock, 0u, __ATOMIC_RELEASE);
    if (flags & (1ull << 9))
        __asm__ volatile("sti" ::: "memory");
}

void gpu_scheduler_init(void) {
    const uint64_t flags = irq_save();
    for (uint32_t i = 0; i < DNL_GPU_QUEUE_CAPACITY; ++i)
        slots[i].state = 0;
    next_sequence = 1;
    irq_restore(flags);
}

int gpu_scheduler_submit(const dnl_gpu_job_t *job) {
    if (!job || !job->job_id || !job->command_buffer || !job->command_size)
        return -1;

    const uint64_t flags = irq_save();
    for (uint32_t i = 0; i < DNL_GPU_QUEUE_CAPACITY; ++i) {
        if (slots[i].state == 0) {
            slots[i].job = *job;
            slots[i].sequence = next_sequence++;
            slots[i].state = 1;
            irq_restore(flags);
            return 0;
        }
    }
    irq_restore(flags);
    return -1;
}

int gpu_scheduler_take(dnl_gpu_job_t *job) {
    if (!job)
        return -1;

    const uint64_t flags = irq_save();
    int selected = -1;
    for (uint32_t i = 0; i < DNL_GPU_QUEUE_CAPACITY; ++i) {
        if (slots[i].state != 1)
            continue;
        if (selected < 0 ||
            slots[i].job.priority > slots[selected].job.priority ||
            (slots[i].job.priority == slots[selected].job.priority &&
             slots[i].sequence < slots[selected].sequence))
            selected = (int)i;
    }

    if (selected >= 0) {
        *job = slots[selected].job;
        slots[selected].state = 2;
    }
    irq_restore(flags);
    return selected >= 0 ? 0 : -1;
}

int gpu_scheduler_complete(uint64_t job_id) {
    if (!job_id)
        return -1;

    const uint64_t flags = irq_save();
    for (uint32_t i = 0; i < DNL_GPU_QUEUE_CAPACITY; ++i) {
        if (slots[i].state == 2 && slots[i].job.job_id == job_id) {
            slots[i].state = 0;
            irq_restore(flags);
            return 0;
        }
    }
    irq_restore(flags);
    return -1;
}

uint64_t gpu_scheduler_pending(void) {
    uint64_t count = 0;
    const uint64_t flags = irq_save();
    for (uint32_t i = 0; i < DNL_GPU_QUEUE_CAPACITY; ++i)
        if (slots[i].state == 1)
            ++count;
    irq_restore(flags);
    return count;
}
