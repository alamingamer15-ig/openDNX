#ifndef DNL_COMPAT_LINUX_INIT_H
#define DNL_COMPAT_LINUX_INIT_H

#include "compat/linux/module.h"

#define __init __attribute__((section(".init.text")))
#define __exit __attribute__((section(".exit.text")))
#define __initdata __attribute__((section(".init.data")))
#define __exitdata __attribute__((section(".exit.data")))

#endif
