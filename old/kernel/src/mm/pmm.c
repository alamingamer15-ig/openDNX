#include "mm/pmm.h"

#define DNL_MAX_PHYSICAL_PAGES (1ull << 20)
#define DNL_BITMAP_BYTES (DNL_MAX_PHYSICAL_PAGES / 8ull)
#define DNL_KERNEL_BASE 0x00100000ull

extern uint8_t __kernel_start[];
extern uint8_t __kernel_end[];

static uint8_t page_bitmap[DNL_BITMAP_BYTES];
static uint8_t allocated_bitmap[DNL_BITMAP_BYTES];
static uint64_t total_pages;
static uint64_t free_pages;
static uint64_t allocated_pages;
static uint64_t allocation_cursor = 1;

static inline uint64_t irq_save(void) {
    uint64_t flags;
    __asm__ volatile("pushfq; popq %0" : "=r"(flags) : : "memory");
    return flags;
}

static inline void irq_restore(uint64_t flags) {
    if (flags & (1ull << 9))
        __asm__ volatile("sti" ::: "memory");
}

static volatile uint32_t pmm_lock_word;
static void pmm_lock(void) {
    uint64_t flags;
    __asm__ volatile("pushfq; popq %0" : "=r"(flags) : : "memory");
    for (;;) {
        while (__atomic_load_n(&pmm_lock_word, __ATOMIC_ACQUIRE))
            __asm__ volatile("pause");
        __asm__ volatile("cli" ::: "memory");
        uint32_t expected = 0;
        if (__atomic_compare_exchange_n(&pmm_lock_word, &expected, 1u, 0,
                                        __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
            return;
        if (flags & (1ull << 9))
            __asm__ volatile("sti" ::: "memory");
    }
}
static void pmm_unlock(void) {
    __atomic_store_n(&pmm_lock_word, 0u, __ATOMIC_RELEASE);
}

/* The bitmap uses one for unavailable pages and zero for usable pages. */
static void page_set(uint64_t page, int used) {
    const uint8_t mask = (uint8_t)(1u << (page & 7u));
    uint8_t *slot = &page_bitmap[page >> 3];

    if (used) {
        if ((*slot & mask) == 0) {
            *slot |= mask;
            --free_pages;
        }
    } else if (*slot & mask) {
        *slot &= (uint8_t)~mask;
        ++free_pages;
    }
}

static void reserve_range(uint64_t base, uint64_t length) {
    const uint64_t physical_limit =
        DNL_MAX_PHYSICAL_PAGES * DNL_PAGE_SIZE;

    if (!length || base >= physical_limit)
        return;

    uint64_t end = base + length;
    if (end < base || end > physical_limit)
        end = physical_limit;

    const uint64_t first = base / DNL_PAGE_SIZE;
    uint64_t last = (end + DNL_PAGE_SIZE - 1u) / DNL_PAGE_SIZE;
    if (last > DNL_MAX_PHYSICAL_PAGES)
        last = DNL_MAX_PHYSICAL_PAGES;

    for (uint64_t page = first; page < last; ++page)
        page_set(page, 1);
}

void pmm_reserve_range(uint64_t base, uint64_t length) {
    const uint64_t flags = irq_save();
    pmm_lock();
    reserve_range(base, length);
    pmm_unlock();
    irq_restore(flags);
}

void pmm_init(const dnl_boot_info_t *info) {
    for (uint64_t i = 0; i < DNL_BITMAP_BYTES; ++i) {
        page_bitmap[i] = 0xffu;
        allocated_bitmap[i] = 0;
    }

    total_pages = 0;
    free_pages = 0;
    allocated_pages = 0;
    allocation_cursor = 1;

    if (info && info->memory_map) {
        for (uint64_t i = 0; i < info->memory_map_count; ++i) {
            const dnl_memory_region_t *region = &info->memory_map[i];
            if (region->type != 1u || !region->length ||
                region->base >= DNL_MAX_PHYSICAL_PAGES * DNL_PAGE_SIZE)
                continue;

            uint64_t end = region->base + region->length;
            if (end < region->base ||
                end > DNL_MAX_PHYSICAL_PAGES * DNL_PAGE_SIZE)
                end = DNL_MAX_PHYSICAL_PAGES * DNL_PAGE_SIZE;

            const uint64_t first =
                (region->base + DNL_PAGE_SIZE - 1u) / DNL_PAGE_SIZE;
            uint64_t last = end / DNL_PAGE_SIZE;
            if (last > DNL_MAX_PHYSICAL_PAGES)
                last = DNL_MAX_PHYSICAL_PAGES;

            for (uint64_t page = first; page < last; ++page)
                page_set(page, 0);
        }
    }

    reserve_range(0, DNL_KERNEL_BASE);
    reserve_range((uint64_t)(uintptr_t)__kernel_start,
                  (uint64_t)(__kernel_end - __kernel_start));

    if (info) {
        reserve_range(info->bootloader_info_address,
                      info->bootloader_info_size);
        if (info->framebuffer) {
            const uint64_t fb_size =
                (uint64_t)info->framebuffer->pitch *
                info->framebuffer->height;
            reserve_range(info->framebuffer->address, fb_size);
        }
    }

    reserve_range(0, DNL_PAGE_SIZE);

    for (uint64_t page = 0; page < DNL_MAX_PHYSICAL_PAGES; ++page) {
        if ((page_bitmap[page >> 3] & (1u << (page & 7u))) == 0)
            ++total_pages;
    }
}

uint64_t pmm_alloc_page(void) {
    const uint64_t flags = irq_save();
    pmm_lock();

    if (free_pages == 0) {
        pmm_unlock();
        irq_restore(flags);
        return 0;
    }

    uint64_t page = allocation_cursor;
    uint64_t scanned = 0;
    while (scanned < DNL_MAX_PHYSICAL_PAGES - 1u) {
        if (page >= DNL_MAX_PHYSICAL_PAGES)
            page = 1;

        const uint64_t byte_index = page >> 3;
        const unsigned bit_offset = (unsigned)(page & 7u);
        const uint8_t available = (uint8_t)(
            (uint8_t)~page_bitmap[byte_index] &
            (uint8_t)(0xffu << bit_offset));

        if (!available) {
            const uint64_t skipped = 8u - bit_offset;
            page += skipped;
            scanned += skipped;
            continue;
        }

        const unsigned bit = (unsigned)__builtin_ctz((unsigned)available);
        const uint64_t candidate = (byte_index << 3) + bit;
        if (candidate >= DNL_MAX_PHYSICAL_PAGES)
            break;

        scanned += candidate - page + 1u;
        page = candidate;
        const uint8_t mask = (uint8_t)(1u << bit);
        page_set(page, 1);
        allocated_bitmap[byte_index] |= mask;
        ++allocated_pages;

        allocation_cursor = page + 1u;
        if (allocation_cursor >= DNL_MAX_PHYSICAL_PAGES)
            allocation_cursor = 1;

        pmm_unlock();
        irq_restore(flags);
        return page * DNL_PAGE_SIZE;
    }

    pmm_unlock();
    irq_restore(flags);
    return 0;
}

static uint64_t align_page_up(uint64_t page, uint64_t alignment) {
    const uint64_t mask = alignment - 1u;
    if (page > UINT64_MAX - mask)
        return UINT64_MAX;
    return (page + mask) & ~mask;
}

static uint64_t find_contiguous_run(uint64_t first, uint64_t limit,
                                    uint64_t count, uint64_t alignment) {
    uint64_t candidate = align_page_up(first, alignment);
    while (candidate < limit && count <= limit - candidate) {
        uint64_t i = 0;
        while (i < count) {
            const uint64_t page = candidate + i;
            if (page_bitmap[page >> 3] & (1u << (page & 7u)))
                break;
            ++i;
        }
        if (i == count)
            return candidate;
        candidate = align_page_up(candidate + i + 1u, alignment);
        if (candidate == UINT64_MAX)
            break;
    }
    return 0;
}

uint64_t pmm_alloc_contiguous(uint64_t page_count, uint64_t alignment_pages,
                              uint64_t max_address) {
    if (!page_count || !alignment_pages ||
        (alignment_pages & (alignment_pages - 1u)) || !max_address)
        return 0;

    /* max_address is inclusive; only fully addressable pages may be used. */
    uint64_t limit = max_address / DNL_PAGE_SIZE;
    if ((max_address & (DNL_PAGE_SIZE - 1u)) == DNL_PAGE_SIZE - 1u)
        ++limit;
    if (limit > DNL_MAX_PHYSICAL_PAGES)
        limit = DNL_MAX_PHYSICAL_PAGES;
    if (page_count >= limit)
        return 0;

    const uint64_t flags = irq_save();
    pmm_lock();

    uint64_t start = allocation_cursor;
    if (start >= limit)
        start = 1u;
    uint64_t first = find_contiguous_run(start, limit, page_count,
                                         alignment_pages);
    if (!first && start > 1u)
        first = find_contiguous_run(1u, start, page_count, alignment_pages);
    if (!first) {
        pmm_unlock();
        irq_restore(flags);
        return 0;
    }

    for (uint64_t i = 0; i < page_count; ++i) {
        const uint64_t page = first + i;
        const uint64_t byte = page >> 3;
        const uint8_t mask = (uint8_t)(1u << (page & 7u));
        page_set(page, 1);
        allocated_bitmap[byte] |= mask;
    }
    allocated_pages += page_count;
    allocation_cursor = first + page_count;
    if (allocation_cursor >= limit)
        allocation_cursor = 1u;

    pmm_unlock();
    irq_restore(flags);
    return first * DNL_PAGE_SIZE;
}

int pmm_free_page(uint64_t physical_address) {
    if ((physical_address & (DNL_PAGE_SIZE - 1u)) != 0 ||
        physical_address == 0 ||
        physical_address >= DNL_MAX_PHYSICAL_PAGES * DNL_PAGE_SIZE)
        return -1;

    const uint64_t flags = irq_save();
    pmm_lock();
    const uint64_t page = physical_address / DNL_PAGE_SIZE;
    const uint8_t mask = (uint8_t)(1u << (page & 7u));

    /* Only pages returned by pmm_alloc_page() may be released. */
    if ((allocated_bitmap[page >> 3] & mask) == 0) {
        pmm_unlock();
        irq_restore(flags);
        return -1;
    }

    allocated_bitmap[page >> 3] &= (uint8_t)~mask;
    page_set(page, 0);
    --allocated_pages;

    if (page < allocation_cursor)
        allocation_cursor = page;

    pmm_unlock();
    irq_restore(flags);
    return 0;
}

uint64_t pmm_total_pages(void) {
    return total_pages;
}

uint64_t pmm_free_pages(void) {
    const uint64_t flags = irq_save();
    pmm_lock();
    const uint64_t value = free_pages;
    pmm_unlock();
    irq_restore(flags);
    return value;
}

uint64_t pmm_allocated_pages(void) {
    const uint64_t flags = irq_save();
    pmm_lock();
    const uint64_t value = allocated_pages;
    pmm_unlock();
    irq_restore(flags);
    return value;
}
