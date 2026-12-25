#include "boot/boot_info.h"
#include "arch/x86_64/interrupts.h"
#include "arch/x86_64/gdt.h"
#include "proc/process.h"
#include "proc/thread.h"
#include "device/device.h"
#include "exec/elf64.h"
#include "arch/x86_64/user_mode.h"
#include "arch/x86_64/pic.h"
#include "arch/x86_64/pit.h"
#include "arch/x86_64/apic.h"
#include "arch/x86_64/pci.h"
#include "compat/linux/pci.h"
#include "modules/smp.h"
#include "modules/linux_elf64.h"
#include "modules/kmod.h"
#include "mm/pmm.h"
#include "mm/dma.h"
#include "mm/heap.h"
#include "mm/vmm.h"
#include "mm/uaccess.h"
#include "sched/task.h"
#include "cpu/scheduler.h"
#include "cpu/local.h"
#include "gpu/scheduler.h"
#include "sync/wait_queue.h"
#include "sync/mutex.h"
#include "kernel/object.h"
#include "ipc/event.h"
#include "ipc/port.h"
#include "time/timer.h"
#include "sync/spinlock.h"
#include "sync/rwlock.h"
#include "fs/vfs.h"
#include "mtd/mtd.h"
#include "fs/initramfs.h"
#include "drivers/ata_pio.h"
#include "drivers/virtio_blk.h"
#include "fs/ext2.h"
#include "fs/partition.h"
#include "drivers/serial/uart16550.h"
#include "drivers/input/ps2_keyboard.h"
#include "compat/linux/interrupt.h"
#include "compat/linux/spinlock.h"
#include "compat/linux/workqueue.h"
#include "compat/linux/completion.h"
#include <stdint.h>

static _Noreturn void kernel_test_halt(const char *reason);
static void serial_write(const char *text);
static void screen_console_char(char value);
static dnl_ext2_fs_t root_ext2;
static dnl_block_device_t root_partition_device;

static int ext2_vfs_write_chmod_self_test(void) {
    uint8_t original[128], verify[128];
    dnl_linux_stat_t before, after;
    if (dnl_vfs_process_init(1u) != 0)
        return -1;
    int64_t fd = dnl_vfs_open(1u, "/readme.txt",
                              DNL_VFS_O_RDWR, 0u);
    if (fd < 3)
        return -1;
    int64_t length = dnl_vfs_read(1u, (int)fd, original,
                                  sizeof(original));
    if (length <= 0 ||
        dnl_vfs_fstat(1u, (int)fd, &before) != 0 ||
        dnl_vfs_lseek(1u, (int)fd, 0, 0) != 0 ||
        dnl_vfs_write(1u, (int)fd, original, (size_t)length) != length ||
        dnl_vfs_lseek(1u, (int)fd, 0, 0) != 0 ||
        dnl_vfs_read(1u, (int)fd, verify, (size_t)length) != length)
        return -1;
    for (int64_t i = 0; i < length; ++i)
        if (original[i] != verify[i])
            return -1;
    if (dnl_vfs_fchmod(1u, (int)fd, 0640u) != 0 ||
        dnl_vfs_fstat(1u, (int)fd, &after) != 0 ||
        (after.st_mode & 07777u) != 0640u ||
        dnl_vfs_fchmod(1u, (int)fd, before.st_mode & 07777u) != 0 ||
        dnl_vfs_close(1u, (int)fd) != 0)
        return -1;
    /* Create a new disk-backed file, then verify it through a fresh open.
     * On the second QEMU boot the same file must already contain this payload,
     * proving the directory entry, inode, allocation bitmap and data survived. */
    static const char persistent_text[] = "openDNX ext2 persistent-file test v1\n";
    int64_t created = dnl_vfs_open(1u, "/vfs-persistent-test.txt",
        DNL_VFS_O_CREAT | DNL_VFS_O_EXCL | DNL_VFS_O_RDWR, 0644u);
    if (created >= 3) {
        if (dnl_vfs_write(1u, (int)created, persistent_text,
                          sizeof(persistent_text) - 1u) !=
                (int64_t)(sizeof(persistent_text) - 1u) ||
            dnl_vfs_close(1u, (int)created) != 0)
            return -1;
    } else {
        created = dnl_vfs_open(1u, "/vfs-persistent-test.txt",
                               DNL_VFS_O_RDONLY, 0u);
        char persistent_verify[sizeof(persistent_text)];
        if (created < 3 ||
            dnl_vfs_read(1u, (int)created, persistent_verify,
                         sizeof(persistent_text) - 1u) !=
                (int64_t)(sizeof(persistent_text) - 1u))
            return -1;
        for (size_t i = 0; i < sizeof(persistent_text) - 1u; ++i)
            if (persistent_verify[i] != persistent_text[i])
                return -1;
        if (dnl_vfs_close(1u, (int)created) != 0)
            return -1;
    }
    dnl_vfs_process_close_all(1u);
    return 0;
}

static void linux_module_inspector_self_test(void) {
    dnl_linux_module_info_t info;
    const uint8_t short_image[8] = {0};
    if (dnl_linux_module_inspect(0, 0, &info) != DNL_KMOD_E_ARGUMENT ||
        dnl_linux_module_inspect(short_image, sizeof(short_image), &info) !=
            DNL_KMOD_E_TRUNCATED)
        kernel_test_halt("Linux module inspector: input validation failed");
    serial_write("Linux .ko inspector: argument and truncated-image checks passed (inspection only)\n");
}



static void serial_init(void) {
    (void)dnl_uart16550_init(0x3f8u, 1843200u, 115200u);
}
static void serial_char(char value) {
    (void)dnl_uart16550_putc((uint8_t)value);
    screen_console_char(value);
}
static void serial_write(const char *text) {
    if (!text) return;
    while (*text) {
        if (*text == '\n') serial_char('\r');
        serial_char(*text++);
    }
}
static void serial_u64(uint64_t value) {
    char buffer[20];
    unsigned length = 0;
    if (!value) { serial_char('0'); return; }
    while (value) {
        buffer[length++] = (char)('0' + value % 10);
        value /= 10;
    }
    while (length) serial_char(buffer[--length]);
}

static const uint8_t *glyph(char c) {
    static const uint8_t blank[7] = {0};
    static const uint8_t letters[26][7] = {
        {14,17,17,31,17,17,17},{30,17,17,30,17,17,30},{14,17,16,16,16,17,14},
        {30,17,17,17,17,17,30},{31,16,16,30,16,16,31},{31,16,16,30,16,16,16},
        {14,17,16,23,17,17,15},{17,17,17,31,17,17,17},{14,4,4,4,4,4,14},
        {7,2,2,2,18,18,12},{17,18,20,24,20,18,17},{16,16,16,16,16,16,31},
        {17,27,21,21,17,17,17},{17,25,21,19,17,17,17},{14,17,17,17,17,17,14},
        {30,17,17,30,16,16,16},{14,17,17,17,21,18,13},{30,17,17,30,20,18,17},
        {15,16,16,14,1,1,30},{31,4,4,4,4,4,4},{17,17,17,17,17,17,14},
        {17,17,17,17,17,10,4},{17,17,17,21,21,21,10},{17,17,10,4,10,17,17},
        {17,17,10,4,4,4,4},{31,1,2,4,8,16,31}
    };
    static const uint8_t digits[10][7] = {
        {14,17,19,21,25,17,14},{4,12,4,4,4,4,14},{14,17,1,2,4,8,31},
        {30,1,1,14,1,1,30},{2,6,10,18,31,2,2},{31,16,16,30,1,1,30},
        {14,16,16,30,17,17,14},{31,1,2,4,8,8,8},{14,17,17,14,17,17,14},
        {14,17,17,15,1,1,14}
    };
    static const uint8_t dash[7] = {0,0,0,31,0,0,0};
    static const uint8_t colon[7] = {0,4,4,0,4,4,0};
    static const uint8_t dot[7] = {0,0,0,0,0,12,12};
    static const uint8_t slash[7] = {1,2,2,4,8,8,16};
    static const uint8_t underscore[7] = {0,0,0,0,0,0,31};
    static const uint8_t left_bracket[7] = {14,8,8,8,8,8,14};
    static const uint8_t right_bracket[7] = {14,2,2,2,2,2,14};
    static const uint8_t paren[7] = {2,4,8,8,8,4,2};
    static const uint8_t equal[7] = {0,31,0,31,0,0,0};
    static const uint8_t comma[7] = {0,0,0,0,4,4,8};
    static const uint8_t plus[7] = {0,4,4,31,4,4,0};
    static const uint8_t bang[7] = {4,4,4,4,4,0,4};
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    if (c >= 'A' && c <= 'Z') return letters[c - 'A'];
    if (c >= '0' && c <= '9') return digits[c - '0'];
    if (c == '-') return dash;
    if (c == ':') return colon;
    if (c == '.') return dot;
    if (c == '/') return slash;
    if (c == '_') return underscore;
    if (c == '[') return left_bracket;
    if (c == ']') return right_bracket;
    if (c == '(' || c == ')') return paren;
    if (c == '=') return equal;
    if (c == ',') return comma;
    if (c == '+') return plus;
    if (c == '!') return bang;
    return blank;
}
static void pixel(const dnl_framebuffer_t *fb, uint32_t x, uint32_t y,
                  uint32_t color) {
    if (x >= fb->width || y >= fb->height || fb->bits_per_pixel != 32) return;
    volatile uint32_t *row =
        (volatile uint32_t *)(uintptr_t)(fb->address + (uint64_t)y * fb->pitch);
    row[x] = color;
}
static void draw_text(const dnl_framebuffer_t *fb, uint32_t x, uint32_t y,
                      const char *str, uint32_t color, uint32_t scale) {
    for (; *str; ++str, x += 6 * scale) {
        const uint8_t *rows = glyph(*str);
        for (uint32_t gy = 0; gy < 7; ++gy)
            for (uint32_t gx = 0; gx < 5; ++gx)
                if (rows[gy] & (1u << (4 - gx)))
                    for (uint32_t sy = 0; sy < scale; ++sy)
                        for (uint32_t sx = 0; sx < scale; ++sx)
                            pixel(fb, x + gx * scale + sx,
                                  y + gy * scale + sy, color);
    }
}
static const dnl_framebuffer_t *console_fb;
static uint32_t console_x;
static uint32_t console_y;
static const uint32_t console_margin = 8;
static const uint32_t console_line_height = 10;
static const uint32_t console_color = 0x00d8e6f5;

static void screen_console_scroll(void) {
    if (!console_fb || console_fb->height <= console_line_height) return;
    const dnl_framebuffer_t *fb = console_fb;
    for (uint32_t y = 0; y < fb->height - console_line_height; ++y) {
        volatile uint32_t *dst = (volatile uint32_t *)(uintptr_t)(fb->address + (uint64_t)y * fb->pitch);
        volatile uint32_t *src = (volatile uint32_t *)(uintptr_t)(fb->address + (uint64_t)(y + console_line_height) * fb->pitch);
        for (uint32_t x = 0; x < fb->width; ++x) dst[x] = src[x];
    }
    for (uint32_t y = fb->height - console_line_height; y < fb->height; ++y)
        for (uint32_t x = 0; x < fb->width; ++x) pixel(fb, x, y, 0x00000000);
    console_y = fb->height - console_line_height;
}

static void screen_console_char(char value) {
    if (!console_fb) return;
    if (value == '\r') return;
    if (value == '\n') {
        console_x = console_margin;
        console_y += console_line_height;
    } else if (value == '\t') {
        console_x = ((console_x / 48u) + 1u) * 48u;
    } else {
        if (console_x + 6u > console_fb->width - console_margin) {
            console_x = console_margin;
            console_y += console_line_height;
        }
        if (console_y + 7u >= console_fb->height) screen_console_scroll();
        char one[2] = { value, 0 };
        draw_text(console_fb, console_x, console_y, one, console_color, 1);
        console_x += 6u;
    }
    if (console_y + 7u >= console_fb->height) screen_console_scroll();
}

static void screen_boot_message(const dnl_framebuffer_t *fb) {
    console_fb = 0;
    if (!fb || fb->type != 1 || fb->bits_per_pixel != 32 || !fb->address) return;
    for (uint32_t y = 0; y < fb->height; ++y)
        for (uint32_t x = 0; x < fb->width; ++x)
            pixel(fb, x, y, 0x00000000);
    /* Keep the framebuffer black; kernel diagnostics begin at the top-left. */
    console_fb = fb;
    console_x = console_margin;
    console_y = console_margin;
}


typedef struct {
    dnl_kernel_object_t base;
    uint64_t marker;
} object_test_t;

static uint32_t object_test_destroyed;

static void object_test_destroy(dnl_kernel_object_t *base) {
    (void)base;
    ++object_test_destroyed;
}

static void kernel_object_self_test(void) {
    object_test_t object;
    dnl_handle_table_t first, second;
    uint32_t handle = 0, duplicate = 0;
    object_test_destroyed = 0;
    object.marker = 0x444e4c4f424a4543ull;
    dnl_object_init(&object.base, DNL_OBJECT_EVENT, object_test_destroy);
    dnl_handle_table_init(&first);
    dnl_handle_table_init(&second);
    if (dnl_handle_install(&first, &object.base,
            DNL_OBJECT_RIGHT_READ | DNL_OBJECT_RIGHT_WAIT |
            DNL_OBJECT_RIGHT_DUP, &handle) != 0 ||
        object.base.references != 2u)
        kernel_test_halt("Objects: handle installation failed");
    dnl_kernel_object_t *looked_up = dnl_handle_lookup_ref(
        &first, handle, DNL_OBJECT_EVENT, DNL_OBJECT_RIGHT_WAIT);
    if (looked_up != &object.base || object.base.references != 3u)
        kernel_test_halt("Objects: typed lookup/reference failed");
    dnl_object_put(looked_up);
    if (dnl_handle_duplicate(&first, &second, handle,
            DNL_OBJECT_RIGHT_READ, &duplicate) != 0 ||
        object.base.references != 3u)
        kernel_test_halt("Objects: restricted handle duplication failed");
    if (dnl_handle_lookup_ref(&second, duplicate, DNL_OBJECT_EVENT,
            DNL_OBJECT_RIGHT_WRITE) != 0)
        kernel_test_halt("Objects: handle rights were not enforced");
    if (dnl_handle_close(&first, handle) != 0 ||
        dnl_handle_close(&first, handle) == 0 ||
        dnl_handle_lookup_ref(&first, handle, DNL_OBJECT_NONE, 0) != 0)
        kernel_test_halt("Objects: stale handle was accepted");
    dnl_handle_table_close_all(&second);
    if (object.base.references != 1u || object_test_destroyed != 0)
        kernel_test_halt("Objects: reference accounting failed");
    dnl_object_put(&object.base);
    if (object_test_destroyed != 1u)
        kernel_test_halt("Objects: finalizer did not run exactly once");
    serial_write("Kernel objects: references, typed handles, rights, duplication, stale-handle rejection and finalization passed\n");
}


static dnl_timer_t backend_test_timer;

static uint32_t device_test_destroyed;
static void device_test_destroy(dnl_kernel_object_t *object) {
    dnl_device_t *device = (dnl_device_t *)object;
    device->state = DNL_DEVICE_DEAD;
    ++device_test_destroyed;
}

static void device_self_test(void) {
    dnl_device_t device;
    dnl_device_t *found;
    const dnl_device_ops_t ops = {0};
    device_test_destroyed = 0;
    const uint32_t initial_count = dnl_device_count();
    dnl_device_t *uart = dnl_device_find_ref("ttyS0");
    if (!uart || uart->device_class != DNL_DEVICE_CLASS_CHARACTER)
        kernel_test_halt("Device: UART driver was not registered");
    dnl_device_put(uart);
    dnl_device_t *keyboard = dnl_device_find_ref("keyboard0");
    if (keyboard) {
        if (keyboard->device_class != DNL_DEVICE_CLASS_INPUT)
            kernel_test_halt("Device: keyboard class mismatch");
        dnl_device_put(keyboard);
    }
    if (dnl_device_init(&device, "test-console", DNL_DEVICE_CLASS_CHARACTER,
                        &ops, 0) != 0)
        kernel_test_halt("Device: initialization failed");
    device.object.destroy = device_test_destroy;
    if (dnl_device_register(&device) != 0 ||
        dnl_device_count() != initial_count + 1u)
        kernel_test_halt("Device: registration failed");
    found = dnl_device_find_ref("test-console");
    dnl_device_t *by_id = dnl_device_get_by_id_ref(device.id);
    if (found != &device || by_id != &device)
        kernel_test_halt("Device: registry lookup failed");
    dnl_device_put(found);
    dnl_device_put(by_id);
    if (dnl_device_unregister(&device) != 0 ||
        dnl_device_count() != initial_count)
        kernel_test_halt("Device: unregister failed");
    dnl_object_put(&device.object);
    if (device_test_destroyed != 1u || device.state != DNL_DEVICE_DEAD)
        kernel_test_halt("Device: reference cleanup/finalizer failed");
    serial_write("Device management: registration, name/ID lookup, references and removal passed\n");
}


static irqreturn_t irq_registration_test_handler(int irq, void *dev_id) {
    (void)irq;
    (void)dev_id;
    return IRQ_HANDLED;
}
static int irq_registration_token_a;
static int irq_registration_token_b;
static irqreturn_t irq_threaded_test_handler(int irq, void *dev_id) {
    (void)irq;
    (void)dev_id;
    return IRQ_WAKE_THREAD;
}
static irqreturn_t irq_threaded_test_fn(int irq, void *dev_id) {
    (void)irq;
    (void)dev_id;
    return IRQ_HANDLED;
}
static int irq_registration_thread_token;
static void irq_registration_self_test(void) {
    if (request_irq(1u, irq_registration_test_handler, IRQF_SHARED,
                    "dnl-irq-a", &irq_registration_token_a) != 0 ||
        request_irq(1u, irq_registration_test_handler, IRQF_SHARED,
                    "dnl-irq-b", &irq_registration_token_b) != 0 ||
        request_irq(1u, irq_registration_test_handler, 0,
                    "dnl-irq-conflict", 0) == 0)
        kernel_test_halt("IRQ: shared registration rules failed");
    free_irq(1u, &irq_registration_token_a);
    free_irq(1u, &irq_registration_token_b);
    if (request_irq(1u, irq_registration_test_handler, 0,
                    "dnl-irq-exclusive", 0) != 0)
        kernel_test_halt("IRQ: exclusive registration failed");
    synchronize_irq(1u);
    free_irq(1u, 0);
    if (request_threaded_irq(1u, irq_threaded_test_handler,
            irq_threaded_test_fn, 0, "dnl-irq-threaded",
            &irq_registration_thread_token) != 0)
        kernel_test_halt("IRQ: threaded registration failed");
    free_irq(1u, &irq_registration_thread_token);
    serial_write("Linux IRQ API: shared/exclusive and threaded request, free and synchronization passed\n");
}

static uint32_t pci_test_probe_count;
static uint32_t pci_test_remove_count;
static int pci_test_probe(dnl_pci_device_t *device) {
    if (!device || device->driver_data)
        return -1;
    device->driver_data = &pci_test_probe_count;
    ++pci_test_probe_count;
    return 0;
}
static void pci_test_remove(dnl_pci_device_t *device) {
    if (device && device->driver_data == &pci_test_probe_count)
        ++pci_test_remove_count;
}
static const dnl_pci_device_id_t pci_test_ids[] = {
    { DNL_PCI_ANY_ID, DNL_PCI_ANY_ID, 0u, 0u }
};
static dnl_pci_driver_t pci_test_driver = {
    "dnl-pci-selftest", pci_test_ids, 1u,
    pci_test_probe, pci_test_remove
};
static uint32_t linux_pci_probe_count;
static uint32_t linux_pci_remove_count;
static int linux_pci_test_probe(struct pci_dev *device,
                               const struct pci_device_id *id) {
    if (!device || !device->dnx || !id) return -1;
    ++linux_pci_probe_count;
    return 0;
}
static void linux_pci_test_remove(struct pci_dev *device) {
    if (device) ++linux_pci_remove_count;
}
static const struct pci_device_id linux_pci_test_ids[] = {
    { .vendor = PCI_ANY_ID, .device = PCI_ANY_ID,
      .subvendor = PCI_ANY_ID, .subdevice = PCI_ANY_ID },
    {0}
};
static struct pci_driver linux_pci_test_driver = {
    .name = "linux-pci-selftest",
    .id_table = linux_pci_test_ids,
    .probe = linux_pci_test_probe,
    .remove = linux_pci_test_remove
};

static void pci_driver_self_test(void) {
    dnl_pci_device_t synthetic = {0};
    dnl_pci_bar_t bar;
    synthetic.bars[0] = 0x1234500cu;
    synthetic.bars[1] = 0x00000001u;
    if (dnl_pci_bar_decode(&synthetic, 0u, &bar) != 0 ||
        !bar.valid || bar.type != DNL_PCI_BAR_MEMORY64 ||
        !bar.prefetchable || bar.base != 0x0000000112345000ull ||
        dnl_pci_bar_decode(&synthetic, 1u, &bar) == 0)
        kernel_test_halt("PCI: 64-bit BAR decoding/slot validation failed");
    synthetic.bars[0] = 0x000abc02u;
    if (dnl_pci_bar_decode(&synthetic, 0u, &bar) != 0 ||
        bar.type != DNL_PCI_BAR_MEMORY32 || bar.base != 0x000abc00ull)
        kernel_test_halt("PCI: below-1-MiB BAR decoding failed");
    synthetic.bars[0] = 0x0000c001u;
    if (dnl_pci_bar_decode(&synthetic, 0u, &bar) != 0 ||
        bar.type != DNL_PCI_BAR_IO || bar.base != 0x0000c000ull)
        kernel_test_halt("PCI: I/O BAR decoding failed");

    const uint32_t count = dnl_pci_device_count();
    if (!count)
        kernel_test_halt("PCI: no functions available for driver-core test");

    /* Exercise BAR sizing on real emulated hardware and verify restoration. */
    uint32_t sized_bars = 0;
    for (uint32_t n = 0; n < count; ++n) {
        dnl_pci_device_t found;
        if (dnl_pci_device_get(n, &found) != 0)
            kernel_test_halt("PCI: device snapshot failed during BAR test");
        uint32_t command_before = 0;
        if (dnl_pci_config_read32(found.bus, found.device, found.function,
                                  0x04u, &command_before) != 0)
            kernel_test_halt("PCI: command register read failed");
        for (uint32_t bar_index = 0; bar_index < DNL_PCI_BAR_COUNT;
             ++bar_index) {
            dnl_pci_bar_t decoded;
            if (dnl_pci_bar_decode(&found, bar_index, &decoded) != 0 ||
                decoded.type == DNL_PCI_BAR_NONE)
                continue;
            uint64_t bar_size = 0;
            if (dnl_pci_bar_size(&found, bar_index, &bar_size) != 0 ||
                !bar_size || (bar_size & (bar_size - 1u)))
                kernel_test_halt("PCI: hardware BAR size probe failed");
            uint32_t restored_low = 0;
            if (dnl_pci_config_read32(found.bus, found.device, found.function,
                    (uint8_t)(0x10u + bar_index * 4u), &restored_low) != 0 ||
                restored_low != found.bars[bar_index])
                kernel_test_halt("PCI: BAR probe did not restore BAR value");
            if (decoded.type == DNL_PCI_BAR_MEMORY64) {
                uint32_t restored_high = 0;
                if (dnl_pci_config_read32(found.bus, found.device,
                        found.function,
                        (uint8_t)(0x14u + bar_index * 4u),
                        &restored_high) != 0 ||
                    restored_high != found.bars[bar_index + 1u])
                    kernel_test_halt("PCI: BAR probe did not restore upper dword");
            }
            ++sized_bars;
        }
        uint32_t command_after = 0;
        if (dnl_pci_config_read32(found.bus, found.device, found.function,
                                  0x04u, &command_after) != 0 ||
            (uint16_t)command_after != (uint16_t)command_before)
            kernel_test_halt("PCI: BAR probe did not restore command register");
    }
    if (!sized_bars)
        kernel_test_halt("PCI: no assigned BARs available for sizing test");

    pci_test_probe_count = 0;
    pci_test_remove_count = 0;
    if (dnl_pci_register_driver(&pci_test_driver) != 0 ||
        pci_test_probe_count != count)
        kernel_test_halt("PCI: driver matching/probe failed");
    for (uint32_t i = 0; i < count; ++i) {
        dnl_pci_device_t found;
        if (dnl_pci_device_get(i, &found) != 0 ||
            found.driver != &pci_test_driver)
            kernel_test_halt("PCI: bound-driver lookup failed");
    }
    if (dnl_pci_unregister_driver(&pci_test_driver) != 0 ||
        pci_test_remove_count != count)
        kernel_test_halt("PCI: driver remove/unbind failed");
    serial_write("PCI: I/O/64-bit BAR decoding, wildcard matching, probe, binding, remove and unbind passed\n");
    linux_pci_probe_count = 0;
    linux_pci_remove_count = 0;
    if (pci_register_driver(&linux_pci_test_driver) != 0 ||
        linux_pci_probe_count != count)
        kernel_test_halt("Linux PCI: adapter registration/probe failed");
    pci_unregister_driver(&linux_pci_test_driver);
    if (linux_pci_remove_count != count)
        kernel_test_halt("Linux PCI: adapter remove/unbind failed");
    serial_write("Linux PCI compatibility: driver registration, ID matching, probe and remove passed\n");
}

static void dma_allocator_self_test(void) {
    const uint64_t before = pmm_allocated_pages();
    uint64_t dma_address = 0;
    const size_t bytes = 6000u;
    void *buffer = dnl_dma_alloc_coherent(bytes, 8192u, 0xffffffffull,
                                          &dma_address);
    if (!buffer || (dma_address & 8191u) ||
        (uint64_t)(uintptr_t)buffer != dma_address)
        kernel_test_halt("DMA: aligned allocation failed");
    volatile uint8_t *data = (volatile uint8_t *)buffer;
    for (uint32_t i = 0; i < 8192u; ++i)
        if (data[i] != 0u)
            kernel_test_halt("DMA: allocation was not zeroed");
    data[0] = 0xa5u;
    data[5999] = 0x5au;
    if (data[0] != 0xa5u || data[5999] != 0x5au)
        kernel_test_halt("DMA: buffer access failed");
    uint64_t mapped_address = 0;
    if (dnl_dma_map_single(buffer, bytes, 0xffffffffull,
            DNL_DMA_BIDIRECTIONAL, &mapped_address) != 0 ||
        mapped_address != dma_address ||
        dnl_dma_sync_single_for_device(mapped_address, bytes,
            DNL_DMA_BIDIRECTIONAL) != 0 ||
        dnl_dma_sync_single_for_cpu(mapped_address, bytes,
            DNL_DMA_BIDIRECTIONAL) != 0 ||
        dnl_dma_unmap_single(mapped_address, bytes,
            DNL_DMA_BIDIRECTIONAL) != 0)
        kernel_test_halt("DMA: direct mapping/synchronization failed");
    if (dnl_dma_free_coherent(buffer, bytes, dma_address) != 0 ||
        pmm_allocated_pages() != before)
        kernel_test_halt("DMA: contiguous allocation release failed");
    serial_write("DMA: contiguous coherent allocation, direct mapping, synchronization and release passed\n");
}

static volatile uint32_t workqueue_test_count;
static struct completion workqueue_test_completion;
static void workqueue_test_callback(struct work_struct *work) {
    (void)work;
    __atomic_add_fetch(&workqueue_test_count, 1u, __ATOMIC_SEQ_CST);
    complete(&workqueue_test_completion);
}
static struct work_struct workqueue_test_item;
static void linux_workqueue_self_test(void) {
    if (dnl_workqueue_init() != 0)
        kernel_test_halt("Linux workqueue: worker initialization failed");
    workqueue_test_count = 0;
    init_completion(&workqueue_test_completion);
    dnl_init_work(&workqueue_test_item, workqueue_test_callback);
    if (!schedule_work(&workqueue_test_item))
        kernel_test_halt("Linux workqueue: scheduling failed");
    wait_for_completion(&workqueue_test_completion);
    flush_work(&workqueue_test_item);

    reinit_completion(&workqueue_test_completion);
    struct workqueue_struct *test_queue =
        alloc_workqueue("linux-wq-test", 0u, 1);
    if (!test_queue)
        kernel_test_halt("Linux workqueue: private queue creation failed");
    dnl_init_work(&workqueue_test_item, workqueue_test_callback);
    if (!queue_work(test_queue, &workqueue_test_item))
        kernel_test_halt("Linux workqueue: private queue submission failed");
    wait_for_completion(&workqueue_test_completion);
    flush_workqueue(test_queue);
    flush_work(&workqueue_test_item);
    destroy_workqueue(test_queue);

    if (__atomic_load_n(&workqueue_test_count, __ATOMIC_ACQUIRE) != 2u)
        kernel_test_halt("Linux workqueue: callback/flush/destroy failed");
    serial_write("Linux workqueue/completion: system/private workers, completion, flush and destroy passed\n");
}

static void kernel_backend_self_test(void) {
    dnl_event_t event;
    dnl_port_t port;
    dnl_message_t sent = { .type = 0x42u, .length = 4u,
                           .data = { 'T', 'E', 'S', 'T' } };
    dnl_message_t received = {0};
    dnl_spinlock_t spin;
    dnl_rwlock_t rw;

    dnl_event_init(&event, 0, 1);
    if (dnl_event_wait(&event) != 0 || event.signaled != 0u)
        kernel_test_halt("Backend: auto-reset event failed");
    if (dnl_event_signal(&event) != 0 ||
        dnl_event_wait(&event) != 0 ||
        dnl_event_reset(&event) != 0)
        kernel_test_halt("Backend: event signal/reset failed");

    dnl_port_init(&port);
    if (dnl_port_send(&port, &sent) != 0 ||
        dnl_port_receive(&port, &received) != 0 ||
        received.type != sent.type || received.length != sent.length ||
        received.data[0] != 'T' || received.data[3] != 'T')
        kernel_test_halt("Backend: IPC port message transfer failed");

    dnl_spinlock_init(&spin);
    uint64_t irq_flags = dnl_spin_lock_irqsave(&spin);
    dnl_spin_unlock_irqrestore(&spin, irq_flags);

    spinlock_t linux_spin;
    unsigned long linux_irq_flags = 0;
    spin_lock_init(&linux_spin);
    spin_lock(&linux_spin);
    if (!spin_is_locked(&linux_spin))
        kernel_test_halt("Linux spinlock API: lock state failed");
    spin_unlock(&linux_spin);
    if (!spin_trylock(&linux_spin))
        kernel_test_halt("Linux spinlock API: trylock failed");
    spin_unlock(&linux_spin);
    spin_lock_irqsave(&linux_spin, linux_irq_flags);
    spin_unlock_irqrestore(&linux_spin, linux_irq_flags);
    serial_write("Linux spinlock API: init, lock, trylock and IRQ-save passed\n");

    dnl_rwlock_init(&rw);
    dnl_rwlock_read_lock(&rw);
    dnl_rwlock_read_unlock(&rw);
    dnl_rwlock_write_lock(&rw);
    dnl_rwlock_write_unlock(&rw);

    if (dnl_timer_init(&backend_test_timer) != 0)
        kernel_test_halt("Backend: timer registration failed");
    if (dnl_timer_arm(&backend_test_timer, 2u) != 0)
        kernel_test_halt("Backend: timer arm failed");
    dnl_timer_tick(scheduler_ticks() + 2u);
    if (dnl_timer_wait(&backend_test_timer) != 0 ||
        backend_test_timer.armed != 0u ||
        backend_test_timer.expired != 1u)
        kernel_test_halt("Backend: timer expiry/wait failed");
    if (dnl_timer_cancel(&backend_test_timer) != 0)
        kernel_test_halt("Backend: timer cancel failed");
    dnl_object_put(&backend_test_timer.object);

    serial_write("Backend: events, IPC ports, timers, spinlocks and rwlocks passed\n");
}

#define PROCESS_TEST_DATA_VA (DNL_USER_VIRTUAL_BASE + DNL_PAGE_SIZE)

static volatile uint64_t process_test_terminated;
static volatile uint64_t process_thread_counter_a;
static volatile uint64_t process_thread_counter_b;
static uint64_t process_thread_a;
static uint64_t process_thread_b;
static volatile uint32_t process_thread_hang_started;
static dnl_kernel_object_t process_event_object;
static uint32_t process_event_destroyed;
static void process_event_destroy(dnl_kernel_object_t *object) {
    (void)object;
    ++process_event_destroyed;
}

static void process_thread_worker_a(void *argument) {
    (void)argument;
    for (uint32_t i = 0; i < 8u; ++i) {
        ++process_thread_counter_a;
        (void)scheduler_sleep_ticks(1u);
    }
}
static void process_thread_worker_b(void *argument) {
    (void)argument;
    for (uint32_t i = 0; i < 8u; ++i) {
        ++process_thread_counter_b;
        (void)scheduler_sleep_ticks(1u);
    }
}

static void process_thread_worker_hang(void *argument) {
    (void)argument;
    __atomic_store_n(&process_thread_hang_started, 1u, __ATOMIC_RELEASE);
    for (;;)
        __asm__ volatile("pause");
}



static void process_test_controller(void *argument) {
    const uint64_t pid = (uint64_t)(uintptr_t)argument;
    uint32_t counter = 0;
    for (uint32_t i = 0; i < 200u; ++i) {
        if (process_read_u32(pid, PROCESS_TEST_DATA_VA, &counter) == 0 &&
            counter > 1000u)
            break;
        (void)scheduler_sleep_ticks(1u);
    }
    if (counter <= 1000u)
        kernel_test_halt("Process: user task did not execute");
    uint32_t reported_pid = 0;
    if (process_read_u32(pid, PROCESS_TEST_DATA_VA + sizeof(uint32_t),
                         &reported_pid) != 0 || reported_pid != (uint32_t)pid)
        kernel_test_halt("Linux syscall getpid: ABI test failed");
    serial_write("Linux x86_64 syscall: getpid (39) passed from Ring 3\n");
    uint32_t write_result = 0;
    if (process_read_u32(pid, PROCESS_TEST_DATA_VA + 2u * sizeof(uint32_t),
                         &write_result) != 0 || write_result != 16u)
        kernel_test_halt("Linux syscall write: ABI test failed");
    serial_write("Linux x86_64 syscall: write (1) passed from Ring 3\n");
    uint32_t syscall_value = 0;
    if (process_read_u32(pid, PROCESS_TEST_DATA_VA + 12u, &syscall_value) != 0 ||
        syscall_value != 1u)
        kernel_test_halt("Linux syscall getppid: ABI test failed");
    if (process_read_u32(pid, PROCESS_TEST_DATA_VA + 16u, &syscall_value) != 0 ||
        syscall_value != (uint32_t)pid)
        kernel_test_halt("Linux syscall gettid: ABI test failed");
    if (process_read_u32(pid, PROCESS_TEST_DATA_VA + 20u, &syscall_value) != 0 ||
        syscall_value != 0u)
        kernel_test_halt("Linux syscall uname: ABI test failed");
    if (process_read_u32(pid, PROCESS_TEST_DATA_VA + 24u, &syscall_value) != 0 ||
        syscall_value != 0u)
        kernel_test_halt("Linux syscall getcpu: ABI test failed");
    if (process_read_u32(pid, PROCESS_TEST_DATA_VA + 28u, &syscall_value) != 0 ||
        syscall_value >= cpu_local_online_count())
        kernel_test_halt("Linux syscall getcpu: CPU result invalid");
    if (process_read_u32(pid, PROCESS_TEST_DATA_VA + 32u, &syscall_value) != 0 ||
        syscall_value != 0u)
        kernel_test_halt("Linux syscall getcpu: NUMA node result invalid");
    if (process_read_u32(pid, PROCESS_TEST_DATA_VA + 36u, &syscall_value) != 0 ||
        syscall_value != 0u)
        kernel_test_halt("Linux syscall clock_gettime: ABI test failed");
    if (process_read_u32(pid, PROCESS_TEST_DATA_VA + 0x100u, &syscall_value) != 0 ||
        syscall_value != 0x756e694cu)
        kernel_test_halt("Linux syscall uname: output structure invalid");
    serial_write("Linux x86_64 syscalls: getppid, gettid, uname, getcpu and clock_gettime passed from Ring 3\n");
    if (process_read_u32(pid, PROCESS_TEST_DATA_VA + 40u, &syscall_value) != 0 ||
        syscall_value != 3u)
        kernel_test_halt("Linux syscall open: returned descriptor invalid");
    if (process_read_u32(pid, PROCESS_TEST_DATA_VA + 44u, &syscall_value) != 0 ||
        syscall_value != 6u)
        kernel_test_halt("Linux syscall write: VFS file write failed");
    if (process_read_u32(pid, PROCESS_TEST_DATA_VA + 48u, &syscall_value) != 0 ||
        syscall_value != 0u)
        kernel_test_halt("Linux syscall lseek: VFS rewind failed");
    if (process_read_u32(pid, PROCESS_TEST_DATA_VA + 52u, &syscall_value) != 0 ||
        syscall_value != 6u)
        kernel_test_halt("Linux syscall read: VFS file read failed");
    if (process_read_u32(pid, PROCESS_TEST_DATA_VA + 56u, &syscall_value) != 0 ||
        syscall_value != 0u)
        kernel_test_halt("Linux syscall close: VFS close failed");
    if (process_read_u32(pid, PROCESS_TEST_DATA_VA + 60u, &syscall_value) != 0 ||
        syscall_value != 0u)
        kernel_test_halt("Linux syscall unlink: VFS unlink failed");
    if (process_read_u32(pid, PROCESS_TEST_DATA_VA + 0x300u, &syscall_value) != 0 ||
        syscall_value != 0x4f2d5346u)
        kernel_test_halt("Linux VFS: Ring 3 file contents mismatched");
    serial_write("Linux x86_64 VFS syscalls: open, write, lseek, read, close and unlink passed from Ring 3\n");
    int thread_exit_a = -99;
    int thread_exit_b = -99;
    if (dnl_thread_join(process_thread_a, &thread_exit_a) != 0 ||
        dnl_thread_join(process_thread_b, &thread_exit_b) != 0 ||
        thread_exit_a != 0 || thread_exit_b != 0 ||
        process_thread_counter_a != 8u || process_thread_counter_b != 8u)
        kernel_test_halt("Threads: process-owned execution/join failed");
    serial_write("Threads: two process-owned threads executed and joined\n");
    serial_write("Ring 3: user-mode execution confirmed\n");
    process_thread_hang_started = 0;
    uint64_t running_thread = 0;
    if (dnl_thread_create(pid, process_thread_worker_hang, 0,
            DNL_TASK_PRIORITY_NORMAL, &running_thread) != 0)
        kernel_test_halt("Threads: remote termination worker creation failed");
    const uint64_t hang_start = pit_get_ticks();
    while (!__atomic_load_n(&process_thread_hang_started, __ATOMIC_ACQUIRE) &&
           pit_get_ticks() - hang_start < 100u)
        (void)scheduler_sleep_ticks(1u);
    if (!__atomic_load_n(&process_thread_hang_started, __ATOMIC_ACQUIRE))
        kernel_test_halt("Threads: remote worker did not start");
    if (process_terminate(pid, 42) != 0)
        kernel_test_halt("Process: termination failed");
    if (dnl_thread_count(pid) != 0)
        kernel_test_halt("Threads: remote running thread survived process teardown");
    serial_write("Threads: remote running thread terminated during process teardown\n");
    if (process_event_object.references != 1u)
        kernel_test_halt("Process: handle table was not closed on exit");
    dnl_object_put(&process_event_object);
    if (process_event_destroyed != 1u)
        kernel_test_halt("Process: owned object was not released");
    serial_write("Process resources: per-process handles closed on exit\n");
    process_test_terminated = 1;
}


typedef struct __attribute__((packed)) {
    uint8_t ident[16];
    uint16_t type;
    uint16_t machine;
    uint32_t version;
    uint64_t entry;
    uint64_t phoff;
    uint64_t shoff;
    uint32_t flags;
    uint16_t ehsize;
    uint16_t phentsize;
    uint16_t phnum;
    uint16_t shentsize;
    uint16_t shnum;
    uint16_t shstrndx;
} process_test_elf_header_t;

typedef struct __attribute__((packed)) {
    uint32_t type;
    uint32_t flags;
    uint64_t offset;
    uint64_t vaddr;
    uint64_t paddr;
    uint64_t filesz;
    uint64_t memsz;
    uint64_t align;
} process_test_elf_phdr_t;

static uint8_t process_test_elf_image[0x2000];

static uint64_t build_process_test_elf(void) {
    for (uint32_t i = 0; i < sizeof(process_test_elf_image); ++i)
        process_test_elf_image[i] = 0;

    process_test_elf_header_t *header =
        (process_test_elf_header_t *)process_test_elf_image;
    header->ident[0] = 0x7f;
    header->ident[1] = 'E';
    header->ident[2] = 'L';
    header->ident[3] = 'F';
    header->ident[4] = 2;
    header->ident[5] = 1;
    header->ident[6] = 1;
    header->type = 2;
    header->machine = 62;
    header->version = 1;
    header->entry = DNL_USER_VIRTUAL_BASE;
    header->phoff = sizeof(*header);
    header->ehsize = sizeof(*header);
    header->phentsize = sizeof(process_test_elf_phdr_t);
    header->phnum = 2;

    process_test_elf_phdr_t *program =
        (process_test_elf_phdr_t *)(process_test_elf_image + header->phoff);
    program[0].type = 1;
    program[0].flags = DNL_ELF64_PF_R | DNL_ELF64_PF_X;
    program[0].offset = 0x1000;
    program[0].vaddr = DNL_USER_VIRTUAL_BASE;
    program[0].filesz =
        (uint64_t)(uintptr_t)dnl_user_test_end -
        (uint64_t)(uintptr_t)dnl_user_test_start;
    program[0].memsz = DNL_PAGE_SIZE;
    program[0].align = DNL_PAGE_SIZE;

    program[1].type = 1;
    program[1].flags = DNL_ELF64_PF_R | DNL_ELF64_PF_W;
    program[1].offset = 0x2000;
    program[1].vaddr = DNL_USER_VIRTUAL_BASE + DNL_PAGE_SIZE;
    program[1].filesz = 0;
    program[1].memsz = DNL_PAGE_SIZE;
    program[1].align = DNL_PAGE_SIZE;

    const uint64_t code_size = program[0].filesz;
    for (uint64_t i = 0; i < code_size; ++i)
        process_test_elf_image[0x1000 + i] = dnl_user_test_start[i];
    return sizeof(process_test_elf_image);
}

static void mtd_vfs_self_test(void) {
    /* Linux x86_64 MTD ioctl encodings from include/uapi/mtd/mtd-abi.h. */
    const uint32_t memgetinfo = 0x80204d01u;
    const uint32_t memerase = 0x40084d02u;
    const uint32_t memgetbadblock = 0x40084d0bu;
    const uint32_t memsetbadblock = 0x40084d0cu;
    int64_t fd = dnl_vfs_open(1u, "/dev/ramflash0",
                              DNL_VFS_O_RDWR, 0u);
    dnl_mtd_info_user_t info;
    dnl_mtd_erase_info_user_t erase = {0u, 4096u};
    uint8_t pattern[16], verify[16], erased[16], illegal[16];
    for (size_t i = 0; i < sizeof(pattern); ++i) {
        pattern[i] = (uint8_t)(0xa0u + i);
        illegal[i] = 0xffu;
        erased[i] = 0xffu;
    }
    if (fd < 3 ||
        dnl_vfs_ioctl(1u, (int)fd, memgetinfo, &info) != 0 ||
        info.type != DNL_MTD_TYPE_NOR || info.size != 256u * 1024u ||
        info.erasesize != 4096u || info.writesize != 1u)
        kernel_test_halt("MTD: /dev registration or MEMGETINFO failed");
    if (dnl_vfs_ioctl(1u, (int)fd, memerase, &erase) != 0 ||
        dnl_vfs_write(1u, (int)fd, pattern, sizeof(pattern)) !=
            (int64_t)sizeof(pattern) ||
        dnl_vfs_lseek(1u, (int)fd, 0, 0) != 0 ||
        dnl_vfs_read(1u, (int)fd, verify, sizeof(verify)) !=
            (int64_t)sizeof(verify))
        kernel_test_halt("MTD: character-device read/write/erase failed");
    for (size_t i = 0; i < sizeof(pattern); ++i)
        if (verify[i] != pattern[i])
            kernel_test_halt("MTD: flash data verification failed");
    if (dnl_vfs_lseek(1u, (int)fd, 0, 0) != 0 ||
        dnl_vfs_write(1u, (int)fd, illegal, sizeof(illegal)) != -5)
        kernel_test_halt("MTD: NOR 0-to-1 programming rule was not enforced");
    if (dnl_vfs_ioctl(1u, (int)fd, memerase, &erase) != 0 ||
        dnl_vfs_lseek(1u, (int)fd, 0, 0) != 0 ||
        dnl_vfs_read(1u, (int)fd, verify, sizeof(verify)) !=
            (int64_t)sizeof(verify))
        kernel_test_halt("MTD: erase/readback failed");
    for (size_t i = 0; i < sizeof(erased); ++i)
        if (verify[i] != erased[i])
            kernel_test_halt("MTD: erase did not restore 0xff");
    int64_t bad_address = 4096;
    if (dnl_vfs_ioctl(1u, (int)fd, memsetbadblock, &bad_address) != 0 ||
        dnl_vfs_ioctl(1u, (int)fd, memgetbadblock, &bad_address) != 1 ||
        erase.start != 0u)
        kernel_test_halt("MTD: bad-block ioctls failed");
    erase.start = 4096u;
    if (dnl_vfs_ioctl(1u, (int)fd, memerase, &erase) != -5)
        kernel_test_halt("MTD: erase did not reject a marked bad block");
    dnl_linux_stat_t status;
    if (dnl_vfs_fstat(1u, (int)fd, &status) != 0 ||
        (status.st_mode & 0170000u) != 0020000u ||
        dnl_vfs_stat(1u, "/dev/ramflash0", &status) != 0 ||
        (status.st_mode & 0170000u) != 0020000u ||
        dnl_vfs_close(1u, (int)fd) != 0)
        kernel_test_halt("MTD: character-device stat/close failed");
    int64_t proc_fd=dnl_vfs_open(1u,"/proc/mtd",DNL_VFS_O_RDONLY,0u);
    char proc_text[256];
    int found_name=0;
    if(proc_fd<3)kernel_test_halt("MTD: /proc/mtd was not created");
    int64_t proc_len=dnl_vfs_read(1u,(int)proc_fd,proc_text,sizeof(proc_text));
    if(proc_len<=0||dnl_vfs_close(1u,(int)proc_fd)!=0)
        kernel_test_halt("MTD: /proc/mtd could not be read");
    for(int64_t i=0;i+9<=proc_len;i++){
        static const char expected[]="ramflash0";
        size_t j=0;while(j<sizeof(expected)-1u&&proc_text[i+(int64_t)j]==expected[j])j++;
        if(j==sizeof(expected)-1u){found_name=1;break;}
    }
    if(!found_name)kernel_test_halt("MTD: /proc/mtd omitted the registered device");
    int64_t linux_mtd_fd=dnl_vfs_open(1u,"/dev/mtd0",DNL_VFS_O_RDONLY,0u);
    int64_t linux_mtd_ro_write=dnl_vfs_open(1u,"/dev/mtd0ro",DNL_VFS_O_RDWR,0u);
    if(linux_mtd_fd<3||linux_mtd_ro_write!=-13||
       dnl_vfs_close(1u,(int)linux_mtd_fd)!=0)
        kernel_test_halt("MTD: standard /dev/mtdN and read-only aliases failed");
    int64_t nand_fd=dnl_vfs_open(1u,"/dev/ramnand0",DNL_VFS_O_RDWR,0u);
    dnl_mtd_info_user_t nand_info;
    uint8_t nand_page[512],nand_readback[512],oob_write[4]={0x12,0x34,0x56,0x78},oob_read[4]={0};
    struct { uint32_t start,length; uintptr_t ptr; } oob={0u,4u,(uintptr_t)oob_write};
    for(size_t i=0;i<sizeof(nand_page);i++)nand_page[i]=(uint8_t)(i^0x5au);
    if(nand_fd<3||dnl_vfs_ioctl(1u,(int)nand_fd,0x80204d01u,&nand_info)!=0||
       nand_info.type!=DNL_MTD_TYPE_NAND||nand_info.writesize!=512u||nand_info.oobsize!=16u)
        kernel_test_halt("MTD NAND: geometry or device registration failed");
    if(dnl_vfs_write(1u,(int)nand_fd,nand_page,sizeof(nand_page))!=(int64_t)sizeof(nand_page)||
       dnl_vfs_lseek(1u,(int)nand_fd,0,0)!=0||
       dnl_vfs_read(1u,(int)nand_fd,nand_readback,sizeof(nand_readback))!=(int64_t)sizeof(nand_readback))
        kernel_test_halt("MTD NAND: page read/write failed");
    for(size_t i=0;i<sizeof(nand_page);i++)if(nand_page[i]!=nand_readback[i])
        kernel_test_halt("MTD NAND: page verification mismatch");
    if(dnl_vfs_ioctl(1u,(int)nand_fd,0xc0104d03u,&oob)!=0||oob.length!=4u)
        kernel_test_halt("MTD NAND: MEMWRITEOOB failed");
    oob.ptr=(uintptr_t)oob_read;
    if(dnl_vfs_ioctl(1u,(int)nand_fd,0xc0104d04u,&oob)!=0||oob.length!=4u)
        kernel_test_halt("MTD NAND: MEMREADOOB failed");
    for(size_t i=0;i<4;i++)if(oob_read[i]!=oob_write[i])
        kernel_test_halt("MTD NAND: OOB readback mismatch");
    int64_t nand_bad=0;
    if(dnl_vfs_ioctl(1u,(int)nand_fd,0x40084d0cu,&nand_bad)!=0||
       dnl_vfs_ioctl(1u,(int)nand_fd,0x40084d0bu,&nand_bad)!=1)
        kernel_test_halt("MTD NAND: bad-block management failed");
    if(dnl_vfs_close(1u,(int)nand_fd)!=0)
        kernel_test_halt("MTD NAND: close failed");
    dnl_mtd_device_t *nand_parent=dnl_mtd_find("ramnand0");
    if(!nand_parent||dnl_mtd_add_partition(nand_parent,"ramnand-data",32768u,32768u)!=0)
        kernel_test_halt("MTD: partition registration failed");
    int64_t part_fd=dnl_vfs_open(1u,"/dev/ramnand-data",DNL_VFS_O_RDONLY,0u);
    dnl_mtd_info_user_t part_info;
    if(part_fd<3||dnl_vfs_ioctl(1u,(int)part_fd,0x80204d01u,&part_info)!=0||
       part_info.size!=32768u||dnl_vfs_close(1u,(int)part_fd)!=0||
       dnl_mtd_del_partition("ramnand-data")!=0)
        kernel_test_halt("MTD: partition read-only view or removal failed");
    dnl_mtd_put(nand_parent);
    serial_write("MTD: NOR/NAND VFS, Linux geometry/erase/bad-block/OOB ioctls, partition views and flash semantics passed\n");
}

static void process_self_test(void) {
    process_test_terminated = 0;
    if (process_init() != 0)
        kernel_test_halt("Process: initialization failed");
    mtd_vfs_self_test();
    if (root_ext2.mounted && dnl_vfs_mount_ext2(&root_ext2) == 0) {
        serial_write("VFS: ext2 filesystem mounted for persistent file access\n");
        static const char expected_disk_text[] = "openDNX ext2 VFS test\n";
        char disk_text[sizeof(expected_disk_text)] = {0};
        dnl_linux_stat_t disk_status;
        if (dnl_vfs_stat(1, "/readme.txt", &disk_status) != 0)
            kernel_test_halt("ext2: stat before write/chmod failed");
        const uint32_t original_mode = disk_status.st_mode & 07777u;
        int64_t disk_fd = dnl_vfs_open(1, "/readme.txt", DNL_VFS_O_RDONLY, 0);
        if (disk_fd < 3 ||
            dnl_vfs_read(1, (int)disk_fd, disk_text,
                         sizeof(expected_disk_text) - 1u) !=
                (int64_t)(sizeof(expected_disk_text) - 1u))
            kernel_test_halt("ext2: VFS persistent file read failed");
        for (size_t i = 0; i < sizeof(expected_disk_text); ++i)
            if (disk_text[i] != expected_disk_text[i])
                kernel_test_halt("ext2: persistent file contents mismatch");
        if (dnl_vfs_close(1, (int)disk_fd) != 0)
            kernel_test_halt("ext2: VFS read close failed");
        if (dnl_vfs_chmod(1, "/readme.txt", original_mode ^ 0100u) != 0 ||
            dnl_vfs_stat(1, "/readme.txt", &disk_status) != 0 ||
            (disk_status.st_mode & 07777u) != (original_mode ^ 0100u))
            kernel_test_halt("ext2: persistent chmod failed");
        disk_fd = dnl_vfs_open(1, "/readme.txt", DNL_VFS_O_RDWR, 0);
        if (disk_fd < 3)
            kernel_test_halt("ext2: writable open failed");
        const char replacement = 'O';
        char verify = 0;
        if (dnl_vfs_lseek(1, (int)disk_fd, 0, 0) != 0 ||
            dnl_vfs_write(1, (int)disk_fd, &replacement, 1u) != 1 ||
            dnl_vfs_lseek(1, (int)disk_fd, 0, 0) != 0 ||
            dnl_vfs_read(1, (int)disk_fd, &verify, 1u) != 1 ||
            verify != replacement)
            kernel_test_halt("ext2: persistent in-place write/readback failed");
        const char original = expected_disk_text[0];
        if (dnl_vfs_lseek(1, (int)disk_fd, 0, 0) != 0 ||
            dnl_vfs_write(1, (int)disk_fd, &original, 1u) != 1 ||
            dnl_vfs_close(1, (int)disk_fd) != 0 ||
            dnl_vfs_chmod(1, "/readme.txt", original_mode) != 0 ||
            dnl_vfs_stat(1, "/readme.txt", &disk_status) != 0 ||
            (disk_status.st_mode & 07777u) != original_mode)
            kernel_test_halt("ext2: persistent test cleanup failed");
        /* Force the file past its first 4 KiB ext2 block. This verifies that
         * allocation updates the bitmap, inode pointers, counters, and size,
         * rather than merely overwriting an existing data block. */
        static char growth_payload[4300];
        for (size_t i = 0; i < sizeof(growth_payload); ++i)
            growth_payload[i] = (char)('A' + (i % 26u));
        disk_fd = dnl_vfs_open(1, "/readme.txt", DNL_VFS_O_RDWR, 0);
        if (disk_fd < 3)
            kernel_test_halt("ext2: growth test open failed");
        if (dnl_vfs_lseek(1, (int)disk_fd, 0, 2) !=
                (int64_t)(sizeof(expected_disk_text) - 1u) ||
            dnl_vfs_write(1, (int)disk_fd, growth_payload,
                          sizeof(growth_payload)) !=
                (int64_t)sizeof(growth_payload) ||
            dnl_vfs_fstat(1, (int)disk_fd, &disk_status) != 0 ||
            disk_status.st_size !=
                (int64_t)(sizeof(expected_disk_text) - 1u +
                          sizeof(growth_payload)) ||
            dnl_vfs_lseek(1, (int)disk_fd,
                          (int64_t)(sizeof(expected_disk_text) - 1u +
                                    sizeof(growth_payload) - 16u), 0) < 0)
            kernel_test_halt("ext2: allocated file growth failed");
        char growth_verify[16];
        if (dnl_vfs_read(1, (int)disk_fd, growth_verify,
                         sizeof(growth_verify)) !=
                (int64_t)sizeof(growth_verify))
            kernel_test_halt("ext2: grown file readback failed");
        for (size_t i = 0; i < sizeof(growth_verify); ++i)
            if (growth_verify[i] !=
                growth_payload[sizeof(growth_payload) -
                               sizeof(growth_verify) + i])
                kernel_test_halt("ext2: grown file contents mismatch");
        if (dnl_vfs_close(1, (int)disk_fd) != 0)
            kernel_test_halt("ext2: growth test close failed");
        /* Exercise O_TRUNC's block reclamation, then regrow the same file. */
        disk_fd = dnl_vfs_open(1, "/readme.txt",
                               DNL_VFS_O_WRONLY | DNL_VFS_O_TRUNC, 0);
        if (disk_fd < 3 ||
            dnl_vfs_fstat(1, (int)disk_fd, &disk_status) != 0 ||
            disk_status.st_size != 0 ||
            dnl_vfs_write(1, (int)disk_fd, growth_payload,
                          sizeof(growth_payload)) !=
                (int64_t)sizeof(growth_payload) ||
            dnl_vfs_close(1, (int)disk_fd) != 0)
            kernel_test_halt("ext2: truncate and regrow failed");
        disk_fd = dnl_vfs_open(1, "/readme.txt", DNL_VFS_O_RDONLY, 0);
        if (disk_fd < 3 ||
            dnl_vfs_fstat(1, (int)disk_fd, &disk_status) != 0 ||
            disk_status.st_size != (int64_t)sizeof(growth_payload) ||
            dnl_vfs_lseek(1, (int)disk_fd,
                          (int64_t)(sizeof(growth_payload) - 16u), 0) < 0 ||
            dnl_vfs_read(1, (int)disk_fd, growth_verify,
                         sizeof(growth_verify)) !=
                (int64_t)sizeof(growth_verify))
            kernel_test_halt("ext2: truncated file verification failed");
        for (size_t i = 0; i < sizeof(growth_verify); ++i)
            if (growth_verify[i] !=
                growth_payload[sizeof(growth_payload) -
                               sizeof(growth_verify) + i])
                kernel_test_halt("ext2: truncated file data mismatch");
        if (dnl_vfs_close(1, (int)disk_fd) != 0)
            kernel_test_halt("ext2: truncate verification close failed");
        /* The file is intentionally not removed. A later boot of the same
         * disk image must find and verify it, exercising real persistence. */
        static const char persistent_text[] =
            "openDNX ext2 persistent-file test v1\n";
        int64_t persistent_fd = dnl_vfs_open(1, "/vfs-persistent-test.txt",
            DNL_VFS_O_CREAT | DNL_VFS_O_EXCL | DNL_VFS_O_RDWR, 0644u);
        if (persistent_fd >= 3) {
            if (dnl_vfs_write(1, (int)persistent_fd, persistent_text,
                    sizeof(persistent_text) - 1u) !=
                    (int64_t)(sizeof(persistent_text) - 1u) ||
                dnl_vfs_close(1, (int)persistent_fd) != 0)
                kernel_test_halt("ext2: persistent file creation/write failed");
        } else {
            persistent_fd = dnl_vfs_open(1, "/vfs-persistent-test.txt",
                                         DNL_VFS_O_RDONLY, 0);
            char persistent_verify[sizeof(persistent_text)];
            if (persistent_fd < 3 ||
                dnl_vfs_read(1, (int)persistent_fd, persistent_verify,
                    sizeof(persistent_text) - 1u) !=
                    (int64_t)(sizeof(persistent_text) - 1u))
                kernel_test_halt("ext2: persistent file reopen failed");
            for (size_t i = 0; i < sizeof(persistent_text) - 1u; ++i)
                if (persistent_verify[i] != persistent_text[i])
                    kernel_test_halt("ext2: persistent file data mismatch");
            if (dnl_vfs_close(1, (int)persistent_fd) != 0)
                kernel_test_halt("ext2: persistent file close failed");
        }
        /* Restore the fixture so a second boot starts from identical input. */
        disk_fd = dnl_vfs_open(1, "/readme.txt",
            DNL_VFS_O_WRONLY | DNL_VFS_O_TRUNC, 0);
        if (disk_fd < 3 ||
            dnl_vfs_write(1, (int)disk_fd, expected_disk_text,
                          sizeof(expected_disk_text) - 1u) !=
                (int64_t)(sizeof(expected_disk_text) - 1u) ||
            dnl_vfs_close(1, (int)disk_fd) != 0 ||
            dnl_vfs_chmod(1, "/readme.txt", original_mode) != 0)
            kernel_test_halt("ext2: fixture restoration failed");
        int64_t unlink_fd = dnl_vfs_open(1, "/vfs-unlink-test.txt",
            DNL_VFS_O_CREAT | DNL_VFS_O_EXCL | DNL_VFS_O_WRONLY, 0600u);
        if (unlink_fd < 3 ||
            dnl_vfs_write(1, (int)unlink_fd, "temporary", 9u) != 9 ||
            dnl_vfs_close(1, (int)unlink_fd) != 0 ||
            dnl_vfs_unlink(1, "/vfs-unlink-test.txt") != 0 ||
            dnl_vfs_stat(1, "/vfs-unlink-test.txt", &disk_status) != -2)
            kernel_test_halt("ext2: unlink and inode reclamation failed");
        if (dnl_vfs_mkdir(1, "/vfs-dir-test", 0755u) != 0 ||
            dnl_vfs_stat(1, "/vfs-dir-test", &disk_status) != 0 ||
            (disk_status.st_mode & 0170000u) != 0040000u ||
            dnl_vfs_mkdir(1, "/vfs-dir-test/child", 0700u) != 0 ||
            dnl_vfs_rmdir(1, "/vfs-dir-test/child") != 0 ||
            dnl_vfs_rmdir(1, "/vfs-dir-test") != 0)
            kernel_test_halt("ext2: mkdir/rmdir directory mutation failed");
        /* Verify ext2 ownership is persisted and enforced, not just cached
         * in a VFS file description. */
        if (dnl_vfs_mkdir(1, "/vfs-owner-dir", 0777u) != 0 ||
            dnl_vfs_chmod(1, "/vfs-owner-dir", 0777u) != 0)
            kernel_test_halt("ext2: owner test mkdir/chmod failed");
        if (dnl_vfs_process_set_credentials(1, 1000u, 1000u) != 0)
            kernel_test_halt("ext2: owner test credential switch failed");
        int64_t owned_fd = dnl_vfs_open(1, "/vfs-owner-dir/owned.txt",
            DNL_VFS_O_CREAT | DNL_VFS_O_EXCL | DNL_VFS_O_RDWR, 0600u);
        if (owned_fd < 3) {
            serial_write("ext2: owner test open returned ");
            serial_u64((uint64_t)(-owned_fd)); serial_write("\n");
            kernel_test_halt("ext2: owner test file creation failed");
        }
        if (dnl_vfs_fstat(1, (int)owned_fd, &disk_status) != 0 ||
            disk_status.st_uid != 1000u ||
            (disk_status.st_mode & 07777u) != 0600u)
            kernel_test_halt("ext2: owner test stat metadata failed");
        if (dnl_vfs_fchmod(1, (int)owned_fd, 0640u) != 0)
            kernel_test_halt("ext2: owner test chmod by owner failed");
        if (dnl_vfs_process_set_credentials(1, 1001u, 1001u) != 0)
            kernel_test_halt("ext2: owner test second credential switch failed");
        if (dnl_vfs_fchmod(1, (int)owned_fd, 0600u) != -1)
            kernel_test_halt("ext2: non-owner chmod was not denied");
        if (dnl_vfs_open(1, "/vfs-owner-dir/owned.txt",
                         DNL_VFS_O_RDONLY, 0u) != -13)
            kernel_test_halt("ext2: non-owner read was not denied");
        if (dnl_vfs_process_set_credentials(1, 1000u, 1000u) != 0 ||
            dnl_vfs_close(1, (int)owned_fd) != 0 ||
            dnl_vfs_unlink(1, "/vfs-owner-dir/owned.txt") != 0 ||
            dnl_vfs_process_set_credentials(1, 0u, 0u) != 0 ||
            dnl_vfs_rmdir(1, "/vfs-owner-dir") != 0)
            kernel_test_halt("ext2: ownership test cleanup failed");
        serial_write("[ext2] VFS file creation + reboot-persistence sentinel passed\n");
        serial_write("[ext2] VFS allocated file growth + chmod smoke test passed\n");
    }
    const int vfs_test_result = dnl_vfs_self_test();
    if (vfs_test_result != 0) {
        serial_write("VFS: RAM filesystem self-test stage failed: ");
        serial_u64((uint64_t)(-vfs_test_result));
        serial_write("\n");
        kernel_test_halt("VFS: RAM filesystem self-test failed");
    }
    serial_write("VFS: RAM filesystem create/read/write/seek/stat/directory/unlink tests passed\n");

    const uint64_t image_size = build_process_test_elf();
    process_test_elf_header_t *header =
        (process_test_elf_header_t *)process_test_elf_image;
    process_test_elf_phdr_t *program =
        (process_test_elf_phdr_t *)(process_test_elf_image + header->phoff);

    const uint8_t saved_magic = process_test_elf_image[0];
    process_test_elf_image[0] = 0;
    uint64_t invalid_pid = 0;
    if (elf64_load_process(DNL_PROCESS_KERNEL_PID, process_test_elf_image,
            image_size, DNL_TASK_PRIORITY_NORMAL, &invalid_pid) == 0)
        kernel_test_halt("ELF: malformed magic was accepted");
    process_test_elf_image[0] = saved_magic;

    const uint32_t saved_flags = program[0].flags;
    program[0].flags = DNL_ELF64_PF_R | DNL_ELF64_PF_W | DNL_ELF64_PF_X;
    if (elf64_load_process(DNL_PROCESS_KERNEL_PID, process_test_elf_image,
            image_size, DNL_TASK_PRIORITY_NORMAL, &invalid_pid) == 0)
        kernel_test_halt("ELF: writable executable segment was accepted");
    program[0].flags = saved_flags;

    if (elf64_load_process(0, process_test_elf_image, image_size,
            DNL_TASK_PRIORITY_NORMAL, &invalid_pid) == 0)
        kernel_test_halt("ELF: parentless process was accepted");

    uint64_t pid = 0;
    if (elf64_load_process(DNL_PROCESS_KERNEL_PID, process_test_elf_image,
            image_size, DNL_TASK_PRIORITY_NORMAL, &pid) != 0)
        kernel_test_halt("ELF: validated executable load failed");

    serial_write("ELF64: headers, PT_LOAD, BSS, W^X and stack setup passed\n");
    process_thread_counter_a = 0;
    process_thread_counter_b = 0;
    if (dnl_thread_create(pid, process_thread_worker_a, 0,
            DNL_TASK_PRIORITY_NORMAL, &process_thread_a) != 0 ||
        dnl_thread_create(pid, process_thread_worker_b, 0,
            DNL_TASK_PRIORITY_NORMAL, &process_thread_b) != 0)
        kernel_test_halt("Threads: process-owned thread creation failed");

    dnl_handle_table_t *process_handles = process_get_handle_table(pid);
    uint32_t process_event_handle = 0;
    process_event_destroyed = 0;
    dnl_object_init(&process_event_object, DNL_OBJECT_EVENT,
                    process_event_destroy);
    if (!process_handles || dnl_handle_install(process_handles,
            &process_event_object,
            DNL_OBJECT_RIGHT_WAIT | DNL_OBJECT_RIGHT_DUP,
            &process_event_handle) != 0)
        kernel_test_halt("Process: per-process handle installation failed");
    dnl_kernel_object_t *process_event_ref = dnl_handle_lookup_ref(
        process_handles, process_event_handle, DNL_OBJECT_EVENT,
        DNL_OBJECT_RIGHT_WAIT);
    if (!process_event_ref)
        kernel_test_halt("Process: per-process handle lookup failed");
    dnl_object_put(process_event_ref);
    if (scheduler_create_task(process_test_controller, (void *)(uintptr_t)pid,
            DNL_TASK_PRIORITY_NORMAL, 1ull) < 0)
        kernel_test_halt("Process: controller task creation failed");

    __asm__ volatile("sti" ::: "memory");
    int exit_status = 0;
    int wait_result;
    do {
        wait_result = process_wait(DNL_PROCESS_KERNEL_PID, pid, &exit_status);
        if (wait_result == DNL_PROCESS_WAIT_RUNNING)
            __asm__ volatile("hlt" ::: "memory");
    } while (wait_result == DNL_PROCESS_WAIT_RUNNING);

    if (wait_result != 0 || exit_status != 42)
        kernel_test_halt("Process: parent wait/exit status failed");
    int stale_status = 0;
    if (process_wait(DNL_PROCESS_KERNEL_PID, pid, &stale_status) == 0)
        kernel_test_halt("Process: exited child record was not reaped");

    while (scheduler_completed_count() < 8u)
        __asm__ volatile("hlt" ::: "memory");
    while (scheduler_reaped_count() < scheduler_task_count())
        __asm__ volatile("hlt" ::: "memory");
    if (!process_test_terminated)
        kernel_test_halt("Process: controller did not finish termination");

    serial_write("Process: parent/child wait and reaping passed\n");
}

static volatile uint64_t scheduler_test_a;
static volatile uint64_t scheduler_test_b;
static volatile uint64_t wait_queue_test_woke;
static uint64_t scheduler_kill_victim_id;
static volatile uint64_t scheduler_kill_test_passed;
static dnl_wait_queue_t scheduler_test_waiters;
static dnl_mutex_t scheduler_test_mutex;

static void scheduler_test_worker(void *argument) {
    volatile uint64_t *counter = (volatile uint64_t *)argument;
    for (uint32_t i = 0; i < 5; ++i) {
        mutex_lock(&scheduler_test_mutex);
        ++(*counter);
        /* Hold the sleepable mutex across a block to exercise contention. */
        (void)scheduler_sleep_ticks(1u);
        mutex_unlock(&scheduler_test_mutex);
    }
}

static void scheduler_waiter_test(void *argument) {
    (void)argument;
    if (wait_queue_sleep(&scheduler_test_waiters) == 0)
        wait_queue_test_woke = 1;
}

static void scheduler_waker_test(void *argument) {
    (void)argument;
    (void)scheduler_sleep_ticks(5u);
    (void)wait_queue_wake_one(&scheduler_test_waiters);
}

static void scheduler_kill_victim(void *argument) {
    (void)argument;
    (void)scheduler_sleep_ticks(10000u);
    kernel_test_halt("Scheduler: terminated task resumed");
}

static void scheduler_kill_controller(void *argument) {
    (void)argument;
    (void)scheduler_sleep_ticks(3u);
    if (scheduler_terminate_task(scheduler_kill_victim_id) != 0)
        kernel_test_halt("Scheduler: explicit task termination failed");
    scheduler_kill_test_passed = 1;
}

static void scheduler_self_test(void) {
    scheduler_test_a = 0;
    scheduler_test_b = 0;
    wait_queue_test_woke = 0;
    scheduler_kill_victim_id = 0;
    scheduler_kill_test_passed = 0;
    scheduler_init();
    wait_queue_init(&scheduler_test_waiters);
    mutex_init(&scheduler_test_mutex);
    if (scheduler_create_task(scheduler_test_worker, (void *)&scheduler_test_a,
                              DNL_TASK_PRIORITY_NORMAL, 1ull) < 0)
        kernel_test_halt("Scheduler: first task creation failed");
    if (scheduler_create_task(scheduler_test_worker, (void *)&scheduler_test_b,
                              DNL_TASK_PRIORITY_NORMAL, 1ull) < 0)
        kernel_test_halt("Scheduler: second task creation failed");
    if (scheduler_create_task(scheduler_waiter_test, 0,
                              DNL_TASK_PRIORITY_NORMAL, 1ull) < 0)
        kernel_test_halt("Scheduler: waiter creation failed");
    if (scheduler_create_task(scheduler_waker_test, 0,
                              DNL_TASK_PRIORITY_NORMAL, 1ull) < 0)
        kernel_test_halt("Scheduler: waker creation failed");
    const int victim_id = scheduler_create_task(scheduler_kill_victim, 0,
                              DNL_TASK_PRIORITY_NORMAL, 1ull);
    if (victim_id < 0)
        kernel_test_halt("Scheduler: termination victim creation failed");
    scheduler_kill_victim_id = (uint64_t)victim_id;
    if (scheduler_create_task(scheduler_kill_controller, 0,
                              DNL_TASK_PRIORITY_NORMAL, 1ull) < 0)
        kernel_test_halt("Scheduler: termination controller creation failed");
}

static void gpu_scheduler_self_test(void) {
    const dnl_gpu_job_t low = { .job_id = 1, .command_buffer = 0x1000,
                                .command_size = 16, .priority = 1 };
    const dnl_gpu_job_t high = { .job_id = 2, .command_buffer = 0x2000,
                                 .command_size = 16, .priority = 7 };
    dnl_gpu_job_t selected;
    gpu_scheduler_init();
    if (gpu_scheduler_submit(&low) != 0 ||
        gpu_scheduler_submit(&high) != 0 ||
        gpu_scheduler_take(&selected) != 0 || selected.job_id != high.job_id ||
        gpu_scheduler_complete(selected.job_id) != 0 ||
        gpu_scheduler_take(&selected) != 0 || selected.job_id != low.job_id ||
        gpu_scheduler_complete(selected.job_id) != 0)
        kernel_test_halt("GPU scheduler: priority queue test failed");
}

static volatile uint64_t smp_test_completed;
static volatile uint64_t smp_cpu_hits[DNL_MAX_CPUS];

static void smp_test_worker(void *argument) {
    (void)argument;
    const uint32_t cpu = scheduler_current_cpu_id();
    if (cpu < DNL_MAX_CPUS)
        __atomic_add_fetch(&smp_cpu_hits[cpu], 1u, __ATOMIC_RELAXED);
    __atomic_add_fetch(&smp_test_completed, 1u, __ATOMIC_RELEASE);
}

static void smp_scheduler_self_test(void) {
    const uint64_t mask = cpu_local_online_mask();
    const uint32_t count = cpu_local_online_count();
    if (count < 2u) {
        serial_write("SMP scheduler: skipped (only one CPU online)\n");
        return;
    }
    smp_test_completed = 0;
    for (uint32_t cpu = 0; cpu < DNL_MAX_CPUS; ++cpu)
        smp_cpu_hits[cpu] = 0;
    for (uint32_t i = 0; i < count; ++i)
        if (scheduler_create_task(smp_test_worker, 0,
                DNL_TASK_PRIORITY_NORMAL, mask) < 0)
            kernel_test_halt("SMP scheduler: task creation failed");

    const uint64_t start = pit_get_ticks();
    while (__atomic_load_n(&smp_test_completed, __ATOMIC_ACQUIRE) < count &&
           pit_get_ticks() - start < 1000u)
        __asm__ volatile("hlt");
    if (__atomic_load_n(&smp_test_completed, __ATOMIC_ACQUIRE) != count)
        kernel_test_halt("SMP scheduler: tasks did not complete");
    for (uint32_t cpu = 0; cpu < DNL_MAX_CPUS; ++cpu)
        if ((mask & (1ull << cpu)) &&
            __atomic_load_n(&smp_cpu_hits[cpu], __ATOMIC_ACQUIRE) == 0)
            kernel_test_halt("SMP scheduler: an online CPU did not execute work");

    while (scheduler_reaped_count() < scheduler_task_count())
        __asm__ volatile("hlt");
    serial_write("SMP scheduler: parallel task execution on every online CPU passed\n");
}


#define SMP_TLB_TEST_VA 0x0000004000000000ull
#define SMP_TEST_TIMEOUT_TICKS 1000u

static void smp_wait_for_reap(void);
static volatile uint64_t smp_migration_hits[DNL_MAX_CPUS];
static volatile uint64_t smp_migration_done;
static volatile uint64_t smp_migration_release;

static void smp_migration_worker(void *argument) {
    (void)argument;
    const uint32_t cpu = scheduler_current_cpu_id();
    if (cpu < DNL_MAX_CPUS)
        __atomic_add_fetch(&smp_migration_hits[cpu], 1u, __ATOMIC_RELAXED);
    while (!__atomic_load_n(&smp_migration_release, __ATOMIC_ACQUIRE))
        __asm__ volatile("pause");
    __atomic_add_fetch(&smp_migration_done, 1u, __ATOMIC_RELEASE);
}

static void smp_migration_self_test(void) {
    const uint64_t mask = cpu_local_online_mask();
    const uint32_t count = cpu_local_online_count();
    if (count < 2u)
        return;
    for (uint32_t cpu = 0; cpu < DNL_MAX_CPUS; ++cpu)
        smp_migration_hits[cpu] = 0;
    smp_migration_done = 0;
    smp_migration_release = 0;

    uint64_t flags;
    __asm__ volatile("pushfq; popq %0; cli" : "=r"(flags) : : "memory");
    for (uint32_t i = 0; i < count; ++i) {
        const int id = scheduler_create_task(smp_migration_worker, 0,
            DNL_TASK_PRIORITY_NORMAL, 1ull);
        if (id < 0 || scheduler_set_affinity((uint64_t)id, mask) != 0) {
            if (flags & (1ull << 9))
                __asm__ volatile("sti" ::: "memory");
            kernel_test_halt("SMP migration: task affinity update failed");
        }
    }
    __atomic_store_n(&smp_migration_release, 1u, __ATOMIC_RELEASE);
    if (flags & (1ull << 9))
        __asm__ volatile("sti" ::: "memory");

    const uint64_t start = pit_get_ticks();
    while (__atomic_load_n(&smp_migration_done, __ATOMIC_ACQUIRE) < count &&
           pit_get_ticks() - start < SMP_TEST_TIMEOUT_TICKS)
        __asm__ volatile("hlt");
    if (__atomic_load_n(&smp_migration_done, __ATOMIC_ACQUIRE) != count)
        kernel_test_halt("SMP migration: migrated tasks did not finish");
    for (uint32_t cpu = 0; cpu < DNL_MAX_CPUS; ++cpu)
        if ((mask & (1ull << cpu)) &&
            __atomic_load_n(&smp_migration_hits[cpu], __ATOMIC_ACQUIRE) == 0)
            kernel_test_halt("SMP migration: a CPU received no migrated work");
    smp_wait_for_reap();
    serial_write("SMP migration: affinity changes and CPU load balancing passed\n");
}

static volatile uint64_t smp_tlb_ready_mask;
static volatile uint64_t smp_tlb_done;
static volatile uint64_t smp_tlb_release;
static volatile uint64_t smp_tlb_errors;
static uint64_t smp_tlb_old_value;
static uint64_t smp_tlb_new_value;

static void smp_tlb_worker(void *argument) {
    (void)argument;
    const uint32_t cpu = scheduler_current_cpu_id();
    const volatile uint64_t *slot =
        (const volatile uint64_t *)(uintptr_t)SMP_TLB_TEST_VA;
    if (*slot != smp_tlb_old_value)
        __atomic_add_fetch(&smp_tlb_errors, 1u, __ATOMIC_RELAXED);
    if (cpu < DNL_MAX_CPUS)
        __atomic_fetch_or(&smp_tlb_ready_mask, 1ull << cpu, __ATOMIC_RELEASE);
    while (!__atomic_load_n(&smp_tlb_release, __ATOMIC_ACQUIRE))
        __asm__ volatile("pause");
    if (*slot != smp_tlb_new_value)
        __atomic_add_fetch(&smp_tlb_errors, 1u, __ATOMIC_RELAXED);
    __atomic_add_fetch(&smp_tlb_done, 1u, __ATOMIC_RELEASE);
}

static void smp_wait_for_reap(void) {
    const uint64_t start = pit_get_ticks();
    while (scheduler_reaped_count() < scheduler_task_count() &&
           pit_get_ticks() - start < SMP_TEST_TIMEOUT_TICKS)
        __asm__ volatile("hlt");
    if (scheduler_reaped_count() < scheduler_task_count())
        kernel_test_halt("SMP: terminated task reclamation timed out");
}

static void smp_tlb_self_test(void) {
    const uint64_t online = cpu_local_online_mask();
    const uint64_t ap_mask = online & ~1ull;
    uint32_t ap_count = 0;
    for (uint32_t cpu = 1; cpu < DNL_MAX_CPUS; ++cpu)
        if (ap_mask & (1ull << cpu))
            ++ap_count;
    if (!ap_count)
        return;

    const uint64_t old_page = pmm_alloc_page();
    const uint64_t new_page = pmm_alloc_page();
    if (!old_page || !new_page)
        kernel_test_halt("SMP TLB: physical page allocation failed");
    *(volatile uint64_t *)(uintptr_t)old_page = 0x1122334455667788ull;
    *(volatile uint64_t *)(uintptr_t)new_page = 0x8877665544332211ull;
    smp_tlb_old_value = 0x1122334455667788ull;
    smp_tlb_new_value = 0x8877665544332211ull;
    if (vmm_map_page(SMP_TLB_TEST_VA, old_page,
                     DNL_VM_PRESENT | DNL_VM_WRITABLE) != 0)
        kernel_test_halt("SMP TLB: initial mapping failed");

    smp_tlb_ready_mask = 0;
    smp_tlb_done = 0;
    smp_tlb_release = 0;
    smp_tlb_errors = 0;
    for (uint32_t i = 0; i < ap_count; ++i)
        if (scheduler_create_task(smp_tlb_worker, 0,
                DNL_TASK_PRIORITY_NORMAL, ap_mask) < 0)
            kernel_test_halt("SMP TLB: worker creation failed");

    const uint64_t start = pit_get_ticks();
    while ((__atomic_load_n(&smp_tlb_ready_mask, __ATOMIC_ACQUIRE) & ap_mask)
               != ap_mask &&
           pit_get_ticks() - start < SMP_TEST_TIMEOUT_TICKS)
        __asm__ volatile("hlt");
    if ((__atomic_load_n(&smp_tlb_ready_mask, __ATOMIC_ACQUIRE) & ap_mask)
            != ap_mask)
        kernel_test_halt("SMP TLB: AP workers did not prime their TLBs");

    if (vmm_unmap_page(SMP_TLB_TEST_VA) != 0 ||
        vmm_map_page(SMP_TLB_TEST_VA, new_page,
                     DNL_VM_PRESENT | DNL_VM_WRITABLE) != 0)
        kernel_test_halt("SMP TLB: remote invalidation failed");
    __atomic_store_n(&smp_tlb_release, 1u, __ATOMIC_RELEASE);

    const uint64_t done_start = pit_get_ticks();
    while (__atomic_load_n(&smp_tlb_done, __ATOMIC_ACQUIRE) < ap_count &&
           pit_get_ticks() - done_start < SMP_TEST_TIMEOUT_TICKS)
        __asm__ volatile("hlt");
    if (__atomic_load_n(&smp_tlb_done, __ATOMIC_ACQUIRE) != ap_count ||
        __atomic_load_n(&smp_tlb_errors, __ATOMIC_ACQUIRE) != 0)
        kernel_test_halt("SMP TLB: stale translation survived shootdown");
    if (vmm_unmap_page(SMP_TLB_TEST_VA) != 0)
        kernel_test_halt("SMP TLB: final unmap failed");
    (void)pmm_free_page(old_page);
    (void)pmm_free_page(new_page);
    smp_wait_for_reap();
    serial_write("SMP TLB shootdown: all APs invalidated stale translations\n");
}

#define SMP_ALLOCATOR_BATCH 8u
static volatile uint32_t smp_allocator_arrived;
static volatile uint32_t smp_allocator_validated;
static volatile uint32_t smp_allocator_done;
static volatile uint32_t smp_allocator_errors;
static uint64_t smp_allocator_pages[DNL_MAX_CPUS][SMP_ALLOCATOR_BATCH];
static uint8_t *smp_heap_blocks[DNL_MAX_CPUS][SMP_ALLOCATOR_BATCH];

static void smp_allocator_worker(void *argument) {
    (void)argument;
    const uint32_t cpu = scheduler_current_cpu_id();
    if (cpu >= DNL_MAX_CPUS) {
        __atomic_add_fetch(&smp_allocator_errors, 1u, __ATOMIC_RELAXED);
        __atomic_add_fetch(&smp_allocator_arrived, 1u, __ATOMIC_RELEASE);
        __atomic_add_fetch(&smp_allocator_validated, 1u, __ATOMIC_RELEASE);
        __atomic_add_fetch(&smp_allocator_done, 1u, __ATOMIC_RELEASE);
        return;
    }

    for (uint32_t i = 0; i < SMP_ALLOCATOR_BATCH; ++i) {
        const uint64_t page = pmm_alloc_page();
        smp_allocator_pages[cpu][i] = page;
        if (!page) {
            __atomic_add_fetch(&smp_allocator_errors, 1u, __ATOMIC_RELAXED);
            continue;
        }
        *(volatile uint64_t *)(uintptr_t)page =
            0x534d500000000000ull | ((uint64_t)cpu << 8) | i;
    }
    for (uint32_t i = 0; i < SMP_ALLOCATOR_BATCH; ++i) {
        void *block = kmalloc(64u);
        smp_heap_blocks[cpu][i] = (uint8_t *)block;
        if (!block) {
            __atomic_add_fetch(&smp_allocator_errors, 1u, __ATOMIC_RELAXED);
            continue;
        }
        for (uint32_t b = 0; b < 64u; ++b)
            smp_heap_blocks[cpu][i][b] = (uint8_t)(cpu ^ i ^ b);
    }

    __atomic_add_fetch(&smp_allocator_arrived, 1u, __ATOMIC_RELEASE);
    const uint32_t total = cpu_local_online_count();
    while (__atomic_load_n(&smp_allocator_arrived, __ATOMIC_ACQUIRE) < total)
        __asm__ volatile("pause");

    const uint64_t online = cpu_local_online_mask();
    for (uint32_t other = 0; other < DNL_MAX_CPUS; ++other) {
        if (!(online & (1ull << other)))
            continue;
        for (uint32_t i = 0; i < SMP_ALLOCATOR_BATCH; ++i) {
            const uint64_t page = smp_allocator_pages[cpu][i];
            const uint8_t *block = smp_heap_blocks[cpu][i];
            for (uint32_t j = 0; j < SMP_ALLOCATOR_BATCH; ++j) {
                const uint64_t other_page = smp_allocator_pages[other][j];
                const uint8_t *other_block = smp_heap_blocks[other][j];
                if (page && other_page &&
                    (other > cpu || (other == cpu && j > i)) &&
                    page == other_page)
                    __atomic_add_fetch(&smp_allocator_errors, 1u,
                                       __ATOMIC_RELAXED);
                if (block && other_block &&
                    (other > cpu || (other == cpu && j > i))) {
                    const uintptr_t a = (uintptr_t)block;
                    const uintptr_t b = (uintptr_t)other_block;
                    if (a < b + 64u && b < a + 64u)
                        __atomic_add_fetch(&smp_allocator_errors, 1u,
                                           __ATOMIC_RELAXED);
                }
            }
            if (block)
                for (uint32_t b = 0; b < 64u; ++b)
                    if (block[b] != (uint8_t)(cpu ^ i ^ b))
                        __atomic_add_fetch(&smp_allocator_errors, 1u,
                                           __ATOMIC_RELAXED);
        }
    }

    __atomic_add_fetch(&smp_allocator_validated, 1u, __ATOMIC_RELEASE);
    while (__atomic_load_n(&smp_allocator_validated, __ATOMIC_ACQUIRE) < total)
        __asm__ volatile("pause");

    for (uint32_t i = 0; i < SMP_ALLOCATOR_BATCH; ++i) {
        if (smp_allocator_pages[cpu][i] &&
            pmm_free_page(smp_allocator_pages[cpu][i]) != 0)
            __atomic_add_fetch(&smp_allocator_errors, 1u, __ATOMIC_RELAXED);
        if (smp_heap_blocks[cpu][i] && kfree(smp_heap_blocks[cpu][i]) != 0)
            __atomic_add_fetch(&smp_allocator_errors, 1u, __ATOMIC_RELAXED);
    }
    __atomic_add_fetch(&smp_allocator_done, 1u, __ATOMIC_RELEASE);
}

static void smp_memory_self_test(void) {
    const uint64_t online = cpu_local_online_mask();
    const uint32_t count = cpu_local_online_count();
    smp_allocator_arrived = 0;
    smp_allocator_validated = 0;
    smp_allocator_done = 0;
    smp_allocator_errors = 0;
    for (uint32_t cpu = 0; cpu < DNL_MAX_CPUS; ++cpu)
        for (uint32_t i = 0; i < SMP_ALLOCATOR_BATCH; ++i) {
            smp_allocator_pages[cpu][i] = 0;
            smp_heap_blocks[cpu][i] = 0;
        }

    for (uint32_t cpu = 0; cpu < DNL_MAX_CPUS; ++cpu)
        if ((online & (1ull << cpu)) &&
            scheduler_create_task(smp_allocator_worker, 0,
                DNL_TASK_PRIORITY_NORMAL, 1ull << cpu) < 0)
            kernel_test_halt("SMP memory: allocator worker creation failed");

    const uint64_t start = pit_get_ticks();
    while (__atomic_load_n(&smp_allocator_done, __ATOMIC_ACQUIRE) < count &&
           pit_get_ticks() - start < SMP_TEST_TIMEOUT_TICKS)
        __asm__ volatile("hlt");
    if (__atomic_load_n(&smp_allocator_done, __ATOMIC_ACQUIRE) != count ||
        __atomic_load_n(&smp_allocator_errors, __ATOMIC_ACQUIRE) != 0)
        kernel_test_halt("SMP memory: concurrent PMM/heap allocation failed");
    smp_wait_for_reap();
    serial_write("SMP memory: concurrent physical-page and heap allocation/free passed\n");
}

static dnl_mutex_t smp_mutex_test_lock;
static volatile uint64_t smp_mutex_test_counter;
static volatile uint64_t smp_mutex_test_done;
static void smp_mutex_test_worker(void *argument) {
    (void)argument;
    for (uint32_t i = 0; i < 128u; ++i) {
        mutex_lock(&smp_mutex_test_lock);
        ++smp_mutex_test_counter;
        mutex_unlock(&smp_mutex_test_lock);
    }
    __atomic_add_fetch(&smp_mutex_test_done, 1u, __ATOMIC_RELEASE);
}

static dnl_port_t smp_port_test;
static volatile uint32_t smp_port_test_done;
static volatile uint32_t smp_port_test_ok;
static void smp_port_test_receiver(void *argument) {
    (void)argument;
    dnl_message_t message = {0};
    if (dnl_port_receive(&smp_port_test, &message) == 0 &&
        message.type == 0x77u && message.length == 4u &&
        message.data[0] == 'S' && message.data[3] == 'P')
        __atomic_store_n(&smp_port_test_ok, 1u, __ATOMIC_RELEASE);
    __atomic_store_n(&smp_port_test_done, 1u, __ATOMIC_RELEASE);
}

static dnl_event_t smp_event_test;
static volatile uint32_t smp_event_test_done;
static void smp_event_test_waiter(void *argument) {
    (void)argument;
    if (dnl_event_wait(&smp_event_test) == 0)
        __atomic_store_n(&smp_event_test_done, 1u, __ATOMIC_RELEASE);
}

static dnl_timer_t smp_timer_test;
static volatile uint32_t smp_timer_test_done;
static void smp_timer_test_waiter(void *argument) {
    (void)argument;
    if (dnl_timer_wait(&smp_timer_test) == 0)
        __atomic_store_n(&smp_timer_test_done, 1u, __ATOMIC_RELEASE);
}

static uint32_t smp_wait_queue_count(dnl_wait_queue_t *queue) {
    const uint64_t flags = dnl_spin_lock_irqsave(&queue->lock);
    const uint32_t count = queue->count;
    dnl_spin_unlock_irqrestore(&queue->lock, flags);
    return count;
}

static void smp_resource_self_test(void) {
    const uint64_t mask = cpu_local_online_mask();
    const uint32_t cpu_count = cpu_local_online_count();

    mutex_init(&smp_mutex_test_lock);
    smp_mutex_test_counter = 0;
    smp_mutex_test_done = 0;
    for (uint32_t i = 0; i < cpu_count; ++i)
        if (scheduler_create_task(smp_mutex_test_worker, 0,
                DNL_TASK_PRIORITY_NORMAL, mask) < 0)
            kernel_test_halt("SMP mutex: worker creation failed");
    uint64_t start = pit_get_ticks();
    while (__atomic_load_n(&smp_mutex_test_done, __ATOMIC_ACQUIRE) < cpu_count &&
           pit_get_ticks() - start < SMP_TEST_TIMEOUT_TICKS)
        __asm__ volatile("hlt");
    if (__atomic_load_n(&smp_mutex_test_done, __ATOMIC_ACQUIRE) != cpu_count ||
        smp_mutex_test_counter != (uint64_t)cpu_count * 128u)
        kernel_test_halt("SMP mutex: cross-CPU serialization failed");
    smp_wait_for_reap();

    dnl_port_init(&smp_port_test);
    smp_port_test_done = smp_port_test_ok = 0;
    if (scheduler_create_task(smp_port_test_receiver, 0,
            DNL_TASK_PRIORITY_NORMAL, mask) < 0)
        kernel_test_halt("SMP port: receiver creation failed");
    start = pit_get_ticks();
    while (!smp_wait_queue_count(&smp_port_test.receivers) &&
           !__atomic_load_n(&smp_port_test_done, __ATOMIC_ACQUIRE) &&
           pit_get_ticks() - start < SMP_TEST_TIMEOUT_TICKS)
        __asm__ volatile("hlt");
    dnl_message_t message = { .type = 0x77u, .length = 4u,
                              .data = { 'S', 'M', 'P', 'P' } };
    if (dnl_port_send(&smp_port_test, &message) != 0)
        kernel_test_halt("SMP port: send/wake failed");
    start = pit_get_ticks();
    while (!__atomic_load_n(&smp_port_test_done, __ATOMIC_ACQUIRE) &&
           pit_get_ticks() - start < SMP_TEST_TIMEOUT_TICKS)
        __asm__ volatile("hlt");
    if (!__atomic_load_n(&smp_port_test_ok, __ATOMIC_ACQUIRE))
        kernel_test_halt("SMP port: blocked receiver did not wake");
    dnl_object_put(&smp_port_test.object);
    smp_wait_for_reap();

    dnl_event_init(&smp_event_test, 0, 0);
    smp_event_test_done = 0;
    if (scheduler_create_task(smp_event_test_waiter, 0,
            DNL_TASK_PRIORITY_NORMAL, mask) < 0)
        kernel_test_halt("SMP event: waiter creation failed");
    start = pit_get_ticks();
    while (!smp_wait_queue_count(&smp_event_test.waiters) &&
           !__atomic_load_n(&smp_event_test_done, __ATOMIC_ACQUIRE) &&
           pit_get_ticks() - start < SMP_TEST_TIMEOUT_TICKS)
        __asm__ volatile("hlt");
    if (dnl_event_signal(&smp_event_test) != 0)
        kernel_test_halt("SMP event: signal failed");
    start = pit_get_ticks();
    while (!__atomic_load_n(&smp_event_test_done, __ATOMIC_ACQUIRE) &&
           pit_get_ticks() - start < SMP_TEST_TIMEOUT_TICKS)
        __asm__ volatile("hlt");
    if (!__atomic_load_n(&smp_event_test_done, __ATOMIC_ACQUIRE))
        kernel_test_halt("SMP event: blocked waiter did not wake");
    dnl_object_put(&smp_event_test.object);
    smp_wait_for_reap();

    if (dnl_timer_init(&smp_timer_test) != 0 ||
        dnl_timer_arm(&smp_timer_test, 50u) != 0)
        kernel_test_halt("SMP timer: initialization failed");
    smp_timer_test_done = 0;
    if (scheduler_create_task(smp_timer_test_waiter, 0,
            DNL_TASK_PRIORITY_NORMAL, mask) < 0)
        kernel_test_halt("SMP timer: waiter creation failed");
    start = pit_get_ticks();
    while (!smp_wait_queue_count(&smp_timer_test.waiters) &&
           !__atomic_load_n(&smp_timer_test_done, __ATOMIC_ACQUIRE) &&
           pit_get_ticks() - start < SMP_TEST_TIMEOUT_TICKS)
        __asm__ volatile("hlt");
    start = pit_get_ticks();
    while (!__atomic_load_n(&smp_timer_test_done, __ATOMIC_ACQUIRE) &&
           pit_get_ticks() - start < SMP_TEST_TIMEOUT_TICKS)
        __asm__ volatile("hlt");
    if (!__atomic_load_n(&smp_timer_test_done, __ATOMIC_ACQUIRE))
        kernel_test_halt("SMP timer: blocked waiter did not wake");
    dnl_object_put(&smp_timer_test.object);
    smp_wait_for_reap();

    serial_write("SMP resources: mutexes, blocked IPC, events and timers passed\n");
}

static _Noreturn void kernel_test_halt(const char *reason) {
    serial_write(reason);
    serial_write("\nKERNEL TEST FAILED\n");
    __asm__ volatile("cli" ::: "memory");
    for (;;) __asm__ volatile("hlt");
}

static void memory_self_test(void) {
    uint8_t *heap_a = (uint8_t *)kmalloc(128);
    uint8_t *heap_b = (uint8_t *)kcalloc(32, 4);
    if (!heap_a || !heap_b)
        kernel_test_halt("Heap: allocation failed");
    for (uint32_t i = 0; i < 128; ++i)
        heap_a[i] = (uint8_t)i;
    uint8_t *heap_c = (uint8_t *)krealloc(heap_a, 512);
    if (!heap_c)
        kernel_test_halt("Heap: realloc failed");
    for (uint32_t i = 0; i < 128; ++i)
        if (heap_c[i] != (uint8_t)i)
            kernel_test_halt("Heap: realloc data mismatch");
    if (kfree(heap_b) != 0 || kfree(heap_c) != 0 ||
        kfree(heap_c) == 0)
        kernel_test_halt("Heap: free/double-free validation failed");
    if (heap_used_bytes() != 0)
        kernel_test_halt("Heap: coalescing/accounting failed");

    uint8_t *resize = (uint8_t *)kmalloc(1024u);
    if (!resize)
        kernel_test_halt("Heap: in-place resize allocation failed");
    for (uint32_t i = 0; i < 128u; ++i)
        resize[i] = (uint8_t)(0xa5u ^ i);
    uint8_t *shrunk = (uint8_t *)krealloc(resize, 128u);
    if (shrunk != resize)
        kernel_test_halt("Heap: in-place shrink failed");
    uint8_t *grown = (uint8_t *)krealloc(shrunk, 512u);
    if (grown != resize)
        kernel_test_halt("Heap: in-place growth failed");
    for (uint32_t i = 0; i < 128u; ++i)
        if (grown[i] != (uint8_t)(0xa5u ^ i))
            kernel_test_halt("Heap: in-place resize data mismatch");
    if (kfree(grown) != 0 || heap_used_bytes() != 0)
        kernel_test_halt("Heap: in-place resize accounting failed");

    serial_write("Heap: allocation/reallocation/coalescing and in-place resize passed\n");
    const uint64_t page = pmm_alloc_page();
    if (!page || (page & 0xfffu))
        kernel_test_halt("PMM: allocation failed");
    if (pmm_free_page(page) != 0)
        kernel_test_halt("PMM: free failed");

    const uint64_t mapped_page = pmm_alloc_page();
    if (!mapped_page)
        kernel_test_halt("VMM: backing allocation failed");

    const uint64_t test_virtual = 0x0000004000000000ull;
    if (vmm_map_page(test_virtual, mapped_page,
                     DNL_VM_PRESENT | DNL_VM_WRITABLE) != 0)
        kernel_test_halt("VMM: map failed");
    if (vmm_translate(test_virtual) != mapped_page)
        kernel_test_halt("VMM: translation failed");
    if (vmm_unmap_page(test_virtual) != 0)
        kernel_test_halt("VMM: unmap failed");
    if (pmm_free_page(mapped_page) != 0)
        kernel_test_halt("VMM: backing page release failed");

    dnl_address_space_t user_space = { .root_physical = 0 };
    const uint64_t user_page = pmm_alloc_page();
    const uint64_t user_virtual = DNL_USER_VIRTUAL_BASE;
    if (!user_page || vmm_address_space_create(&user_space) != 0)
        kernel_test_halt("VMM: user address-space creation failed");
    if (vmm_address_space_map_page(&user_space, user_virtual, user_page,
            DNL_VM_PRESENT | DNL_VM_WRITABLE | DNL_VM_USER) != 0)
        kernel_test_halt("VMM: user page mapping failed");
    if (vmm_address_space_translate(&user_space, user_virtual) != user_page ||
        vmm_translate(user_virtual) != 0)
        kernel_test_halt("VMM: address-space isolation failed");
    if (vmm_address_space_map_page(&user_space, user_virtual + DNL_PAGE_SIZE,
            user_page, DNL_VM_PRESENT | DNL_VM_USER) != 0)
        kernel_test_halt("VMM: read-only user page mapping failed");
    if (vmm_user_range_valid(&user_space, user_virtual, 8u, 0) != 0 ||
        vmm_user_range_valid(&user_space, user_virtual, 8u, 1) != 0 ||
        vmm_user_range_valid(&user_space, user_virtual + DNL_PAGE_SIZE, 8u, 0) != 0 ||
        vmm_user_range_valid(&user_space, user_virtual + DNL_PAGE_SIZE, 8u, 1) == 0 ||
        vmm_user_range_valid(&user_space, user_virtual + 2u * DNL_PAGE_SIZE, 8u, 0) == 0)
        kernel_test_halt("VMM: user range validation failed");

    uint64_t copied_value = 0;
    const uint64_t initial_value = 0x444e4c5553455255ull;
    const uint64_t updated_value = 0x5550444154454455ull;
    *(volatile uint64_t *)(uintptr_t)user_page = initial_value;
    if (copy_from_user(&user_space, &copied_value, user_virtual,
                       sizeof(copied_value)) != 0 ||
        copied_value != initial_value ||
        copy_to_user(&user_space, user_virtual, &updated_value,
                     sizeof(updated_value)) != 0 ||
        copy_to_user(&user_space, user_virtual + DNL_PAGE_SIZE,
                     &updated_value, sizeof(updated_value)) == 0 ||
        copy_from_user(&user_space, &copied_value,
                       user_virtual + 2u * DNL_PAGE_SIZE,
                       sizeof(copied_value)) == 0)
        kernel_test_halt("UACCESS: permission/range validation failed");

    if (vmm_address_space_activate(&user_space) != 0)
        kernel_test_halt("VMM: address-space activation failed");
    if (*(volatile uint64_t *)(uintptr_t)user_virtual != updated_value)
        kernel_test_halt("UACCESS: copy_to_user data mismatch");
    vmm_activate_kernel();

    if (vmm_address_space_unmap_page(&user_space, user_virtual) != 0 ||
        vmm_address_space_translate(&user_space, user_virtual) != 0)
        kernel_test_halt("VMM: user page unmap failed");
    if (vmm_address_space_map_page(&user_space, user_virtual, user_page,
            DNL_VM_PRESENT | DNL_VM_WRITABLE | DNL_VM_USER) != 0)
        kernel_test_halt("VMM: user page remap failed");
    vmm_address_space_destroy(&user_space);
    if (user_space.root_physical != 0 || pmm_free_page(user_page) != 0)
        kernel_test_halt("VMM: address-space teardown failed");

    serial_write("PMM: allocation/free passed\n");
    serial_write("VMM: kernel mapping and user address-space isolation passed\n");
    serial_write("UACCESS: validated user-memory copies passed\n");
}

static int str_contains(const char *haystack, const char *needle) {
    if (!haystack || !needle) return 0;
    for (size_t i = 0; haystack[i]; ++i) {
        size_t j = 0;
        while (needle[j] && haystack[i + j] == needle[j]) ++j;
        if (!needle[j]) return 1;
    }
    return 0;
}

static const dnl_boot_module_t *find_boot_module(const dnl_boot_info_t *info,
                                                 const char *name) {
    if (!info || !info->modules) return 0;
    for (uint64_t i = 0; i < info->module_count; ++i) {
        if (str_contains(info->modules[i].cmdline, name))
            return &info->modules[i];
    }
    return 0;
}

static void initramfs_unpack_boot_module(const dnl_boot_info_t *info) {
    const dnl_boot_module_t *mod = find_boot_module(info, "initramfs");
    if (!mod || mod->end <= mod->start) {
        serial_write("[initramfs] no Multiboot2 initramfs module found\n");
        return;
    }
    const size_t size = (size_t)(mod->end - mod->start);
    const int count = dnl_initramfs_unpack_cpio(
        DNL_PROCESS_KERNEL_PID, (const void *)(uintptr_t)mod->start, size);
    if (count < 0) {
        serial_write("[initramfs] failed to unpack cpio archive\n");
    } else {
        serial_write("[initramfs] unpacked entries: ");
        serial_u64((uint64_t)count);
        serial_write("\n");
    }
}

static int try_start_vfs_elf(uint64_t parent, const char *path) {
    int64_t fd = dnl_vfs_open(parent, path, DNL_VFS_O_RDONLY, 0);
    if (fd < 3) return -1;

    dnl_linux_stat_t status;
    if (dnl_vfs_fstat(parent, (int)fd, &status) != 0 ||
        status.st_size <= 0 ||
        (uint64_t)status.st_size > 16u * 1024u * 1024u ||
        !(status.st_mode & 0111u)) {
        (void)dnl_vfs_close(parent, (int)fd);
        return -1;
    }

    const size_t image_size = (size_t)status.st_size;
    uint8_t *image = (uint8_t *)kmalloc(image_size);
    if (!image) {
        (void)dnl_vfs_close(parent, (int)fd);
        return -1;
    }

    int64_t bytes = dnl_vfs_read(parent, (int)fd, image, image_size);
    (void)dnl_vfs_close(parent, (int)fd);
    if (bytes != (int64_t)image_size) {
        (void)kfree(image);
        return -1;
    }

    uint64_t pid = 0;
    const int result = elf64_load_process(parent, image, image_size,
        DNL_TASK_PRIORITY_NORMAL, &pid);
    (void)kfree(image);
    if (result != 0) {
        serial_write("[init] ELF loader rejected ");
        serial_write(path);
        serial_write("\n");
        return -1;
    }

    serial_write("[init] started ");
    serial_write(path);
    serial_write(" as PID ");
    serial_u64(pid);
    serial_write("\n");
    return 0;
}

static void userspace_start_init(const dnl_boot_info_t *info) {
    const uint64_t parent = DNL_PROCESS_KERNEL_PID;
    static const char *const candidates[] = {
        "/sbin/init", "/bin/hush", "/bin/sh", "/bin/busybox"
    };
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); ++i) {
        if (try_start_vfs_elf(parent, candidates[i]) == 0)
            return;
    }

    const dnl_boot_module_t *bb = find_boot_module(info, "busybox");
    if (bb && bb->end > bb->start) {
        uint64_t pid = 0;
        const size_t bb_size = (size_t)(bb->end - bb->start);
        if (elf64_load_process(parent, (const uint8_t *)(uintptr_t)bb->start,
                bb_size, DNL_TASK_PRIORITY_NORMAL, &pid) == 0) {
            serial_write("[init] started Multiboot2 busybox hush module as PID ");
            serial_u64(pid);
            serial_write("\n");
            return;
        }
        serial_write("[init] ELF loader rejected Multiboot2 busybox module\n");
    }

    serial_write("[init] no runnable init or hush found; remaining in kernel test mode\n");
}

_Noreturn void kernel_main(const dnl_boot_info_t *info) {
    if (!info || info->structure_size < sizeof(dnl_boot_info_t) ||
        info->version != BOOT_INFO_VERSION ||
        info->architecture != DNL_ARCH_X86_64) {
        __asm__ volatile("cli");
        for (;;) __asm__ volatile("hlt");
    }

    serial_init();
    serial_write("[BOOT] 16550 UART driver initialized; ttyS0 registered\n");
    serial_write("[BOOT] validated BootInfo; entering x86_64 initialization\n");
    if (dnl_ps2_keyboard_init() == 0)
        serial_write("[INPUT] polling PS/2 keyboard registered as keyboard0\n");
    else
        serial_write("[INPUT] PS/2 keyboard controller unavailable\n");
    screen_boot_message(info->framebuffer);
    serial_write("[BOOT] framebuffer console: ");
    serial_write(info->framebuffer ? "available\n" : "unavailable\n");
    linux_module_inspector_self_test();

    serial_write("[MM] initializing physical memory manager\n");
    pmm_init(info);
    serial_write("[MM] initializing kernel heap\n");
    heap_init();
    serial_write("[MM] initializing virtual memory manager\n");
    vmm_init();
    if (dnl_vfs_init() != 0)
        kernel_test_halt("VFS: namespace initialization failed");
    serial_write("[VFS] namespace initialized\n");
    serial_write("[MM] memory managers online\n");
    if (dnl_kmod_init() != 0)
        kernel_test_halt("KMOD: module manager initialization failed");
    if (dnl_kmod_self_test() != 0)
        kernel_test_halt("KMOD: module arena remap/protection self-test failed");
    serial_write("[KMOD] module manager, arena remapping and W^X self-test passed\n");
    if (pmm_free_pages() == 0)
        kernel_test_halt("PMM: no usable physical pages");
    memory_self_test();
    dma_allocator_self_test();
    kernel_object_self_test();
    kernel_backend_self_test();
    device_self_test();

    serial_write("[CPU] initializing BSP-local state\n");
    /* Establish the BSP CPU-local record before selecting its private TSS. */
    if (cpu_local_init_bsp() != 0)
        kernel_test_halt("SMP: BSP CPU-local initialization failed");

    serial_write("[CPU] loading GDT and TSS\n");
    /* Load the runtime GDT/TSS before installing IST-backed exception gates. */
    gdt_init();
    serial_write("[IRQ] installing interrupt descriptor table\n");
    interrupts_init();
    serial_write("[IRQ] remapping legacy PIC\n");
    pic_init();
    serial_write("[PCI] scanning configuration space (legacy mechanism #1)\n");
    if (dnl_pci_init() != 0)
        kernel_test_halt("PCI: enumeration exceeded device capacity");
    serial_write("[PCI] discovered devices: ");
    serial_u64(dnl_pci_device_count());
    serial_write("\n");
    dnl_block_device_t *disk = 0;
    if (dnl_virtio_blk_init() == 0) {
        disk = dnl_virtio_blk_device();
        serial_write("[VirtIO-blk] transitional PCI block device online: ");
        serial_u64(disk ? disk->block_count : 0);
        serial_write(" sectors (512-byte)\n");
    } else {
        serial_write("[VirtIO-blk] unavailable; trying legacy ATA fallback\n");
        if (dnl_ata_primary_init() == 0)
            disk = dnl_ata_primary_device();
    }
    if (disk) {
        dnl_partition_list_t partitions;
        int partition_total = dnl_partition_scan(disk, &partitions);
        serial_write("[partition] discovered entries: ");
        serial_u64(partition_total > 0 ? (uint64_t)partition_total : 0);
        serial_write("\n");
        int mounted = 0;
        for (uint32_t i = 0; partition_total > 0 &&
             i < partitions.count && !mounted; ++i) {
            if (dnl_partition_device_init(disk, &partitions, i,
                                          &root_partition_device) != 0)
                continue;
            if (dnl_ext2_mount(&root_ext2, &root_partition_device) == 0) {
                dnl_ext2_inode_t root_inode;
                uint32_t root_ino = 0;
                if (dnl_ext2_lookup(&root_ext2, "/", &root_inode,
                                    &root_ino) == 0) {
                    mounted = 1;
                    serial_write("[ext2] partition mounted; root inode lookup passed\n");
                } else {
                    root_ext2.mounted = 0;
                    root_ext2.device = 0;
                }
            }
        }
        if (!mounted && dnl_ext2_mount(&root_ext2, disk) == 0) {
            dnl_ext2_inode_t root_inode;
            uint32_t root_ino = 0;
            if (dnl_ext2_lookup(&root_ext2, "/", &root_inode,
                                &root_ino) == 0) {
                mounted = 1;
                serial_write("[ext2] whole-disk filesystem mounted\n");
            }
        }
        if (mounted) {
            if (dnl_vfs_mount_ext2(&root_ext2) == 0) {
                serial_write("[VFS] ext2 root backend attached\n");
                if (ext2_vfs_write_chmod_self_test() == 0)
                    serial_write("[ext2] VFS disk write + chmod smoke test passed\n");
                else
                    kernel_test_halt("ext2: VFS write/chmod smoke test failed");
            }
        } else {
            serial_write("[ext2] no supported ext2 filesystem found\n");
        }
    } else {
        serial_write("[block] no supported block device; continuing without disk\n");
    }
    pci_driver_self_test();
    irq_registration_self_test();
    serial_write("[IRQ] probing local APIC\n");
    const int apic_ready = lapic_init();
    serial_write("[TIME] configuring PIT clock\n");
    pit_init();
    serial_write("[SMP] discovering CPUs and starting application processors\n");
    if (smp_init((const void *)(uintptr_t)info->acpi_rsdp_address,
                 info->acpi_rsdp_size) != 0)
        kernel_test_halt("SMP: AP startup failed");
    serial_write("[SMP] CPU discovery complete\n");
    serial_write("[SCHED] initializing per-CPU scheduler state\n");
    cpu_scheduler_init(cpu_local_online_mask());
    serial_write("[GPU] running software scheduler self-test\n");
    gpu_scheduler_self_test();
    serial_write("[SCHED] creating scheduler self-test tasks\n");
    scheduler_self_test();

    serial_write("\ndef-not-linux\n-------------------------\n");
    serial_write("Architecture: x86_64\nLanguage: C + C++23 + Assembly\nBootloader: ");
    serial_write(info->bootloader_name ? info->bootloader_name : "Unknown");
    serial_write("\nMemory map entries: ");
    serial_u64(info->memory_map_count);
    serial_write("\nPMM free pages: ");
    serial_u64(pmm_free_pages());
    serial_write("\nFramebuffer: ");
    serial_write(info->framebuffer ? "available" : "unavailable");
    serial_write("\nGDT/TSS: loaded; DF/NMI/MCE IST stacks active\n");
    serial_write("IDT: all 256 vectors installed\n");
    serial_write("PIC: remapped (0x20-0x2F)\n");
    serial_write("Local APIC: ");
    serial_write(apic_ready ? "enabled (legacy PIC retained)" : "unavailable");
    serial_write("\nPIT: configured for 100 Hz\n");
    serial_write("CPU topology: BSP APIC ID ");
    serial_u64(cpu_local_current_apic_id());
    serial_write("; online CPUs: ");
    serial_u64(cpu_local_online_count());
    serial_write("\nCPU scheduler: initialized\n");
    serial_write("GPU scheduler: software job queue initialized\n");
    serial_write("Task scheduler: preemptive priority-aware round-robin initialized\n");
    serial_write("BootInfo: valid\nKernel: initialized\nWaiting for scheduler tests...\n");

    __asm__ volatile("sti" ::: "memory");
    while (scheduler_completed_count() < 6u)
        __asm__ volatile("hlt" ::: "memory");

    if (scheduler_test_a != 5u || scheduler_test_b != 5u || wait_queue_test_woke != 1u || scheduler_kill_test_passed != 1u)
        kernel_test_halt("Scheduler: task execution test failed");

    serial_write("Scheduler: six kernel tasks completed\n");
    serial_write("Scheduler: explicit termination/reaping passed\n");
    serial_write("Blocking/wakeup: wait queue passed\n");
    serial_write("Mutex: lock/unlock passed\n");
    serial_write("GPU scheduler: priority ordering passed\n");

    while (pit_get_ticks() < PIT_FREQUENCY)
        __asm__ volatile("hlt" ::: "memory");

    if (scheduler_reaped_count() != scheduler_task_count())
        kernel_test_halt("Scheduler: terminated task stack leak detected");
    serial_write("Scheduler: terminated task stacks reclaimed\n");
    smp_scheduler_self_test();
    smp_migration_self_test();
    smp_tlb_self_test();
    smp_resource_self_test();
    smp_memory_self_test();
    __asm__ volatile("cli" ::: "memory");
    serial_write("PIT: 100 ticks reached\n");
    serial_write("Hardware IRQs: working\nMemory management: working\n");
    serial_write("Interrupt controllers: initialized\nStatus: READY\n");
    process_self_test();
    linux_workqueue_self_test();
    initramfs_unpack_boot_module(info);
    userspace_start_init(info);
    __asm__ volatile("sti" ::: "memory");
    for (;;) __asm__ volatile("hlt"); 
}
