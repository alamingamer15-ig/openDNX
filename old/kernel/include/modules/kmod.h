#ifndef DNL_MODULES_KMOD_H
#define DNL_MODULES_KMOD_H

#include <stddef.h>
#include <stdint.h>
#include "modules/linux_elf64.h"

#define DNL_KMOD_MAX_MODULES 32u
#define DNL_KMOD_MAX_SYMBOLS 512u
#define DNL_KMOD_MAX_SECTIONS 128u
#define DNL_KMOD_ARENA_PAGES 4096u
#define DNL_KMOD_SYMBOL_GPL_ONLY 0x1u

typedef enum {
    DNL_KMOD_STATE_EMPTY = 0,
    DNL_KMOD_STATE_LOADING,
    DNL_KMOD_STATE_LIVE,
    DNL_KMOD_STATE_GOING,
    DNL_KMOD_STATE_FAILED
} dnl_kmod_state_t;

typedef struct {
    char name[DNL_LINUX_MODULE_NAME_MAX + 1u];
    char license[DNL_LINUX_MODULE_LICENSE_MAX + 1u];
    char version[DNL_LINUX_MODULE_VERSION_MAX + 1u];
    char vermagic[DNL_LINUX_MODULE_VERMAGIC_MAX + 1u];
    uint32_t references;
    uint32_t section_count;
    uint32_t relocation_count;
    uint32_t state;
} dnl_kmod_status_info_t;

/* Register a kernel ABI symbol before loading modules. Duplicate names fail. */
int dnl_kmod_export_symbol(const char *name, uintptr_t address, uint32_t flags);
/* Register a symbol with its Linux genksyms/Module.symvers CRC. */
int dnl_kmod_export_symbol_crc(const char *name, uintptr_t address,
                               uint32_t flags, uint64_t crc);

/* Initialize the manager. Safe to call once during kernel initialization. */
int dnl_kmod_init(void);
int dnl_kmod_self_test(void);

/* image must point to a complete, resident ELF64 ET_REL image in kernel memory. */
int dnl_kmod_load(const void *image, size_t image_size,
                  char *loaded_name, size_t loaded_name_capacity);
/* Bounded name=value parameter string; NULL or empty means no parameters. */
int dnl_kmod_load_with_params(const void *image, size_t image_size,
                              const char *parameters,
                              char *loaded_name, size_t loaded_name_capacity);
int dnl_kmod_unload(const char *name);

/* Drivers use references to prevent unloading while devices or clients depend on them. */
int dnl_kmod_get(const char *name);
int dnl_kmod_put(const char *name);
int dnl_kmod_find(const char *name, dnl_kmod_status_info_t *info);
uint32_t dnl_kmod_count(void);

#endif
