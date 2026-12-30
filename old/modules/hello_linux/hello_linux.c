#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/printk.h>

MODULE_INFO(name, "hello_linux");
MODULE_LICENSE("GPL");
MODULE_AUTHOR("openDNX");
MODULE_DESCRIPTION("Linux-compatible sample kernel module for openDNX");
MODULE_VERSION("1.0.0");
MODULE_VERMAGIC();

static int repeat = 1;
static bool verbose = true;

module_param(repeat, int, 0644);
MODULE_PARM_DESC(repeat, "Number of greeting lines to emit on load");
module_param(verbose, bool, 0644);
MODULE_PARM_DESC(verbose, "Enable verbose logging");

static int hello_ping_count = 0;

int hello_linux_ping(void) {
    hello_ping_count++;
    return hello_ping_count;
}
EXPORT_SYMBOL(hello_linux_ping);

static int __init hello_linux_init(void) {
    int count = repeat > 0 ? repeat : 1;
    if (count > 10)
        count = 10;
    for (int i = 0; i < count; ++i) {
        if (verbose)
            pr_info("hello_linux: loaded (msg %d/%d)\n", i + 1, count);
    }
    return 0;
}

static void __exit hello_linux_exit(void) {
    if (verbose)
        pr_info("hello_linux: unloaded (pings=%d)\n", hello_ping_count);
}

module_init(hello_linux_init);
module_exit(hello_linux_exit);
