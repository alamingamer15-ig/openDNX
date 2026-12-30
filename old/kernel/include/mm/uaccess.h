#ifndef DNL_MM_UACCESS_H
#define DNL_MM_UACCESS_H

#include <stddef.h>
#include <stdint.h>
#include "mm/vmm.h"

int copy_from_user(const dnl_address_space_t *space, void *destination,
                   uint64_t user_source, size_t length);
int copy_to_user(const dnl_address_space_t *space, uint64_t user_destination,
                 const void *source, size_t length);

#endif
