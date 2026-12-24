#include "device/device.h"

static dnl_device_t *registry[DNL_DEVICE_MAX];
static uint64_t next_device_id = 1u;
static uint32_t registered_count;
static volatile uint32_t registry_lock;

static uint64_t irq_save(void) {
    uint64_t flags;
    __asm__ volatile("pushfq; popq %0" : "=r"(flags) : : "memory");
    return flags;
}
static void irq_restore(uint64_t flags) {
    if (flags & (1ull << 9)) __asm__ volatile("sti" ::: "memory");
}
static void lock_registry(void) {
    uint64_t flags;
    __asm__ volatile("pushfq; popq %0" : "=r"(flags) : : "memory");
    for (;;) {
        while (__atomic_load_n(&registry_lock, __ATOMIC_ACQUIRE))
            __asm__ volatile("pause");
        __asm__ volatile("cli" ::: "memory");
        uint32_t expected = 0;
        if (__atomic_compare_exchange_n(&registry_lock, &expected, 1u, 0,
                                        __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
            return;
        if (flags & (1ull << 9))
            __asm__ volatile("sti" ::: "memory");
    }
}
static void unlock_registry(void) {
    __atomic_store_n(&registry_lock, 0u, __ATOMIC_RELEASE);
}
static uint32_t name_length(const char *name) {
    uint32_t n = 0;
    if (!name) return 0;
    while (name[n] && n <= DNL_DEVICE_NAME_MAX) ++n;
    return n;
}
static int name_equal(const char *a, const char *b) {
    uint32_t i = 0;
    while (a[i] && b[i] && a[i] == b[i]) ++i;
    return a[i] == b[i];
}
static void device_destroy(dnl_kernel_object_t *object) {
    dnl_device_t *device = (dnl_device_t *)object;
    device->state = DNL_DEVICE_DEAD;
}
int dnl_device_init(dnl_device_t *device, const char *name,
                    dnl_device_class_t device_class,
                    const dnl_device_ops_t *ops, void *driver_data) {
    const uint32_t length = name_length(name);
    if (!device || !length || length > DNL_DEVICE_NAME_MAX ||
        device_class > DNL_DEVICE_CLASS_BUS)
        return -1;
    dnl_object_init(&device->object, DNL_OBJECT_DEVICE, device_destroy);
    device->id = 0;
    device->device_class = (uint32_t)device_class;
    device->state = DNL_DEVICE_NEW;
    for (uint32_t i = 0; i <= DNL_DEVICE_NAME_MAX; ++i)
        device->name[i] = i < length ? name[i] : 0;
    device->ops = ops;
    device->driver_data = driver_data;
    return 0;
}
int dnl_device_register(dnl_device_t *device) {
    if (!device || device->object.type != DNL_OBJECT_DEVICE ||
        device->state != DNL_DEVICE_NEW || !device->object.references)
        return -1;
    const uint64_t flags = irq_save();
    lock_registry();
    uint32_t free_slot = DNL_DEVICE_MAX;
    for (uint32_t i = 0; i < DNL_DEVICE_MAX; ++i) {
        if (registry[i] && name_equal(registry[i]->name, device->name)) {
            unlock_registry(); irq_restore(flags); return -1;
        }
        if (!registry[i] && free_slot == DNL_DEVICE_MAX) free_slot = i;
    }
    if (free_slot == DNL_DEVICE_MAX || !next_device_id) {
        unlock_registry(); irq_restore(flags); return -1;
    }
    if (dnl_object_get(&device->object) != 0) {
        unlock_registry(); irq_restore(flags); return -1;
    }
    device->id = next_device_id++;
    device->state = DNL_DEVICE_REGISTERED;
    registry[free_slot] = device;
    ++registered_count;
    unlock_registry();
    irq_restore(flags);
    return 0;
}
int dnl_device_unregister(dnl_device_t *device) {
    if (!device) return -1;
    const uint64_t flags = irq_save();
    lock_registry();
    uint32_t slot = DNL_DEVICE_MAX;
    for (uint32_t i = 0; i < DNL_DEVICE_MAX; ++i)
        if (registry[i] == device) { slot = i; break; }
    if (slot == DNL_DEVICE_MAX || device->state != DNL_DEVICE_REGISTERED) {
        unlock_registry(); irq_restore(flags); return -1;
    }
    registry[slot] = 0;
    device->state = DNL_DEVICE_REMOVING;
    --registered_count;
    unlock_registry();
    irq_restore(flags);
    dnl_object_put(&device->object);
    return 0;
}
dnl_device_t *dnl_device_find_ref(const char *name) {
    if (!name || !name_length(name) || name_length(name) > DNL_DEVICE_NAME_MAX)
        return 0;
    const uint64_t flags = irq_save();
    lock_registry();
    dnl_device_t *found = 0;
    for (uint32_t i = 0; i < DNL_DEVICE_MAX; ++i) {
        if (registry[i] && name_equal(registry[i]->name, name) &&
            dnl_object_get(&registry[i]->object) == 0) {
            found = registry[i]; break;
        }
    }
    unlock_registry();
    irq_restore(flags);
    return found;
}
dnl_device_t *dnl_device_get_by_id_ref(uint64_t id) {
    if (!id) return 0;
    const uint64_t flags = irq_save();
    lock_registry();
    dnl_device_t *found = 0;
    for (uint32_t i = 0; i < DNL_DEVICE_MAX; ++i) {
        if (registry[i] && registry[i]->id == id &&
            dnl_object_get(&registry[i]->object) == 0) {
            found = registry[i]; break;
        }
    }
    unlock_registry();
    irq_restore(flags);
    return found;
}
dnl_device_t *dnl_device_get_by_index_ref(uint32_t index) {
    if (index >= DNL_DEVICE_MAX) return 0;
    const uint64_t flags = irq_save();
    lock_registry();
    dnl_device_t *found = registry[index];
    if (found && dnl_object_get(&found->object) != 0) found = 0;
    unlock_registry();
    irq_restore(flags);
    return found;
}
void dnl_device_put(dnl_device_t *device) {
    if (device) dnl_object_put(&device->object);
}
uint32_t dnl_device_count(void) {
    const uint64_t flags = irq_save();
    lock_registry();
    const uint32_t count = registered_count;
    unlock_registry();
    irq_restore(flags);
    return count;
}
