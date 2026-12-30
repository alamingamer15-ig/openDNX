#ifndef DNL_COMPAT_LINUX_VERSION_H
#define DNL_COMPAT_LINUX_VERSION_H

/* Linux 7.2 compatibility target profile, not a claim of ABI completeness. */
#define LINUX_VERSION_CODE 0x070200
#define KERNEL_VERSION(a, b, c) (((a) << 16) + ((b) << 8) + (c))
#define DNL_LINUX_COMPAT_VERSION_MAJOR 7
#define DNL_LINUX_COMPAT_VERSION_MINOR 2
#define DNL_LINUX_COMPAT_VERSION_PATCH 0
#define DNL_LINUX_COMPAT_RELEASE "7.2.0"
#define UTS_RELEASE DNL_LINUX_COMPAT_RELEASE

/* Exact module ABI profile currently accepted by the x86-64 loader. */
#define DNL_LINUX_COMPAT_VERMAGIC "7.2.0 SMP mod_unload x86_64"

#endif
