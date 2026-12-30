#ifndef DNL_X86_64_ACPI_H
#define DNL_X86_64_ACPI_H
#include <stdint.h>
#define DNL_ACPI_MAX_CPUS 16u
typedef struct {
    uint32_t apic_ids[DNL_ACPI_MAX_CPUS];
    uint32_t count;
} dnl_acpi_cpu_list_t;
int acpi_discover_cpus(const void *rsdp_override, uint32_t rsdp_length,
                       dnl_acpi_cpu_list_t *out);
#endif
