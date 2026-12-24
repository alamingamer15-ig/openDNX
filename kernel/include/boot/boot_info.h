#ifndef DNL_BOOT_INFO_H
#define DNL_BOOT_INFO_H

#include <stdint.h>

#define BOOT_INFO_VERSION 1u
#define DNL_MAX_BOOT_MODULES 8u

typedef enum {
    DNL_ARCH_X86_64 = 1,
    DNL_ARCH_I686 = 2,
    DNL_ARCH_AARCH64 = 3
} dnl_architecture_t;

typedef struct {
    uint64_t base;
    uint64_t length;
    uint64_t type;
} dnl_memory_region_t;

typedef struct {
    uint64_t start;
    uint64_t end;
    const char *cmdline;
} dnl_boot_module_t;

typedef struct {
    uint64_t address;
    uint32_t pitch;
    uint32_t width;
    uint32_t height;
    uint8_t bits_per_pixel;
    uint8_t type;
    uint16_t reserved;
    uint8_t red_position;
    uint8_t red_mask_size;
    uint8_t green_position;
    uint8_t green_mask_size;
    uint8_t blue_position;
    uint8_t blue_mask_size;
} dnl_framebuffer_t;

typedef struct {
    uint64_t structure_size;
    uint64_t version;
    dnl_architecture_t architecture;
    uint64_t hhdm_offset;
    uint64_t memory_map_count;
    const dnl_memory_region_t *memory_map;
    const char *bootloader_name;
    const char *bootloader_version;
    const char *command_line;
    const dnl_framebuffer_t *framebuffer;
    uint64_t bootloader_info_address;
    uint64_t bootloader_info_size;
    uint64_t acpi_rsdp_address;
    uint32_t acpi_rsdp_size;
    uint32_t reserved2;
    uint64_t module_count;
    const dnl_boot_module_t *modules;
} dnl_boot_info_t;

_Noreturn void kernel_entry(uint32_t magic, uintptr_t multiboot_info);
_Noreturn void kernel_main(const dnl_boot_info_t *info);

#endif
