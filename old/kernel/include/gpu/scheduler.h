#ifndef DNL_GPU_SCHEDULER_H
#define DNL_GPU_SCHEDULER_H

#include <stdint.h>

#define DNL_GPU_QUEUE_CAPACITY 64u

typedef struct {
    uint64_t job_id;
    uint64_t command_buffer;
    uint32_t command_size;
    uint8_t priority;
} dnl_gpu_job_t;

/* This is a driver-facing software queue; it does not emulate GPU hardware. */
void gpu_scheduler_init(void);
int gpu_scheduler_submit(const dnl_gpu_job_t *job);
int gpu_scheduler_take(dnl_gpu_job_t *job);
int gpu_scheduler_complete(uint64_t job_id);
uint64_t gpu_scheduler_pending(void);

#endif
