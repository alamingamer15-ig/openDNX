#ifndef DNL_COMPAT_LINUX_MODULE_H
#define DNL_COMPAT_LINUX_MODULE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "compat/linux/version.h"

/*
 * Initial Linux module source compatibility. Standard .modinfo strings and
 * entry-point names are emitted, while scalar parameters use a DNX-specific
 * .dnl_param section. This is not the Linux module binary metadata ABI.
 */
#define __DNL_JOIN2(a, b) a##b
#define __DNL_JOIN(a, b) __DNL_JOIN2(a, b)
#define MODULE_INFO(tag, info) \
    static const char __DNL_JOIN(__dnl_modinfo_, __COUNTER__)[] \
    __attribute__((used, section(".modinfo"))) = #tag "=" info
#define MODULE_LICENSE(value) MODULE_INFO(license, value)
#define MODULE_AUTHOR(value) MODULE_INFO(author, value)
#define MODULE_DESCRIPTION(value) MODULE_INFO(description, value)
#define MODULE_VERSION(value) MODULE_INFO(version, value)
#define MODULE_ALIAS(value) MODULE_INFO(alias, value)
#define MODULE_IMPORT_NS(namespace_name) MODULE_INFO(import_ns, namespace_name)
#define MODULE_FIRMWARE(value) MODULE_INFO(firmware, value)
#define MODULE_VERMAGIC() MODULE_INFO(vermagic, DNL_LINUX_COMPAT_VERMAGIC)
#define MODULE_PARM_DESC(name, description) MODULE_INFO(parm, #name ":" description)

enum {
    DNL_MODULE_PARAM_BOOL = 1u,
    DNL_MODULE_PARAM_INT = 2u,
    DNL_MODULE_PARAM_UINT = 3u,
    DNL_MODULE_PARAM_LONG = 4u,
    DNL_MODULE_PARAM_ULONG = 5u
};

struct dnl_module_param_record {
    const char *name;
    void *address;
    uint32_t type;
    uint32_t size;
};

#define __DNL_PARAM_TYPE_bool DNL_MODULE_PARAM_BOOL
#define __DNL_PARAM_TYPE__Bool DNL_MODULE_PARAM_BOOL
#define __DNL_PARAM_TYPE_int DNL_MODULE_PARAM_INT
#define __DNL_PARAM_TYPE_uint DNL_MODULE_PARAM_UINT
#define __DNL_PARAM_TYPE_long DNL_MODULE_PARAM_LONG
#define __DNL_PARAM_TYPE_ulong DNL_MODULE_PARAM_ULONG
#define __DNL_PARAM_TYPE_SELECT(type) __DNL_JOIN(__DNL_PARAM_TYPE_, type)
#define module_param_named(parameter_name, variable, type, permissions) \
    static const struct dnl_module_param_record \
    __DNL_JOIN(__dnl_param_, __COUNTER__) \
    __attribute__((used, section(".dnl_param"))) = { \
        #parameter_name, (void *)&(variable), \
        __DNL_PARAM_TYPE_SELECT(type), (uint32_t)sizeof(variable) \
    }
#define module_param(variable, type, permissions) \
    module_param_named(variable, variable, type, permissions)

#define MODULE_DEVICE_TABLE(type, name)

/*
 * DNX module export records. The loader applies their ELF relocations before
 * publishing them. These are deliberately DNX-scoped, not Linux __ksymtab
 * binary-compatible records.
 */
struct dnl_module_export_record {
    const char *name;
    const void *address;
};
#define __DNL_EXPORT(symbol, section_name) \
    static const struct dnl_module_export_record \
    __DNL_JOIN(__dnl_export_, __COUNTER__) \
    __attribute__((used, section(section_name))) = { #symbol, (const void *)&(symbol) }
#define EXPORT_SYMBOL(symbol) __DNL_EXPORT(symbol, ".dnl_export")
#define EXPORT_SYMBOL_GPL(symbol) __DNL_EXPORT(symbol, ".dnl_export_gpl")

typedef int (*dnl_linux_module_init_fn)(void);
typedef void (*dnl_linux_module_exit_fn)(void);

#define module_init(function) \
    int init_module(void) { return (function)(); }
#define module_exit(function) \
    void cleanup_module(void) { (function)(); }

#endif
