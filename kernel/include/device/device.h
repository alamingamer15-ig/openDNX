#ifndef DNL_DEVICE_DEVICE_H
#define DNL_DEVICE_DEVICE_H

#include <stdint.h>
#include "kernel/object.h"

#define DNL_DEVICE_MAX 32u
#define DNL_DEVICE_NAME_MAX 31u

typedef enum {
    DNL_DEVICE_CLASS_OTHER = 0,
    DNL_DEVICE_CLASS_BLOCK,
    DNL_DEVICE_CLASS_CHARACTER,
    DNL_DEVICE_CLASS_DISPLAY,
    DNL_DEVICE_CLASS_INPUT,
    DNL_DEVICE_CLASS_NETWORK,
    DNL_DEVICE_CLASS_TIMER,
    DNL_DEVICE_CLASS_BUS
} dnl_device_class_t;

typedef enum {
    DNL_DEVICE_NEW = 0,
    DNL_DEVICE_REGISTERED,
    DNL_DEVICE_REMOVING,
    DNL_DEVICE_DEAD
} dnl_device_state_t;

typedef struct dnl_device dnl_device_t;
typedef struct {
    int (*open)(dnl_device_t *device, uint32_t flags);
    int (*close)(dnl_device_t *device);
    int64_t (*read)(dnl_device_t *device, uint64_t offset,
                    void *buffer, uint64_t length);
    int64_t (*write)(dnl_device_t *device, uint64_t offset,
                     const void *buffer, uint64_t length);
    int (*control)(dnl_device_t *device, uint32_t command, void *argument);
    uint64_t (*get_size)(dnl_device_t *device);
} dnl_device_ops_t;

struct dnl_device {
    dnl_kernel_object_t object;
    uint64_t id;
    uint32_t device_class;
    uint32_t state;
    char name[DNL_DEVICE_NAME_MAX + 1u];
    const dnl_device_ops_t *ops;
    void *driver_data;
};

int dnl_device_init(dnl_device_t *device, const char *name,
                    dnl_device_class_t device_class,
                    const dnl_device_ops_t *ops, void *driver_data);
int dnl_device_register(dnl_device_t *device);
int dnl_device_unregister(dnl_device_t *device);
dnl_device_t *dnl_device_find_ref(const char *name);
dnl_device_t *dnl_device_get_by_id_ref(uint64_t id);
dnl_device_t *dnl_device_get_by_index_ref(uint32_t index);
void dnl_device_put(dnl_device_t *device);
uint32_t dnl_device_count(void);

#endif
