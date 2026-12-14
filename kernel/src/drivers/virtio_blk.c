#include "drivers/virtio_blk.h"
#include "arch/x86_64/pci.h"
#include "mm/dma.h"
#include "sync/spinlock.h"
#include <stdint.h>

#define VIRTIO_VENDOR 0x1af4u
#define VIRTIO_BLK_DEVICE 0x1001u
#define VIRTIO_STATUS_ACK 1u
#define VIRTIO_STATUS_DRIVER 2u
#define VIRTIO_STATUS_DRIVER_OK 4u
#define VIRTIO_STATUS_FEATURES_OK 8u
#define VIRTIO_DESC_NEXT 1u
#define VIRTIO_DESC_WRITE 2u
#define VIRTIO_BLK_T_IN 0u
#define VIRTIO_BLK_T_OUT 1u
#define VIRTIO_BLK_T_FLUSH 4u
#define VIRTIO_BLK_F_FLUSH (1u << 9)
#define VIRTIO_QUEUE_MAX 256u
#define VIRTIO_DMA_MASK 0xffffffffull
#define VIRTIO_TIMEOUT 10000000u

/* A split-virtqueue descriptor describes one DMA buffer. NEXT links the
 * request header, optional data payload, and device-written status byte. */
typedef struct __attribute__((packed)) {
    uint64_t address;
    uint32_t length;
    uint16_t flags;
    uint16_t next;
} virtq_desc_t;
typedef struct __attribute__((packed)) {
    uint16_t flags; volatile uint16_t index;
    uint16_t ring[VIRTIO_QUEUE_MAX];
} virtq_avail_t;
typedef struct __attribute__((packed)) {
    uint32_t id, length;
} virtq_used_elem_t;
typedef struct __attribute__((packed)) {
    uint16_t flags; volatile uint16_t index;
    virtq_used_elem_t ring[VIRTIO_QUEUE_MAX];
} virtq_used_t;
typedef struct __attribute__((packed)) {
    uint32_t type, reserved;
    uint64_t sector;
} virtio_blk_header_t;

static dnl_block_device_t block_device;
static dnl_pci_device_t pci_device;
static uint16_t io_base;
static uint16_t queue_size;
static uint64_t capacity_sectors;
static void *queue_memory;
static uint64_t queue_dma;
static virtq_desc_t *desc;
static virtq_avail_t *avail;
static virtq_used_t *used;
static virtio_blk_header_t request_header;
static uint8_t request_status;
static uint64_t header_dma, status_dma;
static uint16_t last_used;
static uint32_t online;
static uint32_t flush_supported;
static dnl_spinlock_t request_lock = DNL_SPINLOCK_INITIALIZER;

static inline uint8_t inb(uint16_t p) {
    uint8_t v;
    __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p));
    return v;
}
static inline void outb(uint16_t p, uint8_t v) {
    __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p));
}
static inline void outw(uint16_t p, uint16_t v) {
    __asm__ volatile("outw %0,%1" :: "a"(v), "Nd"(p));
}
static inline uint32_t inl(uint16_t p) {
    uint32_t v;
    __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"(p));
    return v;
}
static inline void outl(uint16_t p, uint32_t v) {
    __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(p));
}
static inline uint16_t inw(uint16_t p) {
    uint16_t v;
    __asm__ volatile("inw %1,%0" : "=a"(v) : "Nd"(p));
    return v;
}
static inline void io_barrier(void) {
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
}
static int wait_status(uint8_t mask, uint8_t value) {
    for (uint32_t i = 0; i < VIRTIO_TIMEOUT; ++i)
        if ((inb(io_base + 18u) & mask) == value) return 0;
    return -1;
}
static void fail_device(void) {
    if (io_base) outb(io_base + 18u, 0u);
    online = 0;
}
/* Legacy VirtIO uses a single-request queue here. The lock protects the
 * shared descriptors/header/status and prevents two callers reusing them. */
static int submit(uint32_t type, uint64_t sector, void *buffer,
                  uint32_t bytes, int device_writes) {
    if (!online || (bytes && !buffer) || (bytes & 511u)) return -1;
    uint64_t flags = dnl_spin_lock_irqsave(&request_lock);
    uint64_t data_dma = 0;
    if (bytes && dnl_dma_map_single(buffer, bytes, VIRTIO_DMA_MASK,
            device_writes ? DNL_DMA_FROM_DEVICE : DNL_DMA_TO_DEVICE,
            &data_dma) != 0) {
        dnl_spin_unlock_irqrestore(&request_lock, flags);
        return -1;
    }
    request_header.type = type;
    request_header.reserved = 0;
    request_header.sector = sector;
    request_status = 0xffu;
    /* Device reads the request header first, then optional payload, and
     * always writes the final status byte. Descriptor 0 starts the chain. */
    desc[0].address = header_dma;
    desc[0].length = sizeof(request_header);
    desc[0].flags = VIRTIO_DESC_NEXT;
    desc[0].next = bytes ? 1u : 2u;
    if (bytes) {
        desc[1].address = data_dma;
        desc[1].length = bytes;
        desc[1].flags = VIRTIO_DESC_NEXT |
            (device_writes ? VIRTIO_DESC_WRITE : 0u);
        desc[1].next = 2u;
    }
    desc[2].address = status_dma;
    desc[2].length = 1u;
    desc[2].flags = VIRTIO_DESC_WRITE;
    desc[2].next = 0u;
    /* Publish descriptor 0 only after every descriptor is initialized.
     * The memory barrier prevents the device seeing a half-built request. */
    avail->ring[avail->index % queue_size] = 0u;
    io_barrier();
    ++avail->index;
    io_barrier();
    outw(io_base + 16u, 0u);
    uint32_t spins = VIRTIO_TIMEOUT;
    /* Completion is signalled by the device advancing the used-ring index.
     * A bounded poll prevents a broken device from hanging the kernel forever. */
    while (used->index == last_used && spins) --spins;
    int result = -1;
    if (spins) {
        io_barrier();
        if (used->ring[last_used % queue_size].id == 0u) {
            ++last_used;
            if (request_status == 0u) result = 0;
        }
    }
    if (bytes)
        (void)dnl_dma_unmap_single(data_dma, bytes,
            device_writes ? DNL_DMA_FROM_DEVICE : DNL_DMA_TO_DEVICE);
    dnl_spin_unlock_irqrestore(&request_lock, flags);
    return result;
}
static int virtio_read(void *ctx, uint64_t lba, uint32_t count, void *buffer) {
    (void)ctx;
    if (!count || lba >= capacity_sectors ||
        (uint64_t)count > capacity_sectors - lba ||
        count > (uint32_t)(0xffffffffu / 512u)) return -1;
    return submit(VIRTIO_BLK_T_IN, lba, buffer, count * 512u, 1);
}
static int virtio_write(void *ctx, uint64_t lba, uint32_t count,
                        const void *buffer) {
    (void)ctx;
    if (!count || lba >= capacity_sectors ||
        (uint64_t)count > capacity_sectors - lba ||
        count > (uint32_t)(0xffffffffu / 512u)) return -1;
    return submit(VIRTIO_BLK_T_OUT, lba, (void *)buffer,
                  count * 512u, 0);
}
static int virtio_flush(void *ctx) {\n    (void)ctx;\n    return flush_supported ? submit(VIRTIO_BLK_T_FLUSH, 0, 0, 0, 0) : 0;\n}\nstatic const dnl_block_ops_t block_ops = { virtio_read, virtio_write, virtio_flush };

int dnl_virtio_blk_init(void) {
    if (online) return 0;
    for (uint32_t i = 0; i < dnl_pci_device_count(); ++i) {
        dnl_pci_device_t candidate;
        dnl_pci_bar_t bar = {0};
        if (dnl_pci_device_get(i, &candidate) != 0 ||
            candidate.vendor_id != VIRTIO_VENDOR ||
            candidate.device_id != VIRTIO_BLK_DEVICE) continue;
        for (uint32_t b = 0; b < 6u; ++b) {
            if (dnl_pci_bar_decode(&candidate, b, &bar) == 0 &&
                bar.valid && bar.type == DNL_PCI_BAR_IO) break;
        }
        if (!bar.valid || bar.type != DNL_PCI_BAR_IO ||
            bar.base > 0xff00u) continue;
        pci_device = candidate;
        io_base = (uint16_t)bar.base;
        break;
    }
    if (!io_base || dnl_pci_enable_device(&pci_device) != 0 ||
        dnl_pci_set_master(&pci_device) != 0) return -1;

    outb(io_base + 18u, 0u);
    if (wait_status(0xffu, 0u) != 0) return -1;
    outb(io_base + 18u, VIRTIO_STATUS_ACK);
    outb(io_base + 18u, VIRTIO_STATUS_ACK | VIRTIO_STATUS_DRIVER);
    /* Negotiate only FLUSH, the optional feature this driver implements;
     * unsupported host features must never be advertised by the guest. */
    uint32_t host_features = inl(io_base + 0u);\n    flush_supported = (host_features & VIRTIO_BLK_F_FLUSH) != 0;\n    outl(io_base + 4u, flush_supported ? VIRTIO_BLK_F_FLUSH : 0u);
    io_barrier();
    outw(io_base + 14u, 0u);
    queue_size = inw(io_base + 12u);
    if (queue_size < 3u || queue_size > VIRTIO_QUEUE_MAX) {
        fail_device();
        return -1;
    }
    /* Legacy queue PFN addresses a page-aligned contiguous region. Keep the
     * descriptor, available, and used areas on separate 4 KiB boundaries. */
    queue_memory = dnl_dma_alloc_coherent(12288u, 4096u,
                                           VIRTIO_DMA_MASK, &queue_dma);
    if (!queue_memory || (queue_dma >> 12) > 0xffffffffu) {
        fail_device();
        return -1;
    }
    desc = (virtq_desc_t *)queue_memory;
    avail = (virtq_avail_t *)((uint8_t *)queue_memory + 4096u);
    used = (virtq_used_t *)((uint8_t *)queue_memory + 8192u);
    if (dnl_dma_map_single(&request_header, sizeof(request_header),
            VIRTIO_DMA_MASK, DNL_DMA_TO_DEVICE, &header_dma) != 0 ||
        dnl_dma_map_single(&request_status, sizeof(request_status),
            VIRTIO_DMA_MASK, DNL_DMA_FROM_DEVICE, &status_dma) != 0) {
        fail_device();
        return -1;
    }
    outl(io_base + 8u, (uint32_t)(queue_dma >> 12));
    outb(io_base + 18u, VIRTIO_STATUS_ACK | VIRTIO_STATUS_DRIVER |
                            VIRTIO_STATUS_DRIVER_OK);
    io_barrier();
    capacity_sectors = (uint64_t)inl(io_base + 20u) |
                       ((uint64_t)inl(io_base + 24u) << 32);
    if (!capacity_sectors ||
        dnl_block_device_init(&block_device, &block_ops, 0,
                              capacity_sectors, 512u, 0) != 0) {
        fail_device();
        return -1;
    }
    last_used = 0;
    online = 1;
    return 0;
}
dnl_block_device_t *dnl_virtio_blk_device(void) {
    return online ? &block_device : 0;
}
