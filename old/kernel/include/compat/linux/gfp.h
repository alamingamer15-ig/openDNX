#ifndef DNL_COMPAT_LINUX_GFP_H
#define DNL_COMPAT_LINUX_GFP_H

#ifndef DNL_LINUX_GFP_T_DEFINED
#define DNL_LINUX_GFP_T_DEFINED
typedef unsigned int gfp_t;
#endif

/* Allocation flags are advisory; DMA constraints use device masks. */
#define GFP_KERNEL 0u
#define GFP_ATOMIC 0u
#define GFP_NOWAIT 0u
#define GFP_DMA 0u
#define GFP_DMA32 0u
#define __GFP_ZERO 0u

#endif
