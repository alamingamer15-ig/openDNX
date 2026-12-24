#include "modules/linux_elf64.h"

#define ELF_MAGIC_0 0x7fu
#define ELF_MAGIC_1 'E'
#define ELF_MAGIC_2 'L'
#define ELF_MAGIC_3 'F'
#define ELFCLASS64 2u
#define ELFDATA2LSB 1u
#define ET_REL 1u
#define EM_X86_64 62u
#define SHT_SYMTAB 2u
#define SHT_STRTAB 3u
#define SHT_RELA 4u
#define SHT_NOBITS 8u
#define SHF_COMPRESSED 0x800u
#define SHN_UNDEF 0u
#define SHN_XINDEX 0xffffu
#define ELF64_ST_BIND(i) ((uint8_t)(i) >> 4)
#define ELF64_R_SYM(i) ((uint32_t)((i) >> 32))
#define STB_GLOBAL 1u
#define STB_WEAK 2u

typedef struct __attribute__((packed)) {
    uint8_t ident[16];
    uint16_t type, machine;
    uint32_t version;
    uint64_t entry, phoff, shoff;
    uint32_t flags;
    uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
} elf64_ehdr_t;
typedef struct __attribute__((packed)) {
    uint32_t name, type;
    uint64_t flags, addr, offset, size;
    uint32_t link, info;
    uint64_t addralign, entsize;
} elf64_shdr_t;
typedef struct __attribute__((packed)) {
    uint32_t name;
    uint8_t info, other;
    uint16_t shndx;
    uint64_t value, size;
} elf64_sym_t;
typedef struct __attribute__((packed)) {
    uint64_t offset, info;
    int64_t addend;
} elf64_rela_t;

static int range_ok(size_t total, uint64_t offset, uint64_t length) {
    return offset <= (uint64_t)total &&
           length <= (uint64_t)total - offset;
}
static const char *bounded_string(const char *table, size_t size,
                                  uint32_t offset) {
    if (!table || offset >= size) return 0;
    for (size_t i = offset; i < size; ++i)
        if (table[i] == '\0') return table + offset;
    return 0;
}
static size_t bounded_length(const char *s, size_t maximum) {
    size_t n = 0;
    while (n < maximum && s[n]) ++n;
    return n;
}
static int string_equals(const char *left, const char *right) {
    size_t i = 0;
    while (left[i] && right[i] && left[i] == right[i]) ++i;
    return left[i] == '\0' && right[i] == '\0';
}
static int key_matches(const char *cursor, size_t key_length, const char *key) {
    for (size_t i = 0; i < key_length; ++i)
        if (cursor[i] != key[i]) return 0;
    return key[key_length] == '\0';
}
static void copy_field(char *out, size_t capacity,
                       const char *value, size_t value_capacity) {
    if (!capacity) return;
    size_t n = bounded_length(value, value_capacity);
    if (n >= capacity) n = capacity - 1u;
    for (size_t i = 0; i < n; ++i) out[i] = value[i];
    out[n] = '\0';
}
static int section_name_equals(const char *names, size_t names_size,
                               uint32_t offset, const char *wanted) {
    const char *name = bounded_string(names, names_size, offset);
    return name && string_equals(name, wanted);
}
static int parse_modinfo(const uint8_t *image, const elf64_shdr_t *section,
                         dnl_linux_module_info_t *info) {
    const char *cursor = (const char *)(image + section->offset);
    size_t remaining = (size_t)section->size;
    while (remaining) {
        size_t length = bounded_length(cursor, remaining);
        if (length == remaining) return -1;
        size_t key_length = 0;
        while (key_length < length && cursor[key_length] != '=') ++key_length;
        if (key_length < length) {
            const char *value = cursor + key_length + 1u;
            size_t value_length = length - key_length - 1u;
#define KEY_IS(k) (key_length == sizeof(k) - 1u && key_matches(cursor, key_length, k))
            if (KEY_IS("name"))
                copy_field(info->name, sizeof(info->name), value, value_length);
            else if (KEY_IS("license"))
                copy_field(info->license, sizeof(info->license), value, value_length);
            else if (KEY_IS("version"))
                copy_field(info->version, sizeof(info->version), value, value_length);
            else if (KEY_IS("vermagic"))
                copy_field(info->vermagic, sizeof(info->vermagic), value, value_length);
            else if (KEY_IS("depends"))
                copy_field(info->depends, sizeof(info->depends), value, value_length);
            else if (KEY_IS("import_ns")) {
                if (!value_length ||
                    value_length > DNL_LINUX_MODULE_NAMESPACE_MAX ||
                    info->import_namespace_count >=
                        DNL_LINUX_MODULE_MAX_IMPORT_NAMESPACES)
                    return -1;
                for (uint8_t i = 0; i < info->import_namespace_count; ++i)
                    if (string_equals(info->import_namespaces[i], value))
                        return -1;
                char *destination =
                    info->import_namespaces[info->import_namespace_count++];
                for (size_t i = 0; i < value_length; ++i)
                    destination[i] = value[i];
                destination[value_length] = '\0';
            }
#undef KEY_IS
        }
        cursor += length + 1u;
        remaining -= length + 1u;
    }
    return 0;
}

dnl_kmod_status_t dnl_linux_module_inspect(
    const void *module_image, size_t image_size,
    dnl_linux_module_info_t *info) {
    if (!module_image || !info) return DNL_KMOD_E_ARGUMENT;
    const uint8_t *image = (const uint8_t *)module_image;
    if (image_size < sizeof(elf64_ehdr_t)) return DNL_KMOD_E_TRUNCATED;
    const elf64_ehdr_t *eh = (const elf64_ehdr_t *)image;
    if (eh->ident[0] != ELF_MAGIC_0 || eh->ident[1] != ELF_MAGIC_1 ||
        eh->ident[2] != ELF_MAGIC_2 || eh->ident[3] != ELF_MAGIC_3 ||
        eh->ident[4] != ELFCLASS64 || eh->ident[5] != ELFDATA2LSB ||
        eh->type != ET_REL || eh->version != 1u ||
        eh->ehsize != sizeof(elf64_ehdr_t))
        return DNL_KMOD_E_FORMAT;
    if (eh->machine != EM_X86_64) return DNL_KMOD_E_ARCH;
    if (!eh->shnum || eh->shnum == SHN_XINDEX ||
        eh->shentsize != sizeof(elf64_shdr_t) ||
        eh->shstrndx == SHN_XINDEX || eh->shstrndx >= eh->shnum ||
        !range_ok(image_size, eh->shoff,
                  (uint64_t)eh->shnum * sizeof(elf64_shdr_t)))
        return DNL_KMOD_E_SECTIONS;

    const elf64_shdr_t *sections =
        (const elf64_shdr_t *)(image + eh->shoff);
    const elf64_shdr_t *names_section = &sections[eh->shstrndx];
    if (names_section->type != SHT_STRTAB ||
        !range_ok(image_size, names_section->offset, names_section->size))
        return DNL_KMOD_E_SECTIONS;
    const char *section_names = (const char *)(image + names_section->offset);
    size_t section_names_size = (size_t)names_section->size;
    for (uint16_t i = 0; i < eh->shnum; ++i) {
        const elf64_shdr_t *s = &sections[i];
        if (s->type != SHT_NOBITS &&
            !range_ok(image_size, s->offset, s->size))
            return DNL_KMOD_E_SECTIONS;
        if (s->flags & SHF_COMPRESSED) return DNL_KMOD_E_SECTIONS;
        if (!bounded_string(section_names, section_names_size, s->name))
            return DNL_KMOD_E_SECTIONS;
    }

    for (size_t i = 0; i < sizeof(*info); ++i)
        ((uint8_t *)info)[i] = 0;
    info->section_count = eh->shnum;
    const elf64_shdr_t *symtab = 0;
    const elf64_shdr_t *modinfo = 0;
    for (uint16_t i = 0; i < eh->shnum; ++i) {
        const elf64_shdr_t *s = &sections[i];
        if (s->type == SHT_SYMTAB) {
            if (symtab) return DNL_KMOD_E_SYMBOLS;
            symtab = s;
        }
        if (section_name_equals(section_names, section_names_size,
                                s->name, ".modinfo"))
            modinfo = s;
    }
    if (!symtab || symtab->entsize != sizeof(elf64_sym_t) ||
        symtab->size % sizeof(elf64_sym_t) ||
        symtab->link >= eh->shnum ||
        sections[symtab->link].type != SHT_STRTAB)
        return DNL_KMOD_E_SYMBOLS;

    const elf64_shdr_t *strtab = &sections[symtab->link];
    const char *strings = (const char *)(image + strtab->offset);
    size_t strings_size = (size_t)strtab->size;
    const elf64_sym_t *symbols =
        (const elf64_sym_t *)(image + symtab->offset);
    size_t symbol_count = (size_t)(symtab->size / sizeof(elf64_sym_t));
    if (symbol_count > UINT32_MAX) return DNL_KMOD_E_SYMBOLS;
    info->symbol_count = (uint32_t)symbol_count;
    for (size_t i = 0; i < symbol_count; ++i) {
        const elf64_sym_t *sym = &symbols[i];
        const char *name = bounded_string(strings, strings_size, sym->name);
        if (!name) return DNL_KMOD_E_SYMBOLS;
        if (sym->shndx == SHN_UNDEF ||
            (ELF64_ST_BIND(sym->info) != STB_GLOBAL &&
             ELF64_ST_BIND(sym->info) != STB_WEAK))
            continue;
        if (string_equals(name, "init_module")) info->has_init_module = 1u;
        else if (string_equals(name, "cleanup_module"))
            info->has_cleanup_module = 1u;
    }

    uint32_t symtab_index = (uint32_t)(symtab - sections);
    for (uint16_t i = 0; i < eh->shnum; ++i) {
        const elf64_shdr_t *s = &sections[i];
        if (s->type != SHT_RELA) continue;
        if (s->entsize != sizeof(elf64_rela_t) ||
            s->size % sizeof(elf64_rela_t) ||
            s->link != symtab_index || s->info >= eh->shnum)
            return DNL_KMOD_E_RELOCATIONS;
        const elf64_shdr_t *target = &sections[s->info];
        const elf64_rela_t *relas =
            (const elf64_rela_t *)(image + s->offset);
        uint64_t count = s->size / sizeof(elf64_rela_t);
        if (count > UINT32_MAX - info->relocation_count)
            return DNL_KMOD_E_RELOCATIONS;
        for (uint64_t n = 0; n < count; ++n)
            if (ELF64_R_SYM(relas[n].info) >= symbol_count ||
                relas[n].offset > target->size)
                return DNL_KMOD_E_RELOCATIONS;
        info->relocation_count += (uint32_t)count;
        ++info->relocation_section_count;
    }

    if (modinfo && parse_modinfo(image, modinfo, info) != 0)
        return DNL_KMOD_E_METADATA;
    for (uint16_t i = 0; i < eh->shnum; ++i) {
        if (section_name_equals(section_names, section_names_size,
                                sections[i].name, "__versions") ||
            section_name_equals(section_names, section_names_size,
                                sections[i].name, "__version_ext_names") ||
            section_name_equals(section_names, section_names_size,
                                sections[i].name, "__version_ext_crcs"))
            info->has_modversions = 1u;
    }
    return DNL_KMOD_OK;
}
