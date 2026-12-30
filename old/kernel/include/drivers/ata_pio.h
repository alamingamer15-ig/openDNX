#ifndef DNL_DRIVERS_ATA_PIO_H
#define DNL_DRIVERS_ATA_PIO_H
#include "fs/block.h"
int dnl_ata_primary_init(void);
dnl_block_device_t *dnl_ata_primary_device(void);
#endif
