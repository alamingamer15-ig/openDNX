#ifndef DNL_MM_DMA_H
#define DNL_MM_DMA_H

#include <stddef.h>
#include <stdint.h>

typedef enum {
    DNL_DMA_BIDIRECTIONAL = 0,
    DNL_DMA_TO_DEVICE = 1,
    DNL_DMA_FROM_DEVICE = 2
} dnl_dma_direction_t;

/*
 * x86-64 coherent DMA allocation.
 * Returns an identity-mapped CPU pointer and its physical DMA address.
 * The current implementation assumes a coherent platform and has no IOMMU.
 */
void *dnl_dma_alloc_coherent(size_t size, size_t alignment,
                             uint64_t dma_mask, uint64_t *dma_handle);
int dnl_dma_free_coherent(void *cpu_address, size_t size,
                          uint64_t dma_handle);

/* Direct-map streaming DMA for physically contiguous kernel buffers. */
int dnl_dma_map_single(const void *cpu_address, size_t size,
                       uint64_t dma_mask, dnl_dma_direction_t direction,
                       uint64_t *dma_handle);
int dnl_dma_unmap_single(uint64_t dma_handle, size_t size,
                         dnl_dma_direction_t direction);
int dnl_dma_sync_single_for_cpu(uint64_t dma_handle, size_t size,
                                dnl_dma_direction_t direction);
int dnl_dma_sync_single_for_device(uint64_t dma_handle, size_t size,
                                   dnl_dma_direction_t direction);

#endif
