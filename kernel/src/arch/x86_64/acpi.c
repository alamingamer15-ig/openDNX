#include "arch/x86_64/acpi.h"

typedef struct __attribute__((packed)) {
    char signature[8];
    uint8_t checksum, oem_id[6], revision;
    uint32_t rsdt_address;
} rsdp_v1_t;
typedef struct __attribute__((packed)) {
    rsdp_v1_t first;
    uint32_t length;
    uint64_t xsdt_address;
    uint8_t extended_checksum, reserved[3];
} rsdp_v2_t;
typedef struct __attribute__((packed)) {
    char signature[4];
    uint32_t length;
    uint8_t revision, checksum;
    uint8_t oem_id[6], oem_table_id[8];
    uint32_t oem_revision, creator_id, creator_revision;
} acpi_sdt_t;
typedef struct __attribute__((packed)) {
    acpi_sdt_t header;
    uint32_t local_apic_address, flags;
} madt_t;

static uint8_t checksum(const void *ptr, uint32_t length) {
    const uint8_t *p = (const uint8_t *)ptr;
    uint8_t sum = 0;
    for (uint32_t i = 0; i < length; ++i) sum = (uint8_t)(sum + p[i]);
    return sum;
}
static int signature(const char *a, const char *b, uint32_t n) {
    for (uint32_t i = 0; i < n; ++i) if (a[i] != b[i]) return 0;
    return 1;
}
static const rsdp_v2_t *find_rsdp(const void *override, uint32_t length) {
    if (override && length >= sizeof(rsdp_v1_t)) {
        const rsdp_v1_t *v1 = (const rsdp_v1_t *)override;
        if (signature(v1->signature, "RSD PTR ", 8) &&
            checksum(v1, sizeof(*v1)) == 0) {
            const rsdp_v2_t *v2 = (const rsdp_v2_t *)override;
            if (v1->revision < 2)
                return v2;
            if (length >= sizeof(rsdp_v2_t) &&
                v2->length >= sizeof(rsdp_v2_t) &&
                v2->length <= length && checksum(v2, v2->length) == 0)
                return v2;
        }
    }
    uint16_t ebda_segment;
    __asm__ volatile("movw 0x40e, %0" : "=r"(ebda_segment));
    const uintptr_t ebda = (uintptr_t)ebda_segment << 4;
    const uintptr_t ranges[2][2] = {
        { ebda, ebda ? ebda + 1024u : 0 },
        { 0xe0000u, 0x100000u }
    };
    for (uint32_t r = 0; r < 2; ++r) {
        if (!ranges[r][0]) continue;
        for (uintptr_t p = ranges[r][0]; p + sizeof(rsdp_v1_t) <= ranges[r][1]; p += 16u) {
            const rsdp_v1_t *v1 = (const rsdp_v1_t *)p;
            if (!signature(v1->signature, "RSD PTR ", 8) ||
                checksum(v1, sizeof(*v1)) != 0) continue;
            const rsdp_v2_t *v2 = (const rsdp_v2_t *)p;
            if (v1->revision >= 2 && v2->length >= sizeof(*v2) &&
                v2->length <= 4096u && checksum(v2, v2->length) == 0)
                return v2;
            return (const rsdp_v2_t *)v1;
        }
    }
    return 0;
}
static const madt_t *find_madt(const rsdp_v2_t *rsdp) {
    if (!rsdp) return 0;
    const acpi_sdt_t *root = 0;
    uint32_t entry_size = 4;
    if (rsdp->first.revision >= 2 && rsdp->xsdt_address &&
        rsdp->xsdt_address < 0x100000000ull) {
        root = (const acpi_sdt_t *)(uintptr_t)rsdp->xsdt_address;
        entry_size = 8;
        if (!signature(root->signature, "XSDT", 4)) root = 0;
    }
    if (!root && rsdp->first.rsdt_address) {
        root = (const acpi_sdt_t *)(uintptr_t)rsdp->first.rsdt_address;
        entry_size = 4;
        if (!signature(root->signature, "RSDT", 4)) root = 0;
    }
    if (!root || root->length < sizeof(*root) ||
        root->length > 0x100000u || checksum(root, root->length) != 0)
        return 0;
    const uint32_t count = (root->length - sizeof(*root)) / entry_size;
    const uint8_t *entries = (const uint8_t *)root + sizeof(*root);
    for (uint32_t i = 0; i < count; ++i) {
        uint64_t address = entry_size == 8
            ? ((const uint64_t *)entries)[i]
            : ((const uint32_t *)entries)[i];
        if (!address || address >= 0x100000000ull) continue;
        const acpi_sdt_t *table = (const acpi_sdt_t *)(uintptr_t)address;
        if (signature(table->signature, "APIC", 4) &&
            table->length >= sizeof(madt_t) &&
            table->length <= 0x100000u &&
            checksum(table, table->length) == 0)
            return (const madt_t *)table;
    }
    return 0;
}
int acpi_discover_cpus(const void *rsdp_override, uint32_t rsdp_length,
                       dnl_acpi_cpu_list_t *out) {
    if (!out) return -1;
    out->count = 0;
    const rsdp_v2_t *rsdp = find_rsdp(rsdp_override, rsdp_length);
    const madt_t *madt = find_madt(rsdp);
    if (!madt) return -1;
    const uint8_t *cursor = (const uint8_t *)madt + sizeof(*madt);
    const uint8_t *end = (const uint8_t *)madt + madt->header.length;
    while (cursor + 2u <= end) {
        const uint8_t type = cursor[0], length = cursor[1];
        if (length < 2u || cursor + length > end) break;
        uint32_t apic_id = 0xffffffffu, flags = 0;
        if (type == 0u && length >= 8u) {
            apic_id = cursor[3];
            flags = *(const uint32_t *)(const void *)(cursor + 4);
        } else if (type == 9u && length >= 16u) {
            apic_id = *(const uint32_t *)(const void *)(cursor + 4);
            flags = *(const uint32_t *)(const void *)(cursor + 8);
        }
        if (apic_id <= 0xffu && (flags & 1u)) {
            uint32_t duplicate = 0;
            for (uint32_t i = 0; i < out->count; ++i)
                if (out->apic_ids[i] == apic_id) duplicate = 1;
            if (!duplicate && out->count < DNL_ACPI_MAX_CPUS)
                out->apic_ids[out->count++] = apic_id;
        }
        cursor += length;
    }
    return out->count ? 0 : -1;
}
