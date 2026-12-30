#include "mm/uaccess.h"
#include "mm/pmm.h"

static uint64_t irq_save(void) {
    uint64_t flags;
    __asm__ volatile("pushfq; popq %0; cli" : "=r"(flags) : : "memory");
    return flags;
}

static void irq_restore(uint64_t flags) {
    if (flags & (1ull << 9))
        __asm__ volatile("sti" ::: "memory");
}

static int copy_user_bytes(const dnl_address_space_t *space, uint64_t user_address,
                           void *kernel_buffer, size_t length, int to_user) {
    if (!length)
        return 0;
    if (!space || !kernel_buffer)
        return -1;

    const uint64_t interrupt_flags = irq_save();
    if (vmm_user_range_valid(space, user_address, (uint64_t)length,
                             to_user) != 0) {
        irq_restore(interrupt_flags);
        return -1;
    }

    size_t copied = 0;
    while (copied < length) {
        const uint64_t current = user_address + (uint64_t)copied;
        const uint64_t physical = vmm_address_space_translate(space, current);
        if (!physical) {
            irq_restore(interrupt_flags);
            return -1;
        }

        const size_t page_offset = (size_t)(current & (DNL_PAGE_SIZE - 1u));
        size_t chunk = (size_t)DNL_PAGE_SIZE - page_offset;
        if (chunk > length - copied)
            chunk = length - copied;

        volatile uint8_t *user_bytes = (volatile uint8_t *)(uintptr_t)physical;
        uint8_t *kernel_bytes = (uint8_t *)kernel_buffer + copied;
        for (size_t i = 0; i < chunk; ++i) {
            if (to_user)
                user_bytes[i] = kernel_bytes[i];
            else
                kernel_bytes[i] = user_bytes[i];
        }
        copied += chunk;
    }

    irq_restore(interrupt_flags);
    return 0;
}

int copy_from_user(const dnl_address_space_t *space, void *destination,
                   uint64_t user_source, size_t length) {
    return copy_user_bytes(space, user_source, destination, length, 0);
}

int copy_to_user(const dnl_address_space_t *space, uint64_t user_destination,
                 const void *source, size_t length) {
    return copy_user_bytes(space, user_destination, (void *)source, length, 1);
}
