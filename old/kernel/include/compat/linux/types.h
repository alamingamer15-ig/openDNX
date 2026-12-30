#ifndef DNL_COMPAT_LINUX_TYPES_H
#define DNL_COMPAT_LINUX_TYPES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t s8;
typedef int16_t s16;
typedef int32_t s32;
typedef int64_t s64;

typedef uint8_t __u8;
typedef uint16_t __u16;
typedef uint32_t __u32;
typedef uint64_t __u64;
typedef int8_t __s8;
typedef int16_t __s16;
typedef int32_t __s32;
typedef int64_t __s64;

typedef uint64_t phys_addr_t;
typedef uint64_t resource_size_t;
#ifndef DNL_LINUX_DMA_ADDR_T_DEFINED
#define DNL_LINUX_DMA_ADDR_T_DEFINED
typedef uint64_t dma_addr_t;
#endif

#define __user
#define __kernel
#define __iomem
#define __force
#ifndef __init
#define __init
#endif
#ifndef __exit
#define __exit
#endif
#define __maybe_unused __attribute__((unused))
#define __must_check __attribute__((warn_unused_result))
#define __packed __attribute__((packed))
#define __aligned(value) __attribute__((aligned(value)))

#endif
