#include "fs/partition.h"

static uint16_t le16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}
static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t le64(const uint8_t *p) {
    return (uint64_t)le32(p) | ((uint64_t)le32(p + 4) << 32);
}
/* GPT uses the reflected CRC-32 polynomial (the same CRC convention used
 * by EFI). The header checksum is calculated with its CRC field zeroed. */
static uint32_t crc32(const uint8_t *data, uint32_t length) {
    uint32_t crc = 0xffffffffu;
    for (uint32_t i = 0; i < length; ++i) {
        crc ^= data[i];
        for (uint32_t bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}
static int range_valid(const dnl_block_device_t *device,
                       uint64_t first, uint64_t count) {
    return count && first < device->block_count &&
           count <= device->block_count - first;
}
/* MBR entries describe ranges in 512-byte logical sectors. Extended
 * partitions are skipped until an EBR-chain parser is available. */
static int scan_mbr(dnl_block_device_t *device,
                    dnl_partition_list_t *out,
                    const uint8_t *sector) {
    if (le16(sector + 510) != 0xaa55u)
        return -1;
    out->count = 0;
    out->table = DNL_PARTITION_MBR;
    for (uint32_t i = 0; i < 4; ++i) {
        const uint8_t *entry = sector + 446u + i * 16u;
        const uint8_t type = entry[4];
        const uint64_t first = le32(entry + 8);
        const uint64_t count = le32(entry + 12);
        if (!type || !count)
            continue;
        /* Extended and protective entries require a separate parser. */
        if (type == 0xeeu || type == 0x05u || type == 0x0fu ||
            type == 0x85u)
            continue;
        if (!range_valid(device, first, count))
            return -1;
        dnl_partition_t *p = &out->entries[out->count++];
        p->first_lba = first;
        p->block_count = count;
        p->type = type;
        p->table = DNL_PARTITION_MBR;
        p->bootable = entry[0] == 0x80u;
    }
    return 0;
}
/* Validate both GPT checksums and every partition's bounds before exposing
 * any entry to the mount code. The backup GPT header is not yet consulted. */
static int scan_gpt(dnl_block_device_t *device,
                    dnl_partition_list_t *out, uint8_t *scratch) {
    if (device->block_size < 512u ||
        dnl_block_read(device, 1u, 1u, scratch) != 0)
        return -1;
    if (scratch[0] != 'E' || scratch[1] != 'F' ||
        scratch[2] != 'I' || scratch[3] != ' ' ||
        scratch[4] != 'P' || scratch[5] != 'A' ||
        scratch[6] != 'R' || scratch[7] != 'T')
        return -1;

    const uint32_t header_size = le32(scratch + 12);
    const uint32_t stored_crc = le32(scratch + 16);
    if (header_size < 92u || header_size > device->block_size)
        return -1;
    uint8_t saved[4];
    for (uint32_t i = 0; i < 4; ++i) {
        saved[i] = scratch[16u + i];
        scratch[16u + i] = 0;
    }
    const uint32_t actual_crc = crc32(scratch, header_size);
    for (uint32_t i = 0; i < 4; ++i)
        scratch[16u + i] = saved[i];
    if (actual_crc != stored_crc)
        return -1;

    const uint64_t entries_lba = le64(scratch + 72);
    const uint32_t entry_count = le32(scratch + 80);
    const uint32_t entry_size = le32(scratch + 84);
    const uint32_t entries_crc = le32(scratch + 88);
    if (!entry_count || entry_count > DNL_PARTITION_MAX ||
        entry_size < 128u || entry_size > 512u ||
        (entry_size & 7u))
        return -1;

    const uint64_t bytes = (uint64_t)entry_count * entry_size;
    const uint64_t blocks = (bytes + device->block_size - 1u) /
                            device->block_size;
    if (!range_valid(device, entries_lba, blocks))
        return -1;

    /* Entry arrays are bounded to 64 KiB; reject larger logical blocks. */
    static uint8_t entries[65536];
    if (bytes > sizeof(entries))
        return -1;
    uint64_t copied = 0;
    for (uint64_t b = 0; b < blocks; ++b) {
        if (dnl_block_read(device, entries_lba + b, 1u, scratch) != 0)
            return -1;
        uint64_t amount = bytes - copied;
        if (amount > device->block_size)
            amount = device->block_size;
        for (uint64_t j = 0; j < amount; ++j)
            entries[copied + j] = scratch[j];
        copied += amount;
    }
    if (crc32(entries, (uint32_t)bytes) != entries_crc)
        return -1;

    out->count = 0;
    out->table = DNL_PARTITION_GPT;
    for (uint32_t i = 0; i < entry_count; ++i) {
        const uint8_t *e = entries + (uint64_t)i * entry_size;
        uint8_t nonzero = 0;
        for (uint32_t j = 0; j < 16u; ++j)
            nonzero |= e[j];
        if (!nonzero)
            continue;
        const uint64_t first = le64(e + 32);
        const uint64_t last = le64(e + 40);
        if (last < first || !range_valid(device, first, last - first + 1u))
            return -1;
        dnl_partition_t *p = &out->entries[out->count++];
        for (uint32_t j = 0; j < 16u; ++j) {
            p->type_guid[j] = e[j];
            p->unique_guid[j] = e[16u + j];
        }
        p->first_lba = first;
        p->block_count = last - first + 1u;
        p->type = 0;
        p->table = DNL_PARTITION_GPT;
        p->bootable = 0;
    }
    return 0;
}

int dnl_partition_scan(dnl_block_device_t *device,
                       dnl_partition_list_t *partitions) {
    if (!device || !partitions || device->block_size < 512u ||
        device->block_size > 4096u)
        return -1;
    static uint8_t sector[4096];
    if (dnl_block_read(device, 0u, 1u, sector) != 0)
        return -1;
    if (le16(sector + 510) != 0xaa55u)
        return -1;
    /* A protective MBR indicates GPT; do not mistake it for an empty MBR. */
    for (uint32_t i = 0; i < 4; ++i)
        if (sector[446u + i * 16u + 4u] == 0xeeu)
            return scan_gpt(device, partitions, sector);
    return scan_mbr(device, partitions, sector);
}

/* A partition is a bounded view of its parent disk, not a second device.
 * Keeping the offset/count here lets ext2 use ordinary block I/O unchanged. */
typedef struct { dnl_block_device_t *disk; uint64_t first; uint64_t count; } partition_context_t;
static partition_context_t partition_contexts[DNL_PARTITION_MAX];
static int partition_read(void *context,uint64_t first,uint32_t count,void *buffer){
    partition_context_t *p=context;
    if(!p||!p->disk||!count||first>=p->count||(uint64_t)count>p->count-first)return -1;
    return dnl_block_read(p->disk,p->first+first,count,buffer);
}
static int partition_write(void *context,uint64_t first,uint32_t count,const void *buffer){
    partition_context_t *p=context;
    if(!p||!p->disk||!count||first>=p->count||(uint64_t)count>p->count-first)return -1;
    return dnl_block_write(p->disk,p->first+first,count,buffer);
}
static int partition_flush(void *context){
    partition_context_t *p=context;
    return p&&p->disk?dnl_block_flush(p->disk):-1;
}
static const dnl_block_ops_t partition_ops={partition_read,partition_write,partition_flush};
/* Build a block-device view for one discovered partition. All callbacks
 * enforce the partition boundary before translating LBAs to the whole disk. */
int dnl_partition_device_init(dnl_block_device_t *disk,const dnl_partition_list_t *list,uint32_t index,dnl_block_device_t *out){
    if(!disk||!list||!out||index>=list->count||index>=DNL_PARTITION_MAX)return -1;
    const dnl_partition_t *entry=&list->entries[index];
    if(!entry->block_count||entry->first_lba>=disk->block_count||entry->block_count>disk->block_count-entry->first_lba)return -1;
    partition_context_t *ctx=&partition_contexts[index];
    ctx->disk=disk;ctx->first=entry->first_lba;ctx->count=entry->block_count;
    return dnl_block_device_init(out,&partition_ops,ctx,entry->block_count,disk->block_size,disk->flags);
}
