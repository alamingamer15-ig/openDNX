#include "modules/kmod.h"
#include "compat/linux/interrupt.h"
#include "sync/spinlock.h"
#include "compat/linux/version.h"
#include "mm/pmm.h"
#include "mm/vmm.h"
#include "mm/heap.h"
#include "device/device.h"
#include "fs/block.h"
#include "fs/partition.h"
#include <stdbool.h>
#include "mm/ioremap.h"
#include "mm/dma.h"
#include "arch/x86_64/pci.h"
#include "compat/linux/pci.h"
#include "compat/linux/workqueue.h"
#include "compat/linux/completion.h"
#include "compat/linux/printk.h"

#define ELF64_SHF_WRITE 0x1ull
#define ELF64_SHF_ALLOC 0x2ull
#define ELF64_SHF_EXECINSTR 0x4ull
#define ELF64_SHT_SYMTAB 2u
#define ELF64_SHT_STRTAB 3u
#define ELF64_SHT_RELA 4u
#define ELF64_SHT_NOBITS 8u
#define ELF64_SHN_UNDEF 0u
#define ELF64_SHN_ABS 0xfff1u
#define ELF64_R_SYM(i) ((uint32_t)((i) >> 32))
#define ELF64_R_TYPE(i) ((uint32_t)(i))
#define ELF64_ST_BIND(i) ((uint8_t)(i) >> 4)
#define ELF64_ST_TYPE(i) ((uint8_t)(i) & 0x0fu)
#define ELF64_STB_LOCAL 0u
#define ELF64_STB_GLOBAL 1u
#define ELF64_STB_WEAK 2u
#define ELF64_STT_SECTION 3u
#define R_X86_64_NONE 0u
#define R_X86_64_64 1u
#define R_X86_64_PC32 2u
#define R_X86_64_PLT32 4u
#define R_X86_64_GLOB_DAT 6u
#define R_X86_64_JUMP_SLOT 7u
#define R_X86_64_32 10u
#define R_X86_64_32S 11u
#define R_X86_64_PC64 24u
#define KMOD_ARENA_BASE 0x60000000ull
#define KMOD_PAGE_SIZE 4096u
#define KMOD_MAX_DEPENDENCIES 16u
#define KMOD_MAX_NAME 63u
#define KMOD_MAX_NAMESPACES DNL_LINUX_MODULE_MAX_IMPORT_NAMESPACES
#define KMOD_NAMESPACE_LEN DNL_LINUX_MODULE_NAMESPACE_MAX
#define LINUX_MODULE_NAME_LEN 56u

typedef struct __attribute__((packed)) {
    uint64_t crc;
    char name[LINUX_MODULE_NAME_LEN];
} linux_modversion_info_t;

typedef struct __attribute__((packed)) {
    uint32_t name, type;
    uint64_t flags, address, offset, size;
    uint32_t link, info;
    uint64_t alignment, entry_size;
} elf64_section_t;

typedef struct __attribute__((packed)) {
    uint32_t name;
    uint8_t info, other;
    uint16_t section_index;
    uint64_t value, size;
} elf64_symbol_t;

typedef struct __attribute__((packed)) {
    uint64_t offset, info;
    int64_t addend;
} elf64_rela_t;

typedef struct {
    uint8_t allocated;
    uint32_t first_page, page_count;
    uintptr_t address;
} loaded_section_t;

typedef struct {
    uint32_t state;
    uint32_t references;
    char name[KMOD_MAX_NAME + 1u];
    char license[DNL_LINUX_MODULE_LICENSE_MAX + 1u];
    char version[DNL_LINUX_MODULE_VERSION_MAX + 1u];
    char vermagic[DNL_LINUX_MODULE_VERMAGIC_MAX + 1u];
    const linux_modversion_info_t *versions;
    uint32_t version_count;
    uint8_t has_modversions;
    const uint32_t *version_ext_crcs;
    const char *version_ext_names;
    uint32_t version_ext_count;
    size_t version_ext_names_size;
    uint8_t has_extended_modversions;
    uint8_t initialized;
    uint8_t import_namespace_count;
    char import_namespaces[KMOD_MAX_NAMESPACES][KMOD_NAMESPACE_LEN + 1u];
    uint32_t section_count;
    uint32_t relocation_count;
    uint32_t dependency_count;
    char dependencies[KMOD_MAX_DEPENDENCIES][KMOD_MAX_NAME + 1u];
    loaded_section_t sections[DNL_KMOD_MAX_SECTIONS];
    void (*exit_function)(void);
} module_t;

typedef struct {
    char name[128];
    uintptr_t address;
    uint32_t flags;
    uint64_t crc;
    char namespace_name[KMOD_NAMESPACE_LEN + 1u];
    char owner[KMOD_MAX_NAME + 1u]; /* Empty for a kernel-owned export. */
} exported_symbol_t;

typedef struct {
    const char *name;
    const void *address;
} module_export_record_t;

typedef struct {
    const char *name;
    void *address;
    uint32_t type;
    uint32_t size;
} dnl_module_param_record_t;


static int module_add_dependency(module_t *module, const char *name,
                                 size_t length);

static module_t modules[DNL_KMOD_MAX_MODULES];
static exported_symbol_t exported_symbols[DNL_KMOD_MAX_SYMBOLS];
static uint32_t exported_count;
static uint8_t arena_used[DNL_KMOD_ARENA_PAGES];
static uint64_t arena_physical[DNL_KMOD_ARENA_PAGES];
static volatile uint32_t manager_lock;
static volatile uint32_t arena_lock_word;
static uint8_t manager_ready;

static uint64_t lock_manager(void) {
    uint64_t flags;
    __asm__ volatile("pushfq; popq %0" : "=r"(flags) : : "memory");
    for (;;) {
        while (__atomic_load_n(&manager_lock, __ATOMIC_ACQUIRE))
            __asm__ volatile("pause");
        __asm__ volatile("cli" ::: "memory");
        uint32_t expected = 0;
        if (__atomic_compare_exchange_n(&manager_lock, &expected, 1u, 0,
                                        __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
            return flags;
        if (flags & (1ull << 9))
            __asm__ volatile("sti" ::: "memory");
    }
}
static void unlock_manager(uint64_t flags) {
    __atomic_store_n(&manager_lock, 0u, __ATOMIC_RELEASE);
    if (flags & (1ull << 9))
        __asm__ volatile("sti" ::: "memory");
}
static uint64_t lock_arena(void) {
    uint64_t flags;
    __asm__ volatile("pushfq; popq %0" : "=r"(flags) : : "memory");
    for (;;) {
        while (__atomic_load_n(&arena_lock_word, __ATOMIC_ACQUIRE))
            __asm__ volatile("pause");
        __asm__ volatile("cli" ::: "memory");
        uint32_t expected = 0;
        if (__atomic_compare_exchange_n(&arena_lock_word, &expected, 1u, 0,
                                        __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
            return flags;
        if (flags & (1ull << 9))
            __asm__ volatile("sti" ::: "memory");
    }
}
static void unlock_arena(uint64_t flags) {
    __atomic_store_n(&arena_lock_word, 0u, __ATOMIC_RELEASE);
    if (flags & (1ull << 9))
        __asm__ volatile("sti" ::: "memory");
}
static size_t text_length(const char *s, size_t max) {
    size_t n = 0;
    if (!s) return 0;
    while (n < max && s[n]) ++n;
    return n;
}
static int text_equal(const char *a, const char *b) {
    size_t i = 0;
    if (!a || !b) return 0;
    while (a[i] && b[i] && a[i] == b[i]) ++i;
    return a[i] == b[i];
}
static void text_copy(char *out, size_t cap, const char *in, size_t max) {
    size_t n = text_length(in, max);
    if (n >= cap) n = cap - 1u;
    for (size_t i = 0; i < n; ++i) out[i] = in[i];
    out[n] = 0;
}
static int range_valid(size_t total, uint64_t offset, uint64_t length) {
    return offset <= (uint64_t)total && length <= (uint64_t)total - offset;
}
static void zero_bytes(void *pointer, size_t length) {
    uint8_t *p = (uint8_t *)pointer;
    for (size_t i = 0; i < length; ++i) p[i] = 0;
}
static const char *elf_string(const char *table, size_t size, uint32_t offset) {
    if (!table || offset >= size) return 0;
    for (size_t i = offset; i < size; ++i)
        if (!table[i]) return table + offset;
    return 0;
}
static module_t *module_find_locked(const char *name) {
    for (uint32_t i = 0; i < DNL_KMOD_MAX_MODULES; ++i)
        if (modules[i].state == DNL_KMOD_STATE_LIVE &&
            text_equal(modules[i].name, name))
            return &modules[i];
    return 0;
}
static exported_symbol_t *symbol_find_locked(const char *name) {
    for (uint32_t i = 0; i < exported_count; ++i)
        if (text_equal(exported_symbols[i].name, name))
            return &exported_symbols[i];
    return 0;
}
static int symbol_add(const char *name, uintptr_t address, uint32_t flags,
                       const char *namespace_name, const char *owner,
                       uint64_t crc) {
    if (!name || !name[0] || !address ||
        text_length(name, sizeof(exported_symbols[0].name)) >=
            sizeof(exported_symbols[0].name) ||
        (flags & ~DNL_KMOD_SYMBOL_GPL_ONLY))
        return -1;
    uint64_t lock = lock_manager();
    if (symbol_find_locked(name) || exported_count >= DNL_KMOD_MAX_SYMBOLS) {
        unlock_manager(lock);
        return -1;
    }
    exported_symbol_t *symbol = &exported_symbols[exported_count++];
    text_copy(symbol->name, sizeof(symbol->name), name,
              sizeof(symbol->name) - 1u);
    symbol->address = address;
    symbol->flags = flags;
    symbol->crc = crc;
    text_copy(symbol->namespace_name, sizeof(symbol->namespace_name),
              namespace_name ? namespace_name : "", KMOD_NAMESPACE_LEN);
    text_copy(symbol->owner, sizeof(symbol->owner), owner ? owner : "",
              KMOD_MAX_NAME);
    unlock_manager(lock);
    return 0;
}
int dnl_kmod_export_symbol(const char *name, uintptr_t address, uint32_t flags) {
    if (!manager_ready) return -1;
    return symbol_add(name, address, flags, "", 0, 0);
}
int dnl_kmod_export_symbol_crc(const char *name, uintptr_t address,
                               uint32_t flags, uint64_t crc) {
    if (!manager_ready || !crc) return -1;
    return symbol_add(name, address, flags, "", 0, crc);
}
static int gpl_compatible(const char *license) {
    return text_equal(license, "GPL") ||
           text_equal(license, "GPL v2") ||
           text_equal(license, "GPL and additional rights") ||
           text_equal(license, "Dual BSD/GPL") ||
           text_equal(license, "Dual MIT/GPL");
}
static int module_version_crc(const module_t *module, const char *name,
                              uint64_t *crc) {
    if (module->has_extended_modversions) {
        const char *cursor = module->version_ext_names;
        size_t remaining = module->version_ext_names_size;
        for (uint32_t i = 0; i < module->version_ext_count; ++i) {
            size_t length = text_length(cursor, remaining);
            if (!length || length == remaining) return -1;
            if (text_equal(cursor, name)) {
                *crc = module->version_ext_crcs[i];
                return *crc ? 1 : -1;
            }
            cursor += length + 1u;
            remaining -= length + 1u;
        }
        return -1;
    }
    if (!module->has_modversions) return 0;
    for (uint32_t i = 0; i < module->version_count; ++i) {
        const linux_modversion_info_t *entry = &module->versions[i];
        size_t length = text_length(entry->name, LINUX_MODULE_NAME_LEN);
        if (length == LINUX_MODULE_NAME_LEN) return -1;
        if (text_equal(entry->name, name)) {
            *crc = entry->crc;
            return entry->crc ? 1 : -1;
        }
    }
    return -1;
}
static int module_imports_namespace(const module_t *module,
                                    const char *namespace_name) {
    for (uint8_t i = 0; i < module->import_namespace_count; ++i)
        if (text_equal(module->import_namespaces[i], namespace_name))
            return 1;
    return 0;
}
static int module_symbol(module_t *requester, const char *name,
                         uintptr_t *address) {
    char owner[KMOD_MAX_NAME + 1u];
    uint64_t requested_crc = 0;
    int versioned = module_version_crc(requester, name, &requested_crc);
    if (versioned < 0) return -1;
    uint64_t lock = lock_manager();
    exported_symbol_t *symbol = symbol_find_locked(name);
    if (!symbol ||
        (symbol->namespace_name[0] &&
         !module_imports_namespace(requester, symbol->namespace_name)) ||
        (versioned && (!symbol->crc ||
                    symbol->crc != requested_crc)) ||
        ((symbol->flags & DNL_KMOD_SYMBOL_GPL_ONLY) &&
         !gpl_compatible(requester->license))) {
        unlock_manager(lock);
        return -1;
    }
    *address = symbol->address;
    text_copy(owner, sizeof(owner), symbol->owner, KMOD_MAX_NAME);
    unlock_manager(lock);
    if (owner[0] &&
        module_add_dependency(requester, owner, text_length(owner, sizeof(owner))) != 0)
        return -1;
    return 0;
}

static void module_exports_remove(const char *owner) {
    if (!owner || !owner[0]) return;
    uint64_t lock = lock_manager();
    uint32_t out = 0;
    for (uint32_t i = 0; i < exported_count; ++i) {
        if (text_equal(exported_symbols[i].owner, owner))
            continue;
        if (out != i)
            exported_symbols[out] = exported_symbols[i];
        ++out;
    }
    while (exported_count > out) {
        --exported_count;
        zero_bytes(&exported_symbols[exported_count],
                   sizeof(exported_symbols[exported_count]));
    }
    unlock_manager(lock);
}

static int module_pointer_in_section(const module_t *module,
                                       const elf64_section_t *sections,
                                       uintptr_t pointer, size_t length,
                                       int executable_only) {
    for (uint32_t i = 0; i < module->section_count; ++i) {
        const loaded_section_t *loaded = &module->sections[i];
        if (!loaded->allocated ||
            (executable_only &&
             !(sections[i].flags & ELF64_SHF_EXECINSTR)))
            continue;
        if (pointer < loaded->address) continue;
        const uintptr_t offset = pointer - loaded->address;
        if (offset <= sections[i].size &&
            length <= sections[i].size - offset)
            return 1;
    }
    return 0;
}


static int module_read_bounded_string(const module_t *module,
                                      const elf64_section_t *sections,
                                      uintptr_t address, char *out,
                                      size_t capacity);
static int parameter_slice_equals(const char *value, size_t length,
                                  const char *expected) {
    size_t n = 0;
    while (n < length && expected[n] && value[n] == expected[n]) ++n;
    return n == length && expected[n] == '\0';
}

static int module_pointer_in_writable_section(const module_t *module,
                                               const elf64_section_t *sections,
                                               uintptr_t pointer,
                                               size_t length) {
    for (uint32_t i = 0; i < module->section_count; ++i) {
        const loaded_section_t *loaded = &module->sections[i];
        if (!loaded->allocated || !(sections[i].flags & ELF64_SHF_WRITE) ||
            pointer < loaded->address)
            continue;
        const uintptr_t offset = pointer - loaded->address;
        if (offset <= sections[i].size &&
            length <= sections[i].size - offset)
            return 1;
    }
    return 0;
}

static int parse_module_integer(const char *value, size_t length,
                                int signed_value, uint64_t *magnitude,
                                int *negative) {
    if (!value || !length || !magnitude || !negative) return -1;
    size_t i = 0;
    *negative = 0;
    if (value[i] == '+' || value[i] == '-') {
        *negative = value[i] == '-';
        if (*negative && !signed_value) return -1;
        if (++i == length) return -1;
    }
    unsigned base = 10u;
    if (length - i > 2u && value[i] == '0' &&
        (value[i + 1u] == 'x' || value[i + 1u] == 'X')) {
        base = 16u;
        i += 2u;
    } else if (length - i > 1u && value[i] == '0') {
        base = 8u;
        ++i;
    }
    if (i == length) {
        *magnitude = 0;
        return 0;
    }
    uint64_t result = 0;
    for (; i < length; ++i) {
        unsigned digit;
        const char ch = value[i];
        if (ch >= '0' && ch <= '9') digit = (unsigned)(ch - '0');
        else if (ch >= 'a' && ch <= 'f') digit = 10u + (unsigned)(ch - 'a');
        else if (ch >= 'A' && ch <= 'F') digit = 10u + (unsigned)(ch - 'A');
        else return -1;
        if (digit >= base || result > (UINT64_MAX - digit) / base)
            return -1;
        result = result * base + digit;
    }
    *magnitude = result;
    return 0;
}

static int module_parameter_set(const dnl_module_param_record_t *record,
                                const char *value, size_t value_length,
                                const module_t *module,
                                const elf64_section_t *sections) {
    if (!record || !record->address || !record->name ||
        !module_pointer_in_writable_section(module, sections,
            (uintptr_t)record->address, record->size))
        return -1;
    if (record->type == 1u) {
        if (record->size != sizeof(bool)) return -1;
        bool parsed;
        if ((value_length == 1u &&
             (value[0] == '1' || value[0] == 'y' || value[0] == 'Y')) ||
            (value_length == 4u && parameter_slice_equals(value, value_length, "true")) ||
            (value_length == 2u && parameter_slice_equals(value, value_length, "on")) ||
            (value_length == 3u && parameter_slice_equals(value, value_length, "yes")))
            parsed = true;
        else if ((value_length == 1u &&
                  (value[0] == '0' || value[0] == 'n' || value[0] == 'N')) ||
                 (value_length == 5u && parameter_slice_equals(value, value_length, "false")) ||
                 (value_length == 3u && parameter_slice_equals(value, value_length, "off")) ||
                 (value_length == 2u && parameter_slice_equals(value, value_length, "no")))
            parsed = false;
        else return -1;
        *(bool *)record->address = parsed;
        return 0;
    }

    const int is_signed = record->type == 2u || record->type == 4u;
    const uint32_t expected_size =
        (record->type == 2u || record->type == 3u) ? 4u :
        (record->type == 4u || record->type == 5u) ? 8u : 0u;
    if (!expected_size || record->size != expected_size) return -1;
    uint64_t magnitude;
    int negative;
    if (parse_module_integer(value, value_length, is_signed,
                             &magnitude, &negative) != 0)
        return -1;
    if (expected_size == 4u) {
        if (is_signed) {
            if ((!negative && magnitude > INT32_MAX) ||
                (negative && magnitude > (uint64_t)INT32_MAX + 1u))
                return -1;
            const int32_t parsed = negative
                ? (magnitude == (uint64_t)INT32_MAX + 1u
                    ? INT32_MIN : -(int32_t)magnitude)
                : (int32_t)magnitude;
            *(int32_t *)record->address = parsed;
        } else {
            if (magnitude > UINT32_MAX) return -1;
            *(uint32_t *)record->address = (uint32_t)magnitude;
        }
    } else if (is_signed) {
        if ((!negative && magnitude > INT64_MAX) ||
            (negative && magnitude > (uint64_t)INT64_MAX + 1u))
            return -1;
        const int64_t parsed = negative
            ? (magnitude == (uint64_t)INT64_MAX + 1u
                ? INT64_MIN : -(int64_t)magnitude)
            : (int64_t)magnitude;
        *(int64_t *)record->address = parsed;
    } else {
        *(uint64_t *)record->address = magnitude;
    }
    return 0;
}

static int module_apply_parameters(const module_t *module,
                                   const elf64_section_t *sections,
                                   uint16_t section_count,
                                   const char *section_names,
                                   size_t section_names_size,
                                   const char *parameters) {
    if (!parameters || !parameters[0]) return 0;
    size_t parameter_length = text_length(parameters, 256u);
    if (parameter_length == 256u) return -1;
    size_t first_nonspace = 0;
    while (first_nonspace < parameter_length &&
           (parameters[first_nonspace] == ' ' ||
            parameters[first_nonspace] == '\t'))
        ++first_nonspace;
    if (first_nonspace == parameter_length) return 0;
    const elf64_section_t *parameter_section = 0;
    uint32_t parameter_section_index = 0;
    for (uint16_t i = 0; i < section_count; ++i) {
        const char *name = elf_string(section_names, section_names_size,
                                      sections[i].name);
        if (!name) return -1;
        if (text_equal(name, ".dnl_param")) {
            parameter_section = &sections[i];
            parameter_section_index = i;
            break;
        }
    }
    if (!parameter_section ||
        !module->sections[parameter_section_index].allocated ||
        parameter_section->size % sizeof(dnl_module_param_record_t))
        return -1;
    const dnl_module_param_record_t *records =
        (const dnl_module_param_record_t *)
            module->sections[parameter_section_index].address;
    const uint32_t record_count = (uint32_t)(parameter_section->size /
                                      sizeof(dnl_module_param_record_t));
    if (record_count > 64u) return -1;
    uint8_t seen[64] = {0};
    size_t cursor = 0;
    while (cursor < parameter_length) {
        while (cursor < parameter_length &&
               (parameters[cursor] == ' ' || parameters[cursor] == '\t'))
            ++cursor;
        if (cursor == parameter_length) break;
        const size_t token_start = cursor;
        while (cursor < parameter_length &&
               parameters[cursor] != ' ' && parameters[cursor] != '\t')
            ++cursor;
        const size_t token_end = cursor;
        size_t equal = token_start;
        while (equal < token_end && parameters[equal] != '=') ++equal;
        if (equal == token_start || equal == token_end ||
            equal + 1u == token_end)
            return -1;
        const size_t name_length = equal - token_start;
        int found = 0;
        for (uint32_t i = 0; i < record_count; ++i) {
            char name[64];
            if (module_read_bounded_string(module, sections,
                    (uintptr_t)records[i].name, name, sizeof(name)) != 0)
                return -1;
            if (text_length(name, sizeof(name)) != name_length)
                continue;
            size_t n = 0;
            while (n < name_length && name[n] == parameters[token_start + n])
                ++n;
            if (n != name_length) continue;
            if (seen[i]) return -1;
            if (module_parameter_set(&records[i],
                    parameters + equal + 1u, token_end - equal - 1u,
                    module, sections) != 0)
                return -1;
            seen[i] = 1u;
            found = 1;
            break;
        }
        if (!found) return -1;
    }
    return 0;
}

typedef struct __attribute__((packed)) {
    int32_t value_offset;
    int32_t name_offset;
    int32_t namespace_offset;
} linux_kernel_symbol_rel_t;

static uintptr_t module_relative_pointer(uintptr_t field, int32_t offset) {
    if (offset < 0) {
        uintptr_t magnitude = (uintptr_t)(-(int64_t)offset);
        return field >= magnitude ? field - magnitude : 0;
    }
    return field <= UINTPTR_MAX - (uintptr_t)offset
        ? field + (uintptr_t)offset : 0;
}

static int module_read_bounded_string(const module_t *module,
                                      const elf64_section_t *sections,
                                      uintptr_t address, char *out,
                                      size_t capacity) {
    if (!address || !capacity ||
        !module_pointer_in_section(module, sections, address, 1u, 0))
        return -1;
    size_t length = 0;
    while (length + 1u < capacity &&
           module_pointer_in_section(module, sections,
                                     address + length, 1u, 0) &&
           ((const char *)address)[length])
        ++length;
    if (length >= capacity ||
        !module_pointer_in_section(module, sections,
                                   address + length, 1u, 0) ||
        ((const char *)address)[length] != 0)
        return -1;
    for (size_t i = 0; i <= length; ++i)
        out[i] = ((const char *)address)[i];
    return 0;
}

static int module_exports_register(module_t *module,
                                   const uint8_t *image,
                                   size_t image_size,
                                   const elf64_section_t *sections,
                                   uint16_t section_count) {
    const uint16_t shstr_index = *(const uint16_t *)(image + 62u);
    if (shstr_index >= section_count) return -1;
    const elf64_section_t *shstr = &sections[shstr_index];
    if (shstr->type != ELF64_SHT_STRTAB ||
        !range_valid(image_size, shstr->offset, shstr->size))
        return -1;
    const char *names = (const char *)(image + shstr->offset);
    for (uint16_t i = 0; i < section_count; ++i) {
        const char *section_name = elf_string(names, (size_t)shstr->size,
                                               sections[i].name);
        if (!section_name) return -1;
        uint32_t flags = 0;
        if (text_equal(section_name, ".dnl_export"))
            flags = 0;
        else if (text_equal(section_name, ".dnl_export_gpl"))
            flags = DNL_KMOD_SYMBOL_GPL_ONLY;
        else
            continue;
        if (!module->sections[i].allocated ||
            sections[i].size % sizeof(module_export_record_t))
            return -1;
        const module_export_record_t *records =
            (const module_export_record_t *)module->sections[i].address;
        const size_t count = (size_t)(sections[i].size /
                                      sizeof(module_export_record_t));
        for (size_t n = 0; n < count; ++n) {
            const uintptr_t name_address = (uintptr_t)records[n].name;
            const uintptr_t symbol_address = (uintptr_t)records[n].address;
            if (!name_address || !symbol_address ||
                !module_pointer_in_section(module, sections, name_address,
                                           1u, 0) ||
                !module_pointer_in_section(module, sections, symbol_address,
                                           1u, 1))
                return -1;
            size_t name_length = 0;
            while (name_length < 128u &&
                   module_pointer_in_section(module, sections,
                       name_address + name_length, 1u, 0) &&
                   ((const char *)name_address)[name_length])
                ++name_length;
            if (!name_length || name_length >= 128u ||
                !module_pointer_in_section(module, sections,
                    name_address + name_length, 1u, 0) ||
                ((const char *)name_address)[name_length] != '\0' ||
                symbol_add((const char *)name_address, symbol_address,
                           flags, "", module->name, 0) != 0)
                return -1;
        }
    }

    /*
     * Linux 7.1+ x86-64 PREL32 export ABI:
     * __ksymtab is an array of three signed 32-bit relative references.
     * __kflagstab is parallel to it; bit 0 marks GPL-only exports.
     */
    const elf64_section_t *linux_ksymtab = 0;
    const elf64_section_t *linux_kflagstab = 0;
    const elf64_section_t *linux_kcrctab = 0;
    for (uint16_t i = 0; i < section_count; ++i) {
        const char *section_name = elf_string(names, (size_t)shstr->size,
                                               sections[i].name);
        if (!section_name) return -1;
        if (text_equal(section_name, "__ksymtab"))
            linux_ksymtab = &sections[i];
        else if (text_equal(section_name, "__kflagstab"))
            linux_kflagstab = &sections[i];
        else if (text_equal(section_name, "__kcrctab"))
            linux_kcrctab = &sections[i];
        else if (text_equal(section_name, "__ksymtab_gpl") ||
                 text_equal(section_name, "__ksymtab_gpl_future") ||
                 text_equal(section_name, "__kcrctab_gpl") ||
                 text_equal(section_name, "__kcrctab_gpl_future"))
            return -1; /* Obsolete split tables are not the 7.1+ ABI. */
    }
    if (linux_ksymtab) {
        if (!module->sections[linux_ksymtab - sections].allocated ||
            linux_ksymtab->size % sizeof(linux_kernel_symbol_rel_t))
            return -1;
        const size_t count = (size_t)(linux_ksymtab->size /
                                      sizeof(linux_kernel_symbol_rel_t));
        if (!linux_kflagstab ||
            !module->sections[linux_kflagstab - sections].allocated ||
            linux_kflagstab->size != count)
            return -1;
        if (linux_kcrctab &&
            (!module->sections[linux_kcrctab - sections].allocated ||
             linux_kcrctab->size != count * sizeof(int32_t)))
            return -1;
        const linux_kernel_symbol_rel_t *records =
            (const linux_kernel_symbol_rel_t *)
                module->sections[linux_ksymtab - sections].address;
        const uint8_t *symbol_flags = (const uint8_t *)
            module->sections[linux_kflagstab - sections].address;
        const int32_t *crc_references = linux_kcrctab
            ? (const int32_t *)module->sections[
                linux_kcrctab - sections].address : 0;
        for (size_t n = 0; n < count; ++n) {
            const uintptr_t record_address =
                (uintptr_t)&records[n];
            const uintptr_t value = module_relative_pointer(
                record_address + offsetof(linux_kernel_symbol_rel_t,
                                         value_offset),
                records[n].value_offset);
            const uintptr_t name_address = module_relative_pointer(
                record_address + offsetof(linux_kernel_symbol_rel_t,
                                         name_offset),
                records[n].name_offset);
            const uintptr_t namespace_address = records[n].namespace_offset
                ? module_relative_pointer(
                    record_address + offsetof(linux_kernel_symbol_rel_t,
                                              namespace_offset),
                    records[n].namespace_offset) : 0;
            char symbol_name[128];
            char namespace_name[128];
            if (!value || !name_address ||
                (symbol_flags[n] & ~1u) ||
                !module_pointer_in_section(module, sections, value, 1u, 0) ||
                module_read_bounded_string(module, sections, name_address,
                                           symbol_name,
                                           sizeof(symbol_name)) != 0 ||
                !symbol_name[0])
                return -1;
            /* Preserve the export namespace for import-time enforcement. */
            namespace_name[0] = 0;
            if (namespace_address &&
                (module_read_bounded_string(module, sections,
                    namespace_address, namespace_name,
                    sizeof(namespace_name)) != 0 ||
                 text_length(namespace_name, sizeof(namespace_name)) >
                    KMOD_NAMESPACE_LEN))
                return -1;
            uint64_t symbol_crc = 0;
            if (crc_references) {
                const uintptr_t crc_address = module_relative_pointer(
                    (uintptr_t)&crc_references[n], crc_references[n]);
                if (!crc_address ||
                    !module_pointer_in_section(module, sections,
                                               crc_address, sizeof(uint32_t), 0))
                    return -1;
                symbol_crc = *(const uint32_t *)crc_address;
                if (!symbol_crc) return -1;
            }
            if (symbol_add(symbol_name, value,
                           (symbol_flags[n] & 1u)
                               ? DNL_KMOD_SYMBOL_GPL_ONLY : 0u,
                           namespace_name, module->name, symbol_crc) != 0)
                return -1;
        }
    } else if (linux_kflagstab || linux_kcrctab) {
        return -1;
    }
    return 0;
}
static int arena_allocate(uint32_t pages, uint64_t alignment,
                          uint32_t *first_out, uintptr_t *address_out) {
    if (!pages || pages > DNL_KMOD_ARENA_PAGES ||
        !alignment || alignment > KMOD_PAGE_SIZE ||
        (alignment & (alignment - 1u)))
        return -1;
    uint64_t arena_flags = lock_arena();
    uint32_t first_found = DNL_KMOD_ARENA_PAGES;
    uintptr_t address_found = 0;
    for (uint32_t first = 0; first <= DNL_KMOD_ARENA_PAGES - pages; ++first) {
        uintptr_t address = (uintptr_t)(KMOD_ARENA_BASE +
            (uint64_t)first * KMOD_PAGE_SIZE);
        if (address & (alignment - 1u)) continue;
        uint32_t n = 0;
        while (n < pages && !arena_used[first + n]) ++n;
        if (n == pages) {
            first_found = first;
            address_found = address;
            for (uint32_t i = 0; i < pages; ++i)
                arena_used[first + i] = 1u;
            break;
        }
        first += n;
    }
    unlock_arena(arena_flags);
    if (first_found == DNL_KMOD_ARENA_PAGES)
        return -1;

    uint32_t mapped = 0;
    for (; mapped < pages; ++mapped) {
        uint64_t physical = pmm_alloc_page();
        if (!physical) break;
        arena_physical[first_found + mapped] = physical;
        if (vmm_remap_page(address_found + (uint64_t)mapped * KMOD_PAGE_SIZE,
                         physical, DNL_VM_PRESENT | DNL_VM_WRITABLE) != 0) {
            (void)pmm_free_page(physical);
            arena_physical[first_found + mapped] = 0;
            break;
        }
        zero_bytes((void *)(address_found + (uint64_t)mapped * KMOD_PAGE_SIZE),
                   KMOD_PAGE_SIZE);
    }
    if (mapped != pages) {
        for (uint32_t i = 0; i < mapped; ++i) {
            (void)vmm_unmap_page(address_found + (uint64_t)i * KMOD_PAGE_SIZE);
            (void)pmm_free_page(arena_physical[first_found + i]);
            arena_physical[first_found + i] = 0;
        }
        arena_flags = lock_arena();
        for (uint32_t i = 0; i < pages; ++i)
            arena_used[first_found + i] = 0;
        unlock_arena(arena_flags);
        return -1;
    }
    *first_out = first_found;
    *address_out = address_found;
    return 0;
}
static void arena_release(uint32_t first, uint32_t pages) {
    if (first >= DNL_KMOD_ARENA_PAGES ||
        pages > DNL_KMOD_ARENA_PAGES - first)
        return;
    for (uint32_t i = 0; i < pages; ++i) {
        uint32_t slot = first + i;
        uintptr_t address = (uintptr_t)(KMOD_ARENA_BASE +
            (uint64_t)slot * KMOD_PAGE_SIZE);
        uint64_t physical = arena_physical[slot];
        if (arena_used[slot]) {
            (void)vmm_unmap_page(address);
            if (physical) (void)pmm_free_page(physical);
            arena_physical[slot] = 0;
        }
    }
    uint64_t arena_flags = lock_arena();
    for (uint32_t i = 0; i < pages; ++i)
        arena_used[first + i] = 0;
    unlock_arena(arena_flags);
}
static void module_memory_release(module_t *module) {
    for (uint32_t i = 0; i < module->section_count; ++i) {
        loaded_section_t *section = &module->sections[i];
        if (section->allocated)
            arena_release(section->first_page, section->page_count);
        zero_bytes(section, sizeof(*section));
    }
}
static int module_add_dependency(module_t *module, const char *name,
                                 size_t length) {
    if (!length || length > KMOD_MAX_NAME ||
        module->dependency_count >= KMOD_MAX_DEPENDENCIES)
        return -1;
    char dependency[KMOD_MAX_NAME + 1u];
    for (size_t i = 0; i < length; ++i)
        dependency[i] = name[i];
    dependency[length] = 0;
    for (uint32_t i = 0; i < module->dependency_count; ++i)
        if (text_equal(module->dependencies[i], dependency))
            return 0;
    if (dnl_kmod_get(dependency) != 0)
        return -1;
    text_copy(module->dependencies[module->dependency_count++],
              sizeof(module->dependencies[0]), dependency,
              sizeof(dependency) - 1u);
    return 0;
}
static void module_dependencies_release(module_t *module) {
    while (module->dependency_count) {
        --module->dependency_count;
        (void)dnl_kmod_put(module->dependencies[module->dependency_count]);
    }
}
static int parse_dependencies(module_t *module, const char *depends) {
    if (!depends || !depends[0]) return 0;
    size_t length = text_length(depends, DNL_LINUX_MODULE_DEPENDS_MAX + 1u);
    if (length > DNL_LINUX_MODULE_DEPENDS_MAX) return -1;
    size_t start = 0;
    for (size_t i = 0; i <= length; ++i) {
        if (depends[i] == ',' || depends[i] == 0) {
            if (i == start || module_add_dependency(module, depends + start,
                                                    i - start) != 0)
                return -1;
            start = i + 1u;
        }
    }
    return 0;
}
static int resolve_module_symbol(module_t *module,
                                 const elf64_symbol_t *symbol,
                                 const char *strings, size_t strings_size,
                                 const elf64_section_t *sections,
                                 const loaded_section_t *loaded,
                                 uintptr_t *result) {
    if (symbol->section_index == ELF64_SHN_UNDEF) {
        const char *name = elf_string(strings, strings_size, symbol->name);
        if (!name || !name[0]) return -1;
        if (module_symbol(module, name, result) == 0)
            return 0;
        if (ELF64_ST_BIND(symbol->info) == ELF64_STB_WEAK) {
            *result = 0;
            return 0;
        }
        return -1;
    }
    if (symbol->section_index == ELF64_SHN_ABS) {
        *result = (uintptr_t)symbol->value;
        return 0;
    }
    if (symbol->section_index >= module->section_count ||
        !loaded[symbol->section_index].allocated ||
        symbol->value > sections[symbol->section_index].size)
        return -1;
    *result = loaded[symbol->section_index].address +
              (uintptr_t)symbol->value;
    return 0;
}
static int apply_relocations(module_t *module, const uint8_t *image,
                             size_t image_size,
                             const elf64_section_t *sections,
                             const loaded_section_t *loaded,
                             uint16_t section_count, uint32_t symtab_index) {
    const elf64_section_t *symtab = &sections[symtab_index];
    const elf64_section_t *strtab = &sections[symtab->link];
    const char *strings = (const char *)(image + strtab->offset);
    const size_t strings_size = (size_t)strtab->size;
    const elf64_symbol_t *symbols =
        (const elf64_symbol_t *)(image + symtab->offset);
    const uint64_t symbol_count = symtab->size / sizeof(elf64_symbol_t);
    for (uint16_t i = 0; i < section_count; ++i) {
        const elf64_section_t *relsec = &sections[i];
        if (relsec->type != ELF64_SHT_RELA) continue;
        if (relsec->info >= section_count ||
            relsec->link != symtab_index ||
            !loaded[relsec->info].allocated ||
            relsec->entry_size != sizeof(elf64_rela_t) ||
            relsec->size % sizeof(elf64_rela_t) ||
            !range_valid(image_size, relsec->offset, relsec->size))
            return -1;
        const elf64_section_t *target = &sections[relsec->info];
        const elf64_rela_t *relas =
            (const elf64_rela_t *)(image + relsec->offset);
        const uint64_t count = relsec->size / sizeof(*relas);
        for (uint64_t n = 0; n < count; ++n) {
            const uint32_t type = ELF64_R_TYPE(relas[n].info);
            const uint32_t symbol_index = ELF64_R_SYM(relas[n].info);
            if (type == R_X86_64_NONE) continue;
            if (symbol_index >= symbol_count) return -1;
            uint32_t width = (type == R_X86_64_64 ||
                              type == R_X86_64_PC64 ||
                              type == R_X86_64_GLOB_DAT ||
                              type == R_X86_64_JUMP_SLOT) ? 8u :
                             (type == R_X86_64_PC32 ||
                              type == R_X86_64_PLT32 ||
                              type == R_X86_64_32 ||
                              type == R_X86_64_32S) ? 4u : 0u;
            if (!width || relas[n].offset > target->size ||
                width > target->size - relas[n].offset)
                return -1;
            uintptr_t symbol_address = 0;
            if (resolve_module_symbol(module, &symbols[symbol_index],
                    strings, strings_size, sections, loaded,
                    &symbol_address) != 0)
                return -1;
            const uint64_t place = loaded[relsec->info].address +
                                   (uintptr_t)relas[n].offset;
            const int64_t addend = relas[n].addend;
            uint8_t *where = (uint8_t *)(uintptr_t)place;
            const uint64_t value = (uint64_t)symbol_address +
                                   (uint64_t)addend;
            if (type == R_X86_64_64 || type == R_X86_64_GLOB_DAT ||
                type == R_X86_64_JUMP_SLOT) {
                *(uint64_t *)where = value;
            } else if (type == R_X86_64_PC64) {
                *(int64_t *)where = (int64_t)(value - place);
            } else if (type == R_X86_64_PC32 || type == R_X86_64_PLT32) {
                const int64_t displacement =
                    (int64_t)(symbol_address + (uintptr_t)addend - place);
                if (displacement < INT32_MIN || displacement > INT32_MAX)
                    return -1;
                *(int32_t *)where = (int32_t)displacement;
            } else if (type == R_X86_64_32) {
                if (value > UINT32_MAX) return -1;
                *(uint32_t *)where = (uint32_t)value;
            } else if (type == R_X86_64_32S) {
                const int64_t signed_value = (int64_t)value;
                if (signed_value < INT32_MIN || signed_value > INT32_MAX)
                    return -1;
                *(int32_t *)where = (int32_t)signed_value;
            }
            ++module->relocation_count;
        }
    }
    return 0;
}
static int protect_module_sections(module_t *module,
                                   const elf64_section_t *sections) {
    for (uint32_t i = 0; i < module->section_count; ++i) {
        loaded_section_t *section = &module->sections[i];
        if (!section->allocated) continue;
        const uint64_t flags = sections[i].flags;
        if ((flags & (ELF64_SHF_WRITE | ELF64_SHF_EXECINSTR)) ==
            (ELF64_SHF_WRITE | ELF64_SHF_EXECINSTR))
            return -1;
        uint64_t vm_flags = DNL_VM_PRESENT;
        if (flags & ELF64_SHF_WRITE) vm_flags |= DNL_VM_WRITABLE;
        if (flags & ELF64_SHF_EXECINSTR) vm_flags |= DNL_VM_EXECUTABLE;
        for (uint32_t p = 0; p < section->page_count; ++p)
            if (vmm_protect_page(section->address +
                    (uint64_t)p * KMOD_PAGE_SIZE, vm_flags) != 0)
                return -1;
    }
    return 0;
}
static int module_load_image(module_t *module, const void *module_image,
                             size_t image_size, const char *parameters) {
    dnl_linux_module_info_t info;
    if (dnl_linux_module_inspect(module_image, image_size, &info) != DNL_KMOD_OK)
        return -1;
    const uint8_t *image = (const uint8_t *)module_image;
    const uint16_t eh_shnum = *(const uint16_t *)(image + 60);
    const uint64_t shoff = *(const uint64_t *)(image + 40);
    const elf64_section_t *sections =
        (const elf64_section_t *)(image + shoff);
    if (eh_shnum > DNL_KMOD_MAX_SECTIONS ||
        !range_valid(image_size, shoff,
                     (uint64_t)eh_shnum * sizeof(elf64_section_t)))
        return -1;

    uint32_t symtab_index = UINT32_MAX;
    for (uint16_t i = 0; i < eh_shnum; ++i) {
        const elf64_section_t *s = &sections[i];
        if (s->type == ELF64_SHT_SYMTAB) {
            if (symtab_index != UINT32_MAX) return -1;
            symtab_index = i;
        }
    }
    if (symtab_index == UINT32_MAX) return -1;
    const elf64_section_t *symtab = &sections[symtab_index];
    if (symtab->link >= eh_shnum ||
        sections[symtab->link].type != ELF64_SHT_STRTAB ||
        symtab->entry_size != sizeof(elf64_symbol_t) ||
        symtab->size % sizeof(elf64_symbol_t) ||
        !range_valid(image_size, symtab->offset, symtab->size) ||
        !range_valid(image_size, sections[symtab->link].offset,
                     sections[symtab->link].size))
        return -1;

    module->section_count = eh_shnum;
    text_copy(module->name, sizeof(module->name), info.name,
              sizeof(info.name) - 1u);
    text_copy(module->license, sizeof(module->license), info.license,
              sizeof(info.license) - 1u);
    text_copy(module->version, sizeof(module->version), info.version,
              sizeof(info.version) - 1u);
    text_copy(module->vermagic, sizeof(module->vermagic), info.vermagic,
              sizeof(info.vermagic) - 1u);
    module->import_namespace_count = info.import_namespace_count;
    for (uint8_t i = 0; i < info.import_namespace_count; ++i)
        text_copy(module->import_namespaces[i],
                  sizeof(module->import_namespaces[i]),
                  info.import_namespaces[i], KMOD_NAMESPACE_LEN);
    /*
     * Module ABI is configuration-specific. Accept only the exact release,
     * SMP, unload and architecture profile this kernel currently implements.
     * In particular, PREEMPT and MODVERSIONS profiles are not silently mixed.
     */
    if (!module->name[0] ||
        !text_equal(module->vermagic, DNL_LINUX_COMPAT_VERMAGIC))
        return -1;
    if (parse_dependencies(module, info.depends) != 0)
        return -1;

    /* Linux CONFIG_MODVERSIONS: unsigned long crc + char name[56]. */
    const uint16_t shstr_index = *(const uint16_t *)(image + 62u);
    if (shstr_index >= eh_shnum) return -1;
    const elf64_section_t *shstr = &sections[shstr_index];
    if (shstr->type != ELF64_SHT_STRTAB ||
        !range_valid(image_size, shstr->offset, shstr->size))
        return -1;
    const char *section_names = (const char *)(image + shstr->offset);
    const elf64_section_t *basic_versions = 0;
    const elf64_section_t *extended_names = 0;
    const elf64_section_t *extended_crcs = 0;
    for (uint16_t i = 0; i < eh_shnum; ++i) {
        const char *section_name = elf_string(section_names,
            (size_t)shstr->size, sections[i].name);
        if (!section_name) return -1;
        if (text_equal(section_name, "__versions")) basic_versions = &sections[i];
        else if (text_equal(section_name, "__version_ext_names"))
            extended_names = &sections[i];
        else if (text_equal(section_name, "__version_ext_crcs"))
            extended_crcs = &sections[i];
    }

    if (basic_versions && (extended_names || extended_crcs)) return -1;
    if (basic_versions) {
        if (basic_versions->type == ELF64_SHT_NOBITS ||
            basic_versions->size % sizeof(linux_modversion_info_t) ||
            !range_valid(image_size, basic_versions->offset,
                         basic_versions->size))
            return -1;
        module->versions = (const linux_modversion_info_t *)
            (image + basic_versions->offset);
        module->version_count = (uint32_t)(basic_versions->size /
            sizeof(linux_modversion_info_t));
        module->has_modversions = 1u;
        for (uint32_t n = 0; n < module->version_count; ++n) {
            const linux_modversion_info_t *entry = &module->versions[n];
            if (!entry->crc ||
                text_length(entry->name, LINUX_MODULE_NAME_LEN) ==
                    LINUX_MODULE_NAME_LEN)
                return -1;
            for (uint32_t prior = 0; prior < n; ++prior)
                if (text_equal(entry->name, module->versions[prior].name))
                    return -1;
        }
    } else if (extended_names || extended_crcs) {
        if (!extended_names || !extended_crcs ||
            extended_names->type == ELF64_SHT_NOBITS ||
            extended_crcs->type == ELF64_SHT_NOBITS ||
            extended_crcs->size % sizeof(uint32_t) ||
            !range_valid(image_size, extended_names->offset,
                         extended_names->size) ||
            !range_valid(image_size, extended_crcs->offset,
                         extended_crcs->size))
            return -1;
        module->version_ext_names =
            (const char *)(image + extended_names->offset);
        module->version_ext_crcs =
            (const uint32_t *)(image + extended_crcs->offset);
        module->version_ext_count =
            (uint32_t)(extended_crcs->size / sizeof(uint32_t));
        module->version_ext_names_size = (size_t)extended_names->size;
        module->has_extended_modversions = 1u;
        const char *cursor = module->version_ext_names;
        size_t remaining = (size_t)extended_names->size;
        for (uint32_t n = 0; n < module->version_ext_count; ++n) {
            size_t length = text_length(cursor, remaining);
            if (!length || length == remaining || !module->version_ext_crcs[n])
                return -1;
            const char *prior_name = module->version_ext_names;
            size_t prior_remaining = (size_t)extended_names->size;
            for (uint32_t prior = 0; prior < n; ++prior) {
                size_t prior_length = text_length(prior_name, prior_remaining);
                if (!prior_length || prior_length == prior_remaining)
                    return -1;
                if (text_equal(cursor, prior_name)) return -1;
                prior_name += prior_length + 1u;
                prior_remaining -= prior_length + 1u;
            }
            cursor += length + 1u;
            remaining -= length + 1u;
        }
        if (remaining != 0u) return -1;
    }

    for (uint16_t i = 0; i < eh_shnum; ++i) {
        const elf64_section_t *s = &sections[i];
        if (!(s->flags & ELF64_SHF_ALLOC) || !s->size) continue;
        if (s->alignment > KMOD_PAGE_SIZE ||
            (s->alignment && (s->alignment & (s->alignment - 1u))) ||
            s->size > (uint64_t)DNL_KMOD_ARENA_PAGES * KMOD_PAGE_SIZE)
            return -1;
        uint64_t align = s->alignment ? s->alignment : 1u;
        uint32_t pages = (uint32_t)((s->size + KMOD_PAGE_SIZE - 1u) /
                                    KMOD_PAGE_SIZE);
        uint32_t first = 0;
        uintptr_t address = 0;
        if (arena_allocate(pages, align, &first, &address) != 0)
            return -1;
        module->sections[i].allocated = 1;
        module->sections[i].first_page = first;
        module->sections[i].page_count = pages;
        module->sections[i].address = address;
        if (s->type != ELF64_SHT_NOBITS) {
            if (!range_valid(image_size, s->offset, s->size))
                return -1;
            const uint8_t *src = image + s->offset;
            uint8_t *dst = (uint8_t *)address;
            for (uint64_t n = 0; n < s->size; ++n) dst[n] = src[n];
        }
    }
    if (apply_relocations(module, image, image_size, sections,
                          module->sections, eh_shnum, symtab_index) != 0)
        return -1;
    if (module_apply_parameters(module, sections, eh_shnum, section_names,
                                (size_t)shstr->size, parameters) != 0)
        return -1;
    if (protect_module_sections(module, sections) != 0)
        return -1;

    const elf64_symbol_t *symbols =
        (const elf64_symbol_t *)(image + symtab->offset);
    const uint64_t symbol_count = symtab->size / sizeof(*symbols);
    const elf64_section_t *strings_section = &sections[symtab->link];
    const char *strings = (const char *)(image + strings_section->offset);
    for (uint64_t i = 0; i < symbol_count; ++i) {
        const elf64_symbol_t *symbol = &symbols[i];
        if (ELF64_ST_BIND(symbol->info) == ELF64_STB_LOCAL ||
            symbol->section_index == ELF64_SHN_UNDEF ||
            symbol->section_index == ELF64_SHN_ABS)
            continue;
        const char *name = elf_string(strings, (size_t)strings_section->size,
                                      symbol->name);
        if (!name || !name[0] || symbol->section_index >= eh_shnum ||
            !module->sections[symbol->section_index].allocated)
            continue;
        /* Module-to-module exports are intentionally not global yet. */
    }

    uintptr_t init_address = 0, exit_address = 0;
    for (uint64_t i = 0; i < symbol_count; ++i) {
        const elf64_symbol_t *symbol = &symbols[i];
        const char *name = elf_string(strings, (size_t)strings_section->size,
                                      symbol->name);
        if (!name) return -1;
        if (symbol->section_index == ELF64_SHN_UNDEF) continue;
        if (text_equal(name, "init_module")) {
            if (resolve_module_symbol(module, symbol, strings,
                    (size_t)strings_section->size, sections,
                    module->sections, &init_address) != 0)
                return -1;
        } else if (text_equal(name, "cleanup_module")) {
            if (resolve_module_symbol(module, symbol, strings,
                    (size_t)strings_section->size, sections,
                    module->sections, &exit_address) != 0)
                return -1;
        }
    }
    if (exit_address)
        module->exit_function = (void (*)(void))exit_address;
    /*
     * Do not expose symbols while this module is still LOADING. A concurrent
     * loader could otherwise resolve an export but fail to acquire its owner
     * reference (dnl_kmod_get only accepts LIVE modules).
     */
    if (init_address) {
        int (*init_function)(void) = (int (*)(void))init_address;
        if (init_function() != 0)
            return -1;
    }
    /* From here onward, post-init failures must execute module cleanup. */
    module->initialized = 1u;
    if (module_exports_register(module, image, image_size,
                                sections, eh_shnum) != 0)
        return -1;
    return 0;
}

int dnl_kmod_init(void) {
    if (manager_ready) return 0;
    zero_bytes(modules, sizeof(modules));
    zero_bytes(exported_symbols, sizeof(exported_symbols));
    zero_bytes(arena_used, sizeof(arena_used));
    zero_bytes(arena_physical, sizeof(arena_physical));
    exported_count = 0;
    pmm_reserve_range(KMOD_ARENA_BASE,
                      (uint64_t)DNL_KMOD_ARENA_PAGES * KMOD_PAGE_SIZE);
    manager_ready = 1;
    /* Small, explicit DNX kernel ABI. Linux-only symbols are not fabricated. */
#define EXPORT_KERNEL_SYMBOL(fn) \
    (void)symbol_add(#fn, (uintptr_t)(fn), 0, "", 0, 0)
    EXPORT_KERNEL_SYMBOL(dnl_device_init);
    EXPORT_KERNEL_SYMBOL(dnl_device_register);
    EXPORT_KERNEL_SYMBOL(dnl_device_unregister);
    EXPORT_KERNEL_SYMBOL(dnl_device_find_ref);
    EXPORT_KERNEL_SYMBOL(dnl_device_put);
    EXPORT_KERNEL_SYMBOL(dnl_device_count);
    EXPORT_KERNEL_SYMBOL(dnl_block_device_init);
    EXPORT_KERNEL_SYMBOL(dnl_block_read);
    EXPORT_KERNEL_SYMBOL(dnl_block_write);
    EXPORT_KERNEL_SYMBOL(dnl_block_flush);
    EXPORT_KERNEL_SYMBOL(dnl_partition_scan);
    EXPORT_KERNEL_SYMBOL(kmalloc);
    EXPORT_KERNEL_SYMBOL(kcalloc);
    EXPORT_KERNEL_SYMBOL(kfree);
    EXPORT_KERNEL_SYMBOL(dnl_kmod_get);
    EXPORT_KERNEL_SYMBOL(dnl_kmod_put);
    EXPORT_KERNEL_SYMBOL(request_irq);
    EXPORT_KERNEL_SYMBOL(request_threaded_irq);
    EXPORT_KERNEL_SYMBOL(free_irq);
    EXPORT_KERNEL_SYMBOL(synchronize_irq);
    EXPORT_KERNEL_SYMBOL(dnl_spinlock_init);
    EXPORT_KERNEL_SYMBOL(dnl_spin_lock_irqsave);
    EXPORT_KERNEL_SYMBOL(dnl_spin_unlock_irqrestore);
    EXPORT_KERNEL_SYMBOL(dnl_ioremap);
    EXPORT_KERNEL_SYMBOL(dnl_iounmap);
    EXPORT_KERNEL_SYMBOL(dnl_dma_alloc_coherent);
    EXPORT_KERNEL_SYMBOL(dnl_dma_free_coherent);
    EXPORT_KERNEL_SYMBOL(dnl_dma_map_single);
    EXPORT_KERNEL_SYMBOL(dnl_dma_unmap_single);
    EXPORT_KERNEL_SYMBOL(dnl_dma_sync_single_for_cpu);
    EXPORT_KERNEL_SYMBOL(dnl_dma_sync_single_for_device);
    EXPORT_KERNEL_SYMBOL(dnl_pci_config_read8);
    EXPORT_KERNEL_SYMBOL(dnl_pci_config_read16);
    EXPORT_KERNEL_SYMBOL(dnl_pci_config_read32);
    EXPORT_KERNEL_SYMBOL(dnl_pci_config_write16);
    EXPORT_KERNEL_SYMBOL(dnl_pci_config_write32);
    EXPORT_KERNEL_SYMBOL(dnl_pci_device_count);
    EXPORT_KERNEL_SYMBOL(dnl_pci_device_get);
    EXPORT_KERNEL_SYMBOL(dnl_pci_bar_decode);
    EXPORT_KERNEL_SYMBOL(dnl_pci_bar_size);
    EXPORT_KERNEL_SYMBOL(dnl_pci_enable_device);
    EXPORT_KERNEL_SYMBOL(dnl_pci_set_master);
    EXPORT_KERNEL_SYMBOL(dnl_pci_iomap);
    EXPORT_KERNEL_SYMBOL(dnl_pci_iounmap);
    EXPORT_KERNEL_SYMBOL(pci_register_driver);
    EXPORT_KERNEL_SYMBOL(pci_unregister_driver);
    EXPORT_KERNEL_SYMBOL(pci_enable_device);
    EXPORT_KERNEL_SYMBOL(pci_set_master);
    EXPORT_KERNEL_SYMBOL(pci_iomap);
    EXPORT_KERNEL_SYMBOL(pci_iounmap);
    EXPORT_KERNEL_SYMBOL(pci_resource_start);
    EXPORT_KERNEL_SYMBOL(pci_resource_len);
    EXPORT_KERNEL_SYMBOL(pci_read_config_byte);
    EXPORT_KERNEL_SYMBOL(pci_read_config_word);
    EXPORT_KERNEL_SYMBOL(pci_read_config_dword);
    EXPORT_KERNEL_SYMBOL(pci_write_config_word);
    EXPORT_KERNEL_SYMBOL(pci_write_config_dword);
    EXPORT_KERNEL_SYMBOL(dnl_init_work);
    EXPORT_KERNEL_SYMBOL(alloc_workqueue);
    EXPORT_KERNEL_SYMBOL(create_singlethread_workqueue);
    EXPORT_KERNEL_SYMBOL(create_workqueue);
    EXPORT_KERNEL_SYMBOL(destroy_workqueue);
    EXPORT_KERNEL_SYMBOL(queue_work);
    EXPORT_KERNEL_SYMBOL(schedule_work);
    EXPORT_KERNEL_SYMBOL(flush_work);
    EXPORT_KERNEL_SYMBOL(flush_workqueue);
    EXPORT_KERNEL_SYMBOL(cancel_work_sync);
    EXPORT_KERNEL_SYMBOL(work_pending);
    EXPORT_KERNEL_SYMBOL(flush_scheduled_work);
    EXPORT_KERNEL_SYMBOL(init_completion);
    EXPORT_KERNEL_SYMBOL(reinit_completion);
    EXPORT_KERNEL_SYMBOL(complete);
    EXPORT_KERNEL_SYMBOL(complete_all);
    EXPORT_KERNEL_SYMBOL(wait_for_completion);
    EXPORT_KERNEL_SYMBOL(try_wait_for_completion);
    EXPORT_KERNEL_SYMBOL(completion_done);
    EXPORT_KERNEL_SYMBOL(printk);
#undef EXPORT_KERNEL_SYMBOL
    return 0;
}

int dnl_kmod_self_test(void) {
    if (!manager_ready) return -1;
    uint32_t first = 0;
    uintptr_t address = 0;
    if (arena_allocate(1u, KMOD_PAGE_SIZE, &first, &address) != 0)
        return -1;
    volatile uint64_t *word = (volatile uint64_t *)address;
    *word = 0x444e584d4f44554cull;
    int result = vmm_protect_page(address,
        DNL_VM_PRESENT | DNL_VM_EXECUTABLE);
    if (result == 0 && *word != 0x444e584d4f44554cull)
        result = -1;
    arena_release(first, 1u);
    if (result == 0 && vmm_translate(address) != 0)
        result = -1;
    return result;
}

int dnl_kmod_load_with_params(const void *image, size_t image_size,
                              const char *parameters,
                              char *loaded_name, size_t loaded_name_capacity) {
    if (!manager_ready || !image || !image_size) return -1;
    dnl_linux_module_info_t info;
    if (dnl_linux_module_inspect(image, image_size, &info) != DNL_KMOD_OK ||
        !info.name[0])
        return -1;

    uint64_t lock = lock_manager();
    for (uint32_t i = 0; i < DNL_KMOD_MAX_MODULES; ++i) {
        if (modules[i].state != DNL_KMOD_STATE_EMPTY &&
            modules[i].state != DNL_KMOD_STATE_FAILED &&
            text_equal(modules[i].name, info.name)) {
            unlock_manager(lock);
            return -1;
        }
    }
    module_t *module = 0;
    for (uint32_t i = 0; i < DNL_KMOD_MAX_MODULES; ++i)
        if (modules[i].state == DNL_KMOD_STATE_EMPTY ||
            modules[i].state == DNL_KMOD_STATE_FAILED) {
            module = &modules[i];
            break;
        }
    if (!module) {
        unlock_manager(lock);
        return -1;
    }
    zero_bytes(module, sizeof(*module));
    text_copy(module->name, sizeof(module->name), info.name,
              sizeof(info.name) - 1u);
    module->state = DNL_KMOD_STATE_LOADING;
    unlock_manager(lock);

    const int result = module_load_image(module, image, image_size, parameters);
    if (result != 0) {
        module_exports_remove(module->name);
        if (module->initialized && module->exit_function)
            module->exit_function();
        module->initialized = 0u;
        module_dependencies_release(module);
        module_memory_release(module);
        lock = lock_manager();
        zero_bytes(module, sizeof(*module));
        unlock_manager(lock);
        return -1;
    }

    lock = lock_manager();
    module->state = DNL_KMOD_STATE_LIVE;
    if (loaded_name && loaded_name_capacity)
        text_copy(loaded_name, loaded_name_capacity, module->name,
                  sizeof(module->name) - 1u);
    unlock_manager(lock);
    return 0;
}

int dnl_kmod_load(const void *image, size_t image_size,
                  char *loaded_name, size_t loaded_name_capacity) {
    return dnl_kmod_load_with_params(image, image_size, 0,
                                     loaded_name, loaded_name_capacity);
}

int dnl_kmod_unload(const char *name) {
    if (!manager_ready || !name) return -1;
    uint64_t lock = lock_manager();
    module_t *module = module_find_locked(name);
    if (!module || module->references) {
        unlock_manager(lock);
        return -1;
    }
    module->state = DNL_KMOD_STATE_GOING;
    unlock_manager(lock);

    /* Stop future symbol lookups before running exit code or freeing pages. */
    module_exports_remove(module->name);
    if (module->exit_function)
        module->exit_function();
    module_dependencies_release(module);
    module_memory_release(module);

    lock = lock_manager();
    zero_bytes(module, sizeof(*module));
    unlock_manager(lock);
    return 0;
}
int dnl_kmod_get(const char *name) {
    if (!manager_ready || !name) return -1;
    uint64_t lock = lock_manager();
    module_t *module = module_find_locked(name);
    if (!module || module->references == UINT32_MAX) {
        unlock_manager(lock);
        return -1;
    }
    ++module->references;
    unlock_manager(lock);
    return 0;
}
int dnl_kmod_put(const char *name) {
    if (!manager_ready || !name) return -1;
    uint64_t lock = lock_manager();
    module_t *module = module_find_locked(name);
    if (!module || !module->references) {
        unlock_manager(lock);
        return -1;
    }
    --module->references;
    unlock_manager(lock);
    return 0;
}
int dnl_kmod_find(const char *name, dnl_kmod_status_info_t *info) {
    if (!manager_ready || !name || !info) return -1;
    uint64_t lock = lock_manager();
    module_t *module = module_find_locked(name);
    if (!module) {
        unlock_manager(lock);
        return -1;
    }
    text_copy(info->name, sizeof(info->name), module->name,
              sizeof(module->name) - 1u);
    text_copy(info->license, sizeof(info->license), module->license,
              sizeof(module->license) - 1u);
    text_copy(info->version, sizeof(info->version), module->version,
              sizeof(module->version) - 1u);
    text_copy(info->vermagic, sizeof(info->vermagic), module->vermagic,
              sizeof(module->vermagic) - 1u);
    info->references = module->references;
    info->section_count = module->section_count;
    info->relocation_count = module->relocation_count;
    info->state = module->state;
    unlock_manager(lock);
    return 0;
}
uint32_t dnl_kmod_count(void) {
    if (!manager_ready) return 0;
    uint32_t count = 0;
    uint64_t lock = lock_manager();
    for (uint32_t i = 0; i < DNL_KMOD_MAX_MODULES; ++i)
        if (modules[i].state == DNL_KMOD_STATE_LIVE) ++count;
    unlock_manager(lock);
    return count;
}
