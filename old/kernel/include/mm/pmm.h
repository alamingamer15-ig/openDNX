#ifndef DNL_MM_PMM_H
#define DNL_MM_PMM_H

#include <stdint.h>
#include "boot/boot_info.h"

#define DNL_PAGE_SIZE 4096ull

void pmm_init(const dnl_boot_info_t *info);
uint64_t pmm_alloc_page(void);
uint64_t pmm_alloc_contiguous(uint64_t page_count, uint64_t alignment_pages,
                              uint64_t max_address);
int pmm_free_page(uint64_t physical_address);
void pmm_reserve_range(uint64_t base, uint64_t length);
uint64_t pmm_total_pages(void);
uint64_t pmm_free_pages(void);
uint64_t pmm_allocated_pages(void);

#endif
