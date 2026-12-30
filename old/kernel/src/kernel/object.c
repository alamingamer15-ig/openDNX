#include "kernel/object.h"

#define HANDLE_INDEX_BITS 6u
#define HANDLE_INDEX_MASK ((1u << HANDLE_INDEX_BITS) - 1u)
#define HANDLE_GENERATION_MAX (UINT32_MAX >> HANDLE_INDEX_BITS)

static volatile uint32_t object_lock_word;

static uint64_t irq_save(void) {
    uint64_t flags;
    __asm__ volatile("pushfq; popq %0" : "=r"(flags) : : "memory");
    return flags;
}

static void irq_restore(uint64_t flags) {
    if (flags & (1ull << 9))
        __asm__ volatile("sti" ::: "memory");
}

static void object_lock(void) {
    uint64_t flags;
    __asm__ volatile("pushfq; popq %0" : "=r"(flags) : : "memory");
    for (;;) {
        while (__atomic_load_n(&object_lock_word, __ATOMIC_ACQUIRE))
            __asm__ volatile("pause");
        __asm__ volatile("cli" ::: "memory");
        uint32_t expected = 0;
        if (__atomic_compare_exchange_n(&object_lock_word, &expected, 1u, 0,
                                        __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
            return;
        if (flags & (1ull << 9))
            __asm__ volatile("sti" ::: "memory");
    }
}

static void object_unlock(void) {
    __atomic_store_n(&object_lock_word, 0u, __ATOMIC_RELEASE);
}

static uint32_t make_handle(uint32_t index, uint32_t generation) {
    return (generation << HANDLE_INDEX_BITS) | index;
}

static dnl_handle_slot_t *decode_handle(dnl_handle_table_t *table,
                                        uint32_t handle) {
    if (!table)
        return 0;
    const uint32_t index = handle & HANDLE_INDEX_MASK;
    const uint32_t generation = handle >> HANDLE_INDEX_BITS;
    if (index >= DNL_OBJECT_HANDLE_SLOTS || !generation)
        return 0;
    dnl_handle_slot_t *slot = &table->slots[index];
    if (!slot->object || slot->generation != generation)
        return 0;
    return slot;
}

void dnl_object_init(dnl_kernel_object_t *object, dnl_object_type_t type,
                     dnl_object_destroy_fn destroy) {
    if (!object)
        return;
    object->type = (uint32_t)type;
    object->references = 1u;
    object->destroy = destroy;
    object->flags = 0;
    object->reserved = 0;
}

int dnl_object_get(dnl_kernel_object_t *object) {
    if (!object)
        return -1;
    const uint64_t flags = irq_save();
    object_lock();
    if (!object->references || object->references == UINT32_MAX) {
        object_unlock();
        irq_restore(flags);
        return -1;
    }
    ++object->references;
    object_unlock();
    irq_restore(flags);
    return 0;
}

void dnl_object_put(dnl_kernel_object_t *object) {
    if (!object)
        return;
    dnl_object_destroy_fn destroy = 0;
    const uint64_t flags = irq_save();
    object_lock();
    if (object->references) {
        --object->references;
        if (!object->references)
            destroy = object->destroy;
    }
    object_unlock();
    irq_restore(flags);
    if (destroy)
        destroy(object);
}

void dnl_handle_table_init(dnl_handle_table_t *table) {
    if (!table)
        return;
    const uint64_t flags = irq_save();
    object_lock();
    for (uint32_t i = 0; i < DNL_OBJECT_HANDLE_SLOTS; ++i) {
        table->slots[i].object = 0;
        table->slots[i].rights = 0;
        table->slots[i].generation = 1u;
    }
    object_unlock();
    irq_restore(flags);
}

int dnl_handle_install(dnl_handle_table_t *table,
                       dnl_kernel_object_t *object,
                       uint32_t rights, uint32_t *handle_out) {
    if (!table || !object || !handle_out || !rights ||
        (rights & ~DNL_OBJECT_RIGHT_ALL))
        return -1;
    const uint64_t flags = irq_save();
    object_lock();
    if (!object->references || object->references == UINT32_MAX) {
        object_unlock();
        irq_restore(flags);
        return -1;
    }
    uint32_t index;
    for (index = 0; index < DNL_OBJECT_HANDLE_SLOTS; ++index)
        if (!table->slots[index].object)
            break;
    if (index == DNL_OBJECT_HANDLE_SLOTS) {
        object_unlock();
        irq_restore(flags);
        return -1;
    }
    dnl_handle_slot_t *slot = &table->slots[index];
    ++object->references;
    slot->object = object;
    slot->rights = rights;
    if (!slot->generation)
        slot->generation = 1u;
    *handle_out = make_handle(index, slot->generation);
    object_unlock();
    irq_restore(flags);
    return 0;
}

dnl_kernel_object_t *dnl_handle_lookup_ref(dnl_handle_table_t *table,
                                           uint32_t handle,
                                           dnl_object_type_t expected_type,
                                           uint32_t required_rights) {
    if (!table || (required_rights & ~DNL_OBJECT_RIGHT_ALL))
        return 0;
    const uint64_t flags = irq_save();
    object_lock();
    dnl_handle_slot_t *slot = decode_handle(table, handle);
    dnl_kernel_object_t *object = slot ? slot->object : 0;
    if (!object || (expected_type != DNL_OBJECT_NONE &&
                    object->type != (uint32_t)expected_type) ||
        (slot->rights & required_rights) != required_rights ||
        !object->references || object->references == UINT32_MAX) {
        object_unlock();
        irq_restore(flags);
        return 0;
    }
    ++object->references;
    object_unlock();
    irq_restore(flags);
    return object;
}

int dnl_handle_close(dnl_handle_table_t *table, uint32_t handle) {
    if (!table)
        return -1;
    dnl_kernel_object_t *object = 0;
    const uint64_t flags = irq_save();
    object_lock();
    dnl_handle_slot_t *slot = decode_handle(table, handle);
    if (!slot) {
        object_unlock();
        irq_restore(flags);
        return -1;
    }
    object = slot->object;
    slot->object = 0;
    slot->rights = 0;
    slot->generation = slot->generation >= HANDLE_GENERATION_MAX
        ? 1u : slot->generation + 1u;
    object_unlock();
    irq_restore(flags);
    dnl_object_put(object);
    return 0;
}

int dnl_handle_duplicate(dnl_handle_table_t *source,
                         dnl_handle_table_t *destination,
                         uint32_t source_handle, uint32_t rights,
                         uint32_t *destination_handle_out) {
    if (!source || !destination || !destination_handle_out || !rights ||
        (rights & ~DNL_OBJECT_RIGHT_ALL))
        return -1;
    const uint64_t flags = irq_save();
    object_lock();
    dnl_handle_slot_t *source_slot = decode_handle(source, source_handle);
    if (!source_slot || !(source_slot->rights & DNL_OBJECT_RIGHT_DUP) ||
        (rights & source_slot->rights) != rights ||
        !source_slot->object->references ||
        source_slot->object->references == UINT32_MAX) {
        object_unlock();
        irq_restore(flags);
        return -1;
    }
    uint32_t index;
    for (index = 0; index < DNL_OBJECT_HANDLE_SLOTS; ++index)
        if (!destination->slots[index].object)
            break;
    if (index == DNL_OBJECT_HANDLE_SLOTS) {
        object_unlock();
        irq_restore(flags);
        return -1;
    }
    dnl_handle_slot_t *destination_slot = &destination->slots[index];
    ++source_slot->object->references;
    destination_slot->object = source_slot->object;
    destination_slot->rights = rights;
    if (!destination_slot->generation)
        destination_slot->generation = 1u;
    *destination_handle_out = make_handle(index, destination_slot->generation);
    object_unlock();
    irq_restore(flags);
    return 0;
}

void dnl_handle_table_close_all(dnl_handle_table_t *table) {
    if (!table)
        return;
    for (uint32_t i = 0; i < DNL_OBJECT_HANDLE_SLOTS; ++i) {
        uint32_t handle = 0;
        const uint64_t flags = irq_save();
        object_lock();
        dnl_handle_slot_t *slot = &table->slots[i];
        if (slot->object)
            handle = make_handle(i, slot->generation);
        object_unlock();
        irq_restore(flags);
        if (handle)
            (void)dnl_handle_close(table, handle);
    }
}
