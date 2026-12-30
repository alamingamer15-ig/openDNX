#ifndef DNL_COMPAT_LINUX_IO_H
#define DNL_COMPAT_LINUX_IO_H

#include <stdint.h>
#include "mm/ioremap.h"

static inline uint8_t inb(unsigned long port) {
    uint8_t value;
    __asm__ volatile("inb %w1, %0" : "=a"(value) : "Nd"(port));
    return value;
}
static inline uint16_t inw(unsigned long port) {
    uint16_t value;
    __asm__ volatile("inw %w1, %0" : "=a"(value) : "Nd"(port));
    return value;
}
static inline uint32_t inl(unsigned long port) {
    uint32_t value;
    __asm__ volatile("inl %w1, %0" : "=a"(value) : "Nd"(port));
    return value;
}
static inline void outb(uint8_t value, unsigned long port) {
    __asm__ volatile("outb %0, %w1" : : "a"(value), "Nd"(port));
}
static inline void outw(uint16_t value, unsigned long port) {
    __asm__ volatile("outw %0, %w1" : : "a"(value), "Nd"(port));
}
static inline void outl(uint32_t value, unsigned long port) {
    __asm__ volatile("outl %0, %w1" : : "a"(value), "Nd"(port));
}


#ifndef __iomem
#define __iomem
#endif
#ifndef __force
#define __force
#endif

static inline void *ioremap(uint64_t physical_address, size_t length) {
    return dnl_ioremap(physical_address, length);
}
static inline void iounmap(void *address) {
    (void)dnl_iounmap(address);
}
static inline uint8_t readb(const volatile void *address) {
    return *(const volatile uint8_t *)address;
}
static inline uint16_t readw(const volatile void *address) {
    return *(const volatile uint16_t *)address;
}
static inline uint32_t readl(const volatile void *address) {
    return *(const volatile uint32_t *)address;
}
static inline void writeb(uint8_t value, volatile void *address) {
    *(volatile uint8_t *)address = value;
}
static inline void writew(uint16_t value, volatile void *address) {
    *(volatile uint16_t *)address = value;
}
static inline void writel(uint32_t value, volatile void *address) {
    *(volatile uint32_t *)address = value;
}
static inline uint8_t ioread8(const volatile void *address) { return readb(address); }
static inline uint16_t ioread16(const volatile void *address) { return readw(address); }
static inline uint32_t ioread32(const volatile void *address) { return readl(address); }
static inline void iowrite8(uint8_t value, volatile void *address) { writeb(value, address); }
static inline void iowrite16(uint16_t value, volatile void *address) { writew(value, address); }
static inline void iowrite32(uint32_t value, volatile void *address) { writel(value, address); }
static inline void memcpy_fromio(void *destination,
                                  const volatile void __iomem *source,
                                  size_t count) {
    uint8_t *out = (uint8_t *)destination;
    const volatile uint8_t *in = (const volatile uint8_t *)source;
    for (size_t i = 0; i < count; ++i) out[i] = in[i];
}
static inline void memcpy_toio(volatile void __iomem *destination,
                               const void *source, size_t count) {
    volatile uint8_t *out = (volatile uint8_t *)destination;
    const uint8_t *in = (const uint8_t *)source;
    for (size_t i = 0; i < count; ++i) out[i] = in[i];
}
static inline void memset_io(volatile void __iomem *destination,
                             int value, size_t count) {
    volatile uint8_t *out = (volatile uint8_t *)destination;
    for (size_t i = 0; i < count; ++i) out[i] = (uint8_t)value;
}
#define mmiowb() __asm__ volatile("" ::: "memory")
#define readb_relaxed(address) readb(address)
#define readw_relaxed(address) readw(address)
#define readl_relaxed(address) readl(address)
#define writeb_relaxed(value, address) writeb((value), (address))
#define writew_relaxed(value, address) writew((value), (address))
#define writel_relaxed(value, address) writel((value), (address))

#endif
