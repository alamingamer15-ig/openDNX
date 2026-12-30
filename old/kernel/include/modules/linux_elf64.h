#ifndef DNL_MODULES_LINUX_ELF64_H
#define DNL_MODULES_LINUX_ELF64_H

#include <stddef.h>
#include <stdint.h>

/*
 * Read-only inspection of Linux-style x86_64 ELF relocatable modules.
 * This is deliberately not a loader: no section is mapped or relocated.
 */
#define DNL_LINUX_MODULE_NAME_MAX 63u
#define DNL_LINUX_MODULE_LICENSE_MAX 63u
#define DNL_LINUX_MODULE_VERSION_MAX 63u
#define DNL_LINUX_MODULE_VERMAGIC_MAX 127u
#define DNL_LINUX_MODULE_DEPENDS_MAX 127u
#define DNL_LINUX_MODULE_NAMESPACE_MAX 63u
#define DNL_LINUX_MODULE_MAX_IMPORT_NAMESPACES 16u

typedef enum {
    DNL_KMOD_OK = 0,
    DNL_KMOD_E_ARGUMENT = -1,
    DNL_KMOD_E_TRUNCATED = -2,
    DNL_KMOD_E_FORMAT = -3,
    DNL_KMOD_E_ARCH = -4,
    DNL_KMOD_E_SECTIONS = -5,
    DNL_KMOD_E_SYMBOLS = -6,
    DNL_KMOD_E_RELOCATIONS = -7,
    DNL_KMOD_E_METADATA = -8
} dnl_kmod_status_t;

typedef struct {
    char name[DNL_LINUX_MODULE_NAME_MAX + 1u];
    char license[DNL_LINUX_MODULE_LICENSE_MAX + 1u];
    char version[DNL_LINUX_MODULE_VERSION_MAX + 1u];
    char vermagic[DNL_LINUX_MODULE_VERMAGIC_MAX + 1u];
    char depends[DNL_LINUX_MODULE_DEPENDS_MAX + 1u];
    char import_namespaces[DNL_LINUX_MODULE_MAX_IMPORT_NAMESPACES][DNL_LINUX_MODULE_NAMESPACE_MAX + 1u];
    uint8_t import_namespace_count;
    uint16_t section_count;
    uint32_t symbol_count;
    uint32_t relocation_section_count;
    uint32_t relocation_count;
    uint8_t has_init_module;
    uint8_t has_cleanup_module;
    uint8_t has_modversions;
} dnl_linux_module_info_t;

/*
 * Validates ELF64 ET_REL/x86_64 structure, section and symbol string tables,
 * and RELA bounds. Extracts common .modinfo fields without executing code.
 */
dnl_kmod_status_t dnl_linux_module_inspect(
    const void *image, size_t image_size, dnl_linux_module_info_t *info);

#endif
