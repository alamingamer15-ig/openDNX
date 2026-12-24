#include "boot/boot_info.h"

#define MULTIBOOT2_BOOT_MAGIC 0x36d76289u
#define TAG_CMDLINE 1u
#define TAG_BOOTLOADER 2u
#define TAG_MODULE 3u
#define TAG_MEMORY_MAP 6u
#define TAG_FRAMEBUFFER 8u
#define TAG_ACPI_OLD 14u
#define TAG_ACPI_NEW 15u
#define MAX_MEMORY_REGIONS 256u

struct multiboot_tag { uint32_t type, size; };
struct multiboot_info { uint32_t total_size, reserved; };
struct multiboot_module_tag {
    uint32_t type, size, mod_start, mod_end;
    char string[];
};
struct multiboot_mmap_tag {
    uint32_t type, size, entry_size, entry_version;
};
struct multiboot_mmap_entry {
    uint64_t address, length;
    uint32_t type, reserved;
};
struct __attribute__((packed)) multiboot_framebuffer_tag {
    uint32_t type, size;
    uint64_t address;
    uint32_t pitch, width, height;
    uint8_t bits_per_pixel, framebuffer_type;
    uint16_t reserved;
    uint8_t color_info[6];
};

static dnl_memory_region_t memory_regions[MAX_MEMORY_REGIONS];
static dnl_boot_module_t boot_modules[DNL_MAX_BOOT_MODULES];
static dnl_framebuffer_t framebuffer;
static int has_framebuffer;
static uintptr_t acpi_rsdp_address;
static uint32_t acpi_rsdp_size;

static _Noreturn void boot_halt(void) {
    __asm__ volatile("cli" ::: "memory");
    for (;;) __asm__ volatile("hlt");
}

_Noreturn void kernel_entry(uint32_t magic, uintptr_t multiboot_info) {
    if (magic != MULTIBOOT2_BOOT_MAGIC || multiboot_info == 0)
        boot_halt();

    const struct multiboot_info *info =
        (const struct multiboot_info *)multiboot_info;
    if (info->total_size < sizeof(*info))
        boot_halt();

    const uint64_t multiboot_size = info->total_size;
    const char *bootloader_name = "GRUB";
    const char *command_line = 0;
    uint64_t region_count = 0;
    uint64_t module_count = 0;
    const uintptr_t end = multiboot_info + info->total_size;
    uintptr_t cursor = multiboot_info + sizeof(*info);

    while (cursor + sizeof(struct multiboot_tag) <= end) {
        const struct multiboot_tag *tag =
            (const struct multiboot_tag *)cursor;
        if (tag->size < sizeof(*tag) || cursor + tag->size > end)
            break;

        if (tag->type == TAG_CMDLINE) {
            command_line = (const char *)(cursor + sizeof(*tag));
        } else if (tag->type == TAG_BOOTLOADER) {
            bootloader_name = (const char *)(cursor + sizeof(*tag));
        } else if (tag->type == TAG_MODULE &&
                   tag->size >= sizeof(struct multiboot_module_tag) &&
                   module_count < DNL_MAX_BOOT_MODULES) {
            const struct multiboot_module_tag *mod =
                (const struct multiboot_module_tag *)tag;
            if (mod->mod_end >= mod->mod_start) {
                const char *cmdline =
                    (tag->size > sizeof(struct multiboot_module_tag))
                        ? mod->string
                        : "";
                boot_modules[module_count++] = (dnl_boot_module_t) {
                    (uint64_t)mod->mod_start,
                    (uint64_t)mod->mod_end,
                    cmdline
                };
            }
        } else if (tag->type == TAG_MEMORY_MAP &&
                   tag->size >= sizeof(struct multiboot_mmap_tag)) {
            const struct multiboot_mmap_tag *map =
                (const struct multiboot_mmap_tag *)tag;
            if (map->entry_size >= sizeof(struct multiboot_mmap_entry)) {
                uintptr_t item_address = cursor + sizeof(*map);
                const uintptr_t tag_end = cursor + tag->size;
                while (item_address + map->entry_size <= tag_end &&
                       region_count < MAX_MEMORY_REGIONS) {
                    const struct multiboot_mmap_entry *item =
                        (const struct multiboot_mmap_entry *)item_address;
                    memory_regions[region_count++] = (dnl_memory_region_t) {
                        item->address, item->length, item->type
                    };
                    item_address += map->entry_size;
                }
            }
        } else if ((tag->type == TAG_ACPI_OLD || tag->type == TAG_ACPI_NEW) &&
                   tag->size >= 28u &&
                   (tag->type == TAG_ACPI_NEW || !acpi_rsdp_address)) {
            acpi_rsdp_address = cursor + sizeof(*tag);
            acpi_rsdp_size = tag->size - sizeof(*tag);
        } else if (tag->type == TAG_FRAMEBUFFER &&
                   tag->size >= sizeof(struct multiboot_framebuffer_tag)) {
            const struct multiboot_framebuffer_tag *fb =
                (const struct multiboot_framebuffer_tag *)tag;
            framebuffer.address = fb->address;
            framebuffer.pitch = fb->pitch;
            framebuffer.width = fb->width;
            framebuffer.height = fb->height;
            framebuffer.bits_per_pixel = fb->bits_per_pixel;
            framebuffer.type = fb->framebuffer_type;
            framebuffer.reserved = 0;
            if (fb->framebuffer_type == 1 && fb->size >= 38) {
                framebuffer.red_position = fb->color_info[0];
                framebuffer.red_mask_size = fb->color_info[1];
                framebuffer.green_position = fb->color_info[2];
                framebuffer.green_mask_size = fb->color_info[3];
                framebuffer.blue_position = fb->color_info[4];
                framebuffer.blue_mask_size = fb->color_info[5];
                has_framebuffer = 1;
            }
        }

        if (tag->type == 0)
            break;
        cursor = (cursor + tag->size + 7u) & ~(uintptr_t)7u;
    }

    if (region_count == 0)
        boot_halt();

    const dnl_boot_info_t boot_info = {
        .structure_size = sizeof(dnl_boot_info_t),
        .version = BOOT_INFO_VERSION,
        .architecture = DNL_ARCH_X86_64,
        .hhdm_offset = 0,
        .memory_map_count = region_count,
        .memory_map = memory_regions,
        .bootloader_name = bootloader_name,
        .bootloader_version = 0,
        .command_line = command_line,
        .framebuffer = has_framebuffer ? &framebuffer : 0,
        .bootloader_info_address = multiboot_info,
        .bootloader_info_size = multiboot_size,
        .acpi_rsdp_address = acpi_rsdp_address,
        .acpi_rsdp_size = acpi_rsdp_size,
        .reserved2 = 0,
        .module_count = module_count,
        .modules = module_count ? boot_modules : 0
    };
    kernel_main(&boot_info);
}
