#include "mtd/mtd.h"

#define RAMFLASH_SIZE (256u * 1024u)
#define RAMFLASH_ERASE_SIZE 4096u
#define RAMFLASH_BLOCKS (RAMFLASH_SIZE / RAMFLASH_ERASE_SIZE)

static uint8_t ramflash_data[RAMFLASH_SIZE];
static uint8_t ramflash_bad[RAMFLASH_BLOCKS];
static dnl_mtd_device_t ramflash_device;
static uint32_t ramflash_ready;
static volatile uint32_t ramflash_lock;

static void lock_flash(void) {
    while (__atomic_test_and_set(&ramflash_lock, __ATOMIC_ACQUIRE))
        __asm__ volatile("pause");
}
static void unlock_flash(void) {
    __atomic_clear(&ramflash_lock, __ATOMIC_RELEASE);
}
static int flash_range(uint64_t address, uint64_t length) {
    return address <= RAMFLASH_SIZE && length <= RAMFLASH_SIZE - address;
}
static int flash_read(dnl_mtd_device_t *mtd, uint64_t from, size_t length,
                      size_t *retlen, void *buffer) {
    (void)mtd;
    if (!retlen || (!buffer && length) || !flash_range(from, length))
        return -22;
    lock_flash();
    for (size_t i = 0; i < length; ++i)
        ((uint8_t *)buffer)[i] = ramflash_data[(size_t)from + i];
    *retlen = length;
    unlock_flash();
    return 0;
}
static int flash_write(dnl_mtd_device_t *mtd, uint64_t to, size_t length,
                       size_t *retlen, const void *buffer) {
    (void)mtd;
    if (!retlen || (!buffer && length) || !flash_range(to, length))
        return -22;
    lock_flash();
    for (size_t i = 0; i < length; ++i) {
        size_t address = (size_t)to + i;
        uint8_t value = ((const uint8_t *)buffer)[i];
        if ((ramflash_data[address] & value) != value) {
            *retlen = i;
            unlock_flash();
            return -5; /* NOR flash cannot change a programmed 0 bit back to 1. */
        }
        ramflash_data[address] &= value;
    }
    *retlen = length;
    unlock_flash();
    return 0;
}
static int flash_erase(dnl_mtd_device_t *mtd, uint64_t address,
                       uint64_t length) {
    (void)mtd;
    if (!flash_range(address, length) ||
        address % RAMFLASH_ERASE_SIZE || length % RAMFLASH_ERASE_SIZE)
        return -22;
    lock_flash();
    for (uint64_t block = address / RAMFLASH_ERASE_SIZE;
         block < (address + length) / RAMFLASH_ERASE_SIZE; ++block) {
        if (ramflash_bad[block]) {
            unlock_flash();
            return -5;
        }
    }
    for (uint64_t i = address; i < address + length; ++i)
        ramflash_data[i] = 0xffu;
    unlock_flash();
    return 0;
}
static int flash_is_bad(dnl_mtd_device_t *mtd, uint64_t address) {
    (void)mtd;
    if (address >= RAMFLASH_SIZE) return -22;
    lock_flash();
    int bad = ramflash_bad[address / RAMFLASH_ERASE_SIZE] ? 1 : 0;
    unlock_flash();
    return bad;
}
static int flash_mark_bad(dnl_mtd_device_t *mtd, uint64_t address) {
    (void)mtd;
    if (address >= RAMFLASH_SIZE) return -22;
    lock_flash();
    ramflash_bad[address / RAMFLASH_ERASE_SIZE] = 1u;
    unlock_flash();
    return 0;
}
static int flash_sync(dnl_mtd_device_t *mtd) {
    (void)mtd;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    return 0;
}
static const dnl_mtd_ops_t ramflash_ops = {
    .read = flash_read,
    .write = flash_write,
    .erase = flash_erase,
    .is_bad = flash_is_bad,
    .mark_bad = flash_mark_bad,
    .sync = flash_sync
};

int dnl_mtd_ram_test_init(void) {
    if (ramflash_ready) return 0;
    for (size_t i = 0; i < RAMFLASH_SIZE; ++i)
        ramflash_data[i] = 0xffu;
    for (size_t i = 0; i < RAMFLASH_BLOCKS; ++i)
        ramflash_bad[i] = 0;
    if (dnl_mtd_init(&ramflash_device, "ramflash0", &ramflash_ops, 0,
            RAMFLASH_SIZE, RAMFLASH_ERASE_SIZE, 1u, 0u,
            DNL_MTD_TYPE_NOR, DNL_MTD_WRITEABLE | DNL_MTD_BIT_WRITEABLE) != 0)
        return -1;
    if (dnl_mtd_register(&ramflash_device) != 0)
        return -1;
    ramflash_ready = 1u;
    return 0;
}
