#ifndef DNL_EXEC_ELF64_H
#define DNL_EXEC_ELF64_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DNL_ELF64_MAX_LOAD_SEGMENTS 8u
#define DNL_ELF64_PF_X 1u
#define DNL_ELF64_PF_W 2u
#define DNL_ELF64_PF_R 4u

typedef struct {
    uint64_t virtual_address;
    uint64_t file_offset;
    uint64_t file_size;
    uint64_t memory_size;
    uint32_t flags;
    uint32_t reserved;
} dnl_elf64_load_segment_t;

/* Parses a validated static ELF64 ET_EXEC image. */
int elf64_parse_image(const uint8_t *image, uint64_t image_size,
                      dnl_elf64_load_segment_t *segments,
                      uint32_t *segment_count, uint64_t *entry_out);

/* Loads a validated, static ELF64 ET_EXEC image and schedules it in Ring 3. */
int elf64_load_process(uint64_t parent_pid, const uint8_t *image,
                       uint64_t image_size, uint8_t priority,
                       uint64_t *pid_out);

#ifdef __cplusplus
}
#endif

#endif
