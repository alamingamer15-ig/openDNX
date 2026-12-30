#include <linux/init.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/printk.h>
#include <linux/spinlock.h>
#include "device/device.h"

MODULE_INFO(name, "rtc_cmos");
MODULE_LICENSE("GPL");
MODULE_AUTHOR("openDNX");
MODULE_DESCRIPTION("x86 MC146818 CMOS Real-Time Clock driver");
MODULE_VERSION("1.0.0");
MODULE_VERMAGIC();

#define CMOS_ADDR_PORT 0x70ul
#define CMOS_DATA_PORT 0x71ul

#define RTC_SECONDS    0x00u
#define RTC_MINUTES    0x02u
#define RTC_HOURS      0x04u
#define RTC_DAY        0x07u
#define RTC_MONTH      0x08u
#define RTC_YEAR       0x09u
#define RTC_REG_A      0x0au
#define RTC_REG_B      0x0bu
#define RTC_UIP_BIT    0x80u
#define RTC_BCD_BINARY 0x04u
#define RTC_24H_MODE   0x02u

struct rtc_cmos_time {
    uint16_t year;
    uint8_t month;
    uint8_t day;
    uint8_t hour;
    uint8_t minute;
    uint8_t second;
};

static dnl_spinlock_t rtc_lock;
static dnl_device_t rtc_dev;
static uint8_t rtc_registered = 0;

static uint8_t cmos_read(uint8_t reg) {
    outb((uint8_t)(reg | 0x80u), CMOS_ADDR_PORT); /* keep NMI disabled */
    return inb(CMOS_DATA_PORT);
}

static uint8_t bcd_to_bin(uint8_t value) {
    return (uint8_t)((value & 0x0fu) + ((value >> 4) * 10u));
}

static int rtc_updating(void) {
    return (cmos_read(RTC_REG_A) & RTC_UIP_BIT) != 0u;
}

int rtc_cmos_read_time(struct rtc_cmos_time *out) {
    uint64_t flags;
    uint8_t sec, min, hour, day, month, year, reg_b;
    uint32_t spins = 0u;

    if (!out)
        return -22; /* -EINVAL */

    flags = dnl_spin_lock_irqsave(&rtc_lock);
    while (rtc_updating() && spins < 100000u) {
        cpu_relax();
        spins++;
    }

    sec = cmos_read(RTC_SECONDS);
    min = cmos_read(RTC_MINUTES);
    hour = cmos_read(RTC_HOURS);
    day = cmos_read(RTC_DAY);
    month = cmos_read(RTC_MONTH);
    year = cmos_read(RTC_YEAR);
    reg_b = cmos_read(RTC_REG_B);
    dnl_spin_unlock_irqrestore(&rtc_lock, flags);

    if ((reg_b & RTC_BCD_BINARY) == 0u) {
        sec = bcd_to_bin(sec);
        min = bcd_to_bin(min);
        hour = (uint8_t)(bcd_to_bin((uint8_t)(hour & 0x7fu)) | (hour & 0x80u));
        day = bcd_to_bin(day);
        month = bcd_to_bin(month);
        year = bcd_to_bin(year);
    }

    if ((reg_b & RTC_24H_MODE) == 0u && (hour & 0x80u) != 0u) {
        hour = (uint8_t)(((hour & 0x7fu) + 12u) % 24u);
    } else {
        hour &= 0x7fu;
    }

    out->second = sec;
    out->minute = min;
    out->hour = hour;
    out->day = day;
    out->month = month;
    out->year = (uint16_t)(2000u + year);
    return 0;
}
EXPORT_SYMBOL_GPL(rtc_cmos_read_time);

static int64_t rtc_dev_read(dnl_device_t *dev, uint64_t offset,
                            void *buffer, uint64_t length) {
    struct rtc_cmos_time t;
    (void)dev;
    if (offset != 0u || !buffer || length < sizeof(t))
        return -22;
    if (rtc_cmos_read_time(&t) != 0)
        return -5;
    *(struct rtc_cmos_time *)buffer = t;
    return (int64_t)sizeof(t);
}

static const dnl_device_ops_t rtc_ops = {
    .read = rtc_dev_read
};

static int __init rtc_cmos_init(void) {
    struct rtc_cmos_time t;
    int rc;

    dnl_spinlock_init(&rtc_lock);
    rc = dnl_device_init(&rtc_dev, "rtc0", DNL_DEVICE_CLASS_TIMER, &rtc_ops, 0);
    if (rc != 0)
        return rc;
    rc = dnl_device_register(&rtc_dev);
    if (rc != 0)
        return rc;
    rtc_registered = 1;

    if (rtc_cmos_read_time(&t) == 0) {
        pr_info("rtc_cmos: registered rtc0 (%u-%u-%u %u:%u:%u UTC)\n",
                (unsigned)t.year, (unsigned)t.month, (unsigned)t.day,
                (unsigned)t.hour, (unsigned)t.minute, (unsigned)t.second);
    } else {
        pr_warn("rtc_cmos: registered rtc0 (initial read failed)\n");
    }
    return 0;
}

static void __exit rtc_cmos_exit(void) {
    if (rtc_registered) {
        (void)dnl_device_unregister(&rtc_dev);
        rtc_registered = 0;
    }
    pr_info("rtc_cmos: unregistered rtc0\n");
}

module_init(rtc_cmos_init);
module_exit(rtc_cmos_exit);
