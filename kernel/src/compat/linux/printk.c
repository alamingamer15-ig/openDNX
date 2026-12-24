#include "compat/linux/printk.h"
#include "drivers/serial/uart16550.h"
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

static int put_char(char c) {
    if (c == '\n')
        (void)dnl_uart16550_putc('\r');
    (void)dnl_uart16550_putc((uint8_t)c);
    return 1;
}

static int put_str(const char *s) {
    int count = 0;
    if (!s)
        s = "(null)";
    while (*s) {
        count += put_char(*s++);
    }
    return count;
}

static int put_uint(uint64_t val, unsigned int base, int uppercase) {
    static const char lower[] = "0123456789abcdef";
    static const char upper[] = "0123456789ABCDEF";
    const char *digits = uppercase ? upper : lower;
    char buf[32];
    size_t n = 0u;
    int count = 0;

    if (base < 2u || base > 16u)
        base = 10u;
    if (val == 0u)
        return put_char('0');

    while (val != 0u && n < sizeof(buf)) {
        buf[n++] = digits[val % base];
        val /= base;
    }
    while (n > 0u) {
        count += put_char(buf[--n]);
    }
    return count;
}

int printk(const char *fmt, ...) {
    va_list ap;
    int count = 0;

    if (!fmt)
        return 0;

    /* Strip optional Linux KERN_* log-level prefix ("\001[0-7]"). */
    if (fmt[0] == '\001' && fmt[1] >= '0' && fmt[1] <= '7') {
        const char *tag = 0;
        switch (fmt[1]) {
        case '0': tag = "[EMERG] "; break;
        case '1': tag = "[ALERT] "; break;
        case '2': tag = "[CRIT] ";  break;
        case '3': tag = "[ERR] ";   break;
        case '4': tag = "[WARN] ";  break;
        case '5': tag = "[NOTE] ";  break;
        case '6': tag = "[INFO] ";  break;
        case '7': tag = "[DBG] ";   break;
        default: break;
        }
        if (tag)
            count += put_str(tag);
        fmt += 2;
    }

    va_start(ap, fmt);
    while (*fmt) {
        if (*fmt != '%') {
            count += put_char(*fmt++);
            continue;
        }
        fmt++;
        int is_long = 0;
        int is_ll = 0;
        if (*fmt == 'l') {
            is_long = 1;
            fmt++;
            if (*fmt == 'l') {
                is_ll = 1;
                fmt++;
            }
        } else if (*fmt == 'z') {
            is_long = 1;
            fmt++;
        }

        switch (*fmt) {
        case '%':
            count += put_char('%');
            break;
        case 'c':
            count += put_char((char)va_arg(ap, int));
            break;
        case 's':
            count += put_str(va_arg(ap, const char *));
            break;
        case 'd':
        case 'i': {
            int64_t v = is_ll ? va_arg(ap, long long)
                              : (is_long ? va_arg(ap, long)
                                         : va_arg(ap, int));
            if (v < 0) {
                count += put_char('-');
                count += put_uint((uint64_t)(-(v + 1)) + 1u, 10u, 0);
            } else {
                count += put_uint((uint64_t)v, 10u, 0);
            }
            break;
        }
        case 'u': {
            uint64_t v = is_ll ? va_arg(ap, unsigned long long)
                               : (is_long ? va_arg(ap, unsigned long)
                                          : va_arg(ap, unsigned int));
            count += put_uint(v, 10u, 0);
            break;
        }
        case 'x':
        case 'X': {
            uint64_t v = is_ll ? va_arg(ap, unsigned long long)
                               : (is_long ? va_arg(ap, unsigned long)
                                          : va_arg(ap, unsigned int));
            count += put_uint(v, 16u, *fmt == 'X');
            break;
        }
        case 'p': {
            uintptr_t p = (uintptr_t)va_arg(ap, void *);
            count += put_str("0x");
            count += put_uint((uint64_t)p, 16u, 0);
            break;
        }
        case '\0':
            va_end(ap);
            return count;
        default:
            count += put_char('%');
            count += put_char(*fmt);
            break;
        }
        fmt++;
    }
    va_end(ap);
    return count;
}
