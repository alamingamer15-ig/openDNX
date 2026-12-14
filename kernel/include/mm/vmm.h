#ifndef DNL_MM_VMM_H
#define DNL_MM_VMM_H

#include <stdint.h>

#define DNL_VM_PRESENT  (1ull << 0)
#define DNL_VM_WRITABLE (1ull << 1)
#define DNL_VM_USER     (1ull << 2)
#define DNL_VM_NOCACHE  (1ull << 4)
#define DNL_VM_EXECUTABLE (1ull << 5)
#define DNL_VM_DEMAND_ZERO (1ull << 6)
#define DNL_VM_OWNED (1ull << 7)
#define DNL_VM_MAX_REGIONS 16u

#define DNL_USER_VIRTUAL_BASE 0x0000000100000000ull
#define DNL_USER_VIRTUAL_LIMIT 0x0000008000000000ull

typedef struct {
    uint64_t start;
    uint64_t end;
    uint64_t flags;
} dnl_vm_region_t;

typedef struct {
    uint64_t root_physical;
    uint32_t region_count;
    uint32_t reserved;
    dnl_vm_region_t regions[DNL_VM_MAX_REGIONS];
} dnl_address_space_t;

void vmm_init(void);
int vmm_map_page(uint64_t virtual_address, uint64_t physical_address,
                 uint64_t flags);
int vmm_remap_page(uint64_t virtual_address, uint64_t physical_address,
                   uint64_t flags);
int vmm_unmap_page(uint64_t virtual_address);
int vmm_protect_page(uint64_t virtual_address, uint64_t flags);
uint64_t vmm_translate(uint64_t virtual_address);

int vmm_address_space_create(dnl_address_space_t *space);
int vmm_address_space_clone(const dnl_address_space_t *source, dnl_address_space_t *destination);
int vmm_address_space_add_region(dnl_address_space_t *space,
                                 uint64_t start, uint64_t length,
                                 uint64_t flags);
int vmm_handle_page_fault(uint64_t address, uint64_t error_code, int from_user);
void vmm_address_space_destroy(dnl_address_space_t *space);
int vmm_address_space_map_page(dnl_address_space_t *space,
                               uint64_t virtual_address,
                               uint64_t physical_address, uint64_t flags);
int vmm_address_space_unmap_page(dnl_address_space_t *space,
                                 uint64_t virtual_address);
int vmm_address_space_protect_page(dnl_address_space_t *space, uint64_t virtual_address, uint64_t flags);
int vmm_address_space_remove_region(dnl_address_space_t *space, uint64_t start, uint64_t length);
int vmm_address_space_resize_region(dnl_address_space_t *space, uint64_t start, uint64_t old_length, uint64_t new_length, uint64_t flags);
int vmm_address_space_protect_region(dnl_address_space_t *space, uint64_t start, uint64_t length, uint64_t flags);
uint64_t vmm_address_space_translate(const dnl_address_space_t *space,
                                     uint64_t virtual_address);
int vmm_user_range_valid(const dnl_address_space_t *space,
                         uint64_t address, uint64_t length, int write);
int vmm_address_space_activate(const dnl_address_space_t *space);
void vmm_activate_kernel(void);
void vmm_tlb_shootdown_ipi(void);
int vmm_debug_current_space(uintptr_t *space_pointer,
                            uint64_t *root_physical);

#endif
