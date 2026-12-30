#ifndef DNL_MM_IOREMAP_H
#define DNL_MM_IOREMAP_H

#include <stddef.h>
#include <stdint.h>

/* Kernel virtual mappings for device memory; mappings are uncached. */
void *dnl_ioremap(uint64_t physical_address, size_t length);
int dnl_iounmap(void *virtual_address);

#endif
