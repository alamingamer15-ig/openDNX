#ifndef DNL_KERNEL_OBJECT_H
#define DNL_KERNEL_OBJECT_H

#include <stdint.h>

#define DNL_OBJECT_HANDLE_SLOTS 64u
#define DNL_OBJECT_RIGHT_READ   (1u << 0)
#define DNL_OBJECT_RIGHT_WRITE  (1u << 1)
#define DNL_OBJECT_RIGHT_WAIT   (1u << 2)
#define DNL_OBJECT_RIGHT_DUP    (1u << 3)
#define DNL_OBJECT_RIGHT_ALL    0x0fu

typedef enum {
    DNL_OBJECT_NONE = 0,
    DNL_OBJECT_EVENT = 1,
    DNL_OBJECT_PORT = 2,
    DNL_OBJECT_TIMER = 3,
    DNL_OBJECT_DEVICE = 4,
    DNL_OBJECT_FILE = 5,
    DNL_OBJECT_PROCESS = 6,
    DNL_OBJECT_THREAD = 7
} dnl_object_type_t;

typedef struct dnl_kernel_object dnl_kernel_object_t;
typedef void (*dnl_object_destroy_fn)(dnl_kernel_object_t *object);

/*
 * Objects are caller-allocated and must remain alive until their reference
 * count reaches zero. Initialize with one owning reference. Each handle-table
 * entry owns one reference; lookup_ref() returns an additional reference.
 */
struct dnl_kernel_object {
    uint32_t type;
    uint32_t references;
    dnl_object_destroy_fn destroy;
    uint32_t flags;
    uint32_t reserved;
};

typedef struct {
    dnl_kernel_object_t *object;
    uint32_t rights;
    uint32_t generation;
} dnl_handle_slot_t;

typedef struct {
    dnl_handle_slot_t slots[DNL_OBJECT_HANDLE_SLOTS];
} dnl_handle_table_t;

void dnl_object_init(dnl_kernel_object_t *object, dnl_object_type_t type,
                     dnl_object_destroy_fn destroy);
int dnl_object_get(dnl_kernel_object_t *object);
void dnl_object_put(dnl_kernel_object_t *object);

void dnl_handle_table_init(dnl_handle_table_t *table);
int dnl_handle_install(dnl_handle_table_t *table,
                       dnl_kernel_object_t *object,
                       uint32_t rights, uint32_t *handle_out);
dnl_kernel_object_t *dnl_handle_lookup_ref(dnl_handle_table_t *table,
                                           uint32_t handle,
                                           dnl_object_type_t expected_type,
                                           uint32_t required_rights);
int dnl_handle_close(dnl_handle_table_t *table, uint32_t handle);
int dnl_handle_duplicate(dnl_handle_table_t *source,
                         dnl_handle_table_t *destination,
                         uint32_t source_handle, uint32_t rights,
                         uint32_t *destination_handle_out);
void dnl_handle_table_close_all(dnl_handle_table_t *table);

#endif
