#include "fs/ext2.h"

#include <ext4.h>
#include <ext4_bcache.h>
#include <ext4_blockdev.h>
#include <ext4_config.h>
#include <ext4_errno.h>
#include <ext4_fs.h>
#include <ext4_inode.h>
#include <ext4_oflags.h>
#include <ext4_super.h>
#include <ext4_types.h>
#include <stdint.h>
#include <string.h>

#define DNL_EXT2_MAX_MOUNTS CONFIG_EXT4_MOUNTPOINTS_COUNT
#define DNL_EXT2_MP_PATH_MAX 512u

/* Per-mount backend context (analogous to Linux's struct ext2_sb_info attached
 * to super_block->s_fs_info). */
typedef struct {
    uint8_t in_use;
    uint8_t ph_bbuf[DNL_BLOCK_MAX_SIZE];
    char dev_name[16];
    char mount_point[16];
    struct ext4_blockdev_iface bdif;
    struct ext4_blockdev bdev;
} lwext4_mount_t;

static lwext4_mount_t g_mounts[DNL_EXT2_MAX_MOUNTS];

static lwext4_mount_t *get_mount_priv(const dnl_ext2_fs_t *fs) {
    if (!fs || !fs->mounted || !fs->fs_private)
        return 0;
    /* Validate pointer against g_mounts[] so uninitialized stack structs
     * passed to dnl_ext2_mount/umount are never dereferenced. */
    for (size_t i = 0u; i < DNL_EXT2_MAX_MOUNTS; i++) {
        if (fs->fs_private == (void *)&g_mounts[i]) {
            if (!g_mounts[i].in_use || !g_mounts[i].bdev.fs)
                return 0;
            return &g_mounts[i];
        }
    }
    return 0;
}

static void format_slot_names(size_t idx, char dev_out[16], char mp_out[16]) {
    /* Slot index fits in 0..7 (or up to 99). */
    size_t d = 0u, m = 0u;
    const char *dp = "ext2_";
    const char *mp = "/mp";
    while (dp[d]) {
        dev_out[d] = dp[d];
        d++;
    }
    while (mp[m]) {
        mp_out[m] = mp[m];
        m++;
    }
    if (idx >= 10u) {
        dev_out[d++] = (char)('0' + (idx / 10u));
        mp_out[m++] = (char)('0' + (idx / 10u));
    }
    dev_out[d++] = (char)('0' + (idx % 10u));
    dev_out[d] = '\0';
    mp_out[m++] = (char)('0' + (idx % 10u));
    mp_out[m++] = '/';
    mp_out[m] = '\0';
}

/* Prefix a VFS path with the mount's unique lwext4 mountpoint (e.g. "/mp0/"). */
static int build_mp_path(const lwext4_mount_t *priv, const char *path,
                         char *out, size_t cap) {
    size_t mp_len;
    size_t p_len;
    if (!priv || !path || !out || cap == 0u)
        return -EINVAL;
    while (*path == '/')
        path++;
    mp_len = strlen(priv->mount_point);
    p_len = strlen(path);
    if (mp_len + p_len + 1u > cap)
        return -EINVAL;
    memcpy(out, priv->mount_point, mp_len);
    memcpy(out + mp_len, path, p_len);
    out[mp_len + p_len] = '\0';
    return 0;
}

static int lwext4_bdev_open(struct ext4_blockdev *bdev) {
    (void)bdev;
    return EOK;
}

static int lwext4_bdev_close(struct ext4_blockdev *bdev) {
    (void)bdev;
    return EOK;
}

static int lwext4_bdev_lock(struct ext4_blockdev *bdev) {
    (void)bdev;
    return EOK;
}

static int lwext4_bdev_unlock(struct ext4_blockdev *bdev) {
    (void)bdev;
    return EOK;
}

static int lwext4_bdev_bread(struct ext4_blockdev *bdev, void *buf,
                             uint64_t blk_id, uint32_t blk_cnt) {
    dnl_block_device_t *dev;
    if (!bdev || !bdev->bdif || !bdev->bdif->p_user)
        return EIO;
    dev = (dnl_block_device_t *)bdev->bdif->p_user;
    if (blk_cnt == 0u)
        return EOK;
    return dnl_block_read(dev, blk_id, blk_cnt, buf) == 0 ? EOK : EIO;
}

static int lwext4_bdev_bwrite(struct ext4_blockdev *bdev, const void *buf,
                              uint64_t blk_id, uint32_t blk_cnt) {
    dnl_block_device_t *dev;
    if (!bdev || !bdev->bdif || !bdev->bdif->p_user)
        return EIO;
    dev = (dnl_block_device_t *)bdev->bdif->p_user;
    if (!dev->ops || !dev->ops->write || (dev->flags & DNL_BLOCK_READ_ONLY))
        return EROFS;
    if (blk_cnt == 0u)
        return EOK;
    return dnl_block_write(dev, blk_id, blk_cnt, buf) == 0 ? EOK : EIO;
}

static int flush_fs(dnl_ext2_fs_t *fs, lwext4_mount_t *priv) {
    int rc = EOK;
    if (priv && priv->bdev.fs && !priv->bdev.fs->read_only) {
        rc = ext4_sb_write(&priv->bdev, &priv->bdev.fs->sb);
    }
    if (rc == EOK && priv)
        rc = ext4_cache_flush(priv->mount_point);
    if (fs && fs->device) {
        if (dnl_block_flush(fs->device) != 0 && rc == EOK)
            rc = EIO;
    }
    return rc == EOK ? 0 : -rc;
}

static void ext4_to_dnl_inode(struct ext4_sblock *sb,
                              const struct ext4_inode *in,
                              dnl_ext2_inode_t *out) {
    struct ext4_inode *raw = (struct ext4_inode *)in;
    memset(out, 0, sizeof(*out));
    out->mode = (uint16_t)ext4_inode_get_mode(sb, raw);
    out->uid = ext4_inode_get_uid(raw);
    out->size = (uint32_t)(ext4_inode_get_size(sb, raw) & 0xffffffffu);
    out->atime = ext4_inode_get_access_time(raw);
    out->ctime = ext4_inode_get_change_inode_time(raw);
    out->mtime = ext4_inode_get_modif_time(raw);
    out->dtime = ext4_inode_get_del_time(raw);
    out->gid = ext4_inode_get_gid(raw);
    out->links = ext4_inode_get_links_cnt(raw);
    out->blocks = (uint32_t)(ext4_inode_get_blocks_count(sb, raw) & 0xffffffffu);
    out->flags = ext4_inode_get_flags(raw);
    for (uint32_t i = 0u; i < 15u; i++) {
        out->block[i] = ext4_inode_get_direct_block(raw, i);
    }
    out->generation = ext4_inode_get_generation(raw);
    out->file_acl = (uint32_t)(ext4_inode_get_file_acl(raw, sb) & 0xffffffffu);
    out->dir_acl = raw->size_hi;
    out->faddr = raw->obso_faddr;
}

static uint32_t read_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint16_t read_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static int resolve_block_from_inode(struct ext4_blockdev *bdev,
                                    uint32_t block_size,
                                    const dnl_ext2_inode_t *inode,
                                    uint32_t logical,
                                    uint32_t *phys_out) {
    uint32_t ptrs = block_size / 4u;
    struct ext4_block blk;
    int rc;

    *phys_out = 0u;
    if (ptrs == 0u)
        return -EINVAL;

    if (logical < 12u) {
        *phys_out = inode->block[logical];
        return 0;
    }
    logical -= 12u;

    /* Single indirect */
    if (logical < ptrs) {
        if (inode->block[12] == 0u)
            return 0;
        rc = ext4_block_get(bdev, &blk, inode->block[12]);
        if (rc != EOK)
            return -rc;
        *phys_out = read_le32(blk.data + (size_t)logical * 4u);
        (void)ext4_block_set(bdev, &blk);
        return 0;
    }
    logical -= ptrs;

    /* Double indirect */
    uint64_t dbl_cap = (uint64_t)ptrs * (uint64_t)ptrs;
    if ((uint64_t)logical < dbl_cap) {
        uint32_t l1 = logical / ptrs;
        uint32_t l2 = logical % ptrs;
        uint32_t mid;
        if (inode->block[13] == 0u)
            return 0;
        rc = ext4_block_get(bdev, &blk, inode->block[13]);
        if (rc != EOK)
            return -rc;
        mid = read_le32(blk.data + (size_t)l1 * 4u);
        (void)ext4_block_set(bdev, &blk);
        if (mid == 0u)
            return 0;
        rc = ext4_block_get(bdev, &blk, mid);
        if (rc != EOK)
            return -rc;
        *phys_out = read_le32(blk.data + (size_t)l2 * 4u);
        (void)ext4_block_set(bdev, &blk);
        return 0;
    }
    logical -= (uint32_t)dbl_cap;

    /* Triple indirect */
    uint64_t tri_cap = dbl_cap * (uint64_t)ptrs;
    if ((uint64_t)logical < tri_cap) {
        uint32_t l1 = (uint32_t)((uint64_t)logical / dbl_cap);
        uint32_t rem = (uint32_t)((uint64_t)logical % dbl_cap);
        uint32_t l2 = rem / ptrs;
        uint32_t l3 = rem % ptrs;
        uint32_t mid1, mid2;
        if (inode->block[14] == 0u)
            return 0;
        rc = ext4_block_get(bdev, &blk, inode->block[14]);
        if (rc != EOK)
            return -rc;
        mid1 = read_le32(blk.data + (size_t)l1 * 4u);
        (void)ext4_block_set(bdev, &blk);
        if (mid1 == 0u)
            return 0;
        rc = ext4_block_get(bdev, &blk, mid1);
        if (rc != EOK)
            return -rc;
        mid2 = read_le32(blk.data + (size_t)l2 * 4u);
        (void)ext4_block_set(bdev, &blk);
        if (mid2 == 0u)
            return 0;
        rc = ext4_block_get(bdev, &blk, mid2);
        if (rc != EOK)
            return -rc;
        *phys_out = read_le32(blk.data + (size_t)l3 * 4u);
        (void)ext4_block_set(bdev, &blk);
        return 0;
    }

    return -EFBIG;
}

int dnl_ext2_umount(dnl_ext2_fs_t *fs) {
    lwext4_mount_t *priv;
    int rc = 0;

    if (!fs)
        return -EINVAL;
    priv = get_mount_priv(fs);
    if (!priv) {
        memset(fs, 0, sizeof(*fs));
        return 0;
    }

    rc = flush_fs(fs, priv);
    (void)ext4_umount(priv->mount_point);
    (void)ext4_device_unregister(priv->dev_name);
    if (fs->device && dnl_block_flush(fs->device) != 0 && rc == 0)
        rc = -EIO;

    memset(priv, 0, sizeof(*priv));
    memset(fs, 0, sizeof(*fs));
    return rc;
}

int dnl_ext2_mount(dnl_ext2_fs_t *fs, dnl_block_device_t *device) {
    lwext4_mount_t *priv = 0;
    size_t slot = DNL_EXT2_MAX_MOUNTS;
    struct ext4_sblock *sb = 0;
    bool read_only;
    int rc;

    if (!fs || !device || !device->ops || !device->ops->read ||
        device->block_count == 0u || device->block_size < DNL_BLOCK_MIN_SIZE ||
        device->block_size > DNL_BLOCK_MAX_SIZE)
        return -EINVAL;

    if (get_mount_priv(fs) != 0)
        (void)dnl_ext2_umount(fs);

    memset(fs, 0, sizeof(*fs));

    for (size_t i = 0u; i < DNL_EXT2_MAX_MOUNTS; i++) {
        if (!g_mounts[i].in_use) {
            slot = i;
            priv = &g_mounts[i];
            break;
        }
    }
    if (!priv)
        return -ENOMEM;

    memset(priv, 0, sizeof(*priv));
    format_slot_names(slot, priv->dev_name, priv->mount_point);

    priv->bdif.open = lwext4_bdev_open;
    priv->bdif.bread = lwext4_bdev_bread;
    priv->bdif.bwrite = lwext4_bdev_bwrite;
    priv->bdif.close = lwext4_bdev_close;
    priv->bdif.lock = lwext4_bdev_lock;
    priv->bdif.unlock = lwext4_bdev_unlock;
    priv->bdif.ph_bsize = device->block_size;
    priv->bdif.ph_bcnt = device->block_count;
    priv->bdif.ph_bbuf = priv->ph_bbuf;
    priv->bdif.p_user = device;

    priv->bdev.bdif = &priv->bdif;
    priv->bdev.part_offset = 0u;
    priv->bdev.part_size = device->block_count * (uint64_t)device->block_size;

    rc = ext4_device_register(&priv->bdev, priv->dev_name);
    if (rc != EOK)
        return -rc;

    read_only = (!device->ops->write || (device->flags & DNL_BLOCK_READ_ONLY));
    rc = ext4_mount(priv->dev_name, priv->mount_point, read_only);
    if (rc != EOK) {
        (void)ext4_device_unregister(priv->dev_name);
        return -rc;
    }

    rc = ext4_get_sblock(priv->mount_point, &sb);
    if (rc != EOK || !sb || !priv->bdev.fs) {
        (void)ext4_umount(priv->mount_point);
        (void)ext4_device_unregister(priv->dev_name);
        return rc != EOK ? -rc : -EIO;
    }

    priv->in_use = 1u;

    fs->device = device;
    fs->block_size = ext4_sb_get_block_size(sb);
    fs->inodes_per_group = ext4_get32(sb, inodes_per_group);
    fs->blocks_per_group = ext4_get32(sb, blocks_per_group);
    fs->inode_size = ext4_get16(sb, inode_size);
    fs->groups_count = ext4_block_group_cnt(sb);
    fs->blocks_count = (uint32_t)(ext4_sb_get_blocks_cnt(sb) & 0xffffffffu);
    fs->inodes_count = ext4_get32(sb, inodes_count);
    fs->first_data_block = ext4_get32(sb, first_data_block);
    fs->feature_compat = ext4_get32(sb, features_compatible);
    fs->feature_incompat = ext4_get32(sb, features_incompatible);
    fs->feature_ro_compat = ext4_get32(sb, features_read_only);
    fs->mounted = 1u;
    fs->fs_private = priv;

    return 0;
}

int dnl_ext2_writable(dnl_ext2_fs_t *fs) {
    lwext4_mount_t *priv = get_mount_priv(fs);
    if (!priv)
        return 0;
    if (!fs->device || !fs->device->ops || !fs->device->ops->write ||
        (fs->device->flags & DNL_BLOCK_READ_ONLY))
        return 0;
    return priv->bdev.fs->read_only ? 0 : 1;
}

int dnl_ext2_lookup(dnl_ext2_fs_t *fs, const char *path,
                    dnl_ext2_inode_t *inode, uint32_t *inode_number) {
    lwext4_mount_t *priv = get_mount_priv(fs);
    char mp_path[DNL_EXT2_MP_PATH_MAX];
    uint32_t ino = 0u;
    struct ext4_inode raw;
    int rc;

    if (!priv || !path)
        return -EINVAL;

    rc = build_mp_path(priv, path, mp_path, sizeof(mp_path));
    if (rc != 0)
        return rc;

    rc = ext4_raw_inode_fill(mp_path, &ino, &raw);
    if (rc != EOK)
        return -rc;

    if (inode)
        ext4_to_dnl_inode(&priv->bdev.fs->sb, &raw, inode);
    if (inode_number)
        *inode_number = ino;
    return 0;
}

static int apply_inode_attrs(lwext4_mount_t *priv, uint32_t ino, uint16_t mode,
                             uint32_t uid, uint32_t gid) {
    struct ext4_inode_ref ref;
    int rc;

    rc = ext4_fs_get_inode_ref(priv->bdev.fs, ino, &ref);
    if (rc != EOK)
        return -rc;

    ext4_inode_set_mode(&priv->bdev.fs->sb, ref.inode, mode);
    ext4_inode_set_uid(ref.inode, uid);
    ext4_inode_set_gid(ref.inode, gid);
    ref.dirty = true;

    rc = ext4_fs_put_inode_ref(&ref);
    return rc == EOK ? 0 : -rc;
}

int dnl_ext2_create(dnl_ext2_fs_t *fs, const char *path, uint16_t mode,
                    uint32_t uid, uint32_t gid, uint32_t *inode_number) {
    lwext4_mount_t *priv = get_mount_priv(fs);
    char mp_path[DNL_EXT2_MP_PATH_MAX];
    ext4_file f;
    uint32_t ino = 0u;
    struct ext4_inode raw;
    uint16_t full_mode;
    int rc;

    if (!priv || !dnl_ext2_writable(fs))
        return -EROFS;
    if (!path)
        return -EINVAL;

    rc = build_mp_path(priv, path, mp_path, sizeof(mp_path));
    if (rc != 0)
        return rc;

    rc = ext4_fopen2(&f, mp_path, O_CREAT | O_EXCL | O_RDWR);
    if (rc != EOK)
        return -rc;
    (void)ext4_fclose(&f);

    rc = ext4_raw_inode_fill(mp_path, &ino, &raw);
    if (rc != EOK)
        return -rc;

    full_mode = (mode & 0xf000u) ? mode : (uint16_t)(0x8000u | (mode & 0x0fffu));
    rc = apply_inode_attrs(priv, ino, full_mode, uid, gid);
    if (rc != 0)
        return rc;

    if (inode_number)
        *inode_number = ino;
    return flush_fs(fs, priv);
}

int dnl_ext2_mkdir(dnl_ext2_fs_t *fs, const char *path, uint16_t mode,
                   uint32_t uid, uint32_t gid, uint32_t *inode_number) {
    lwext4_mount_t *priv = get_mount_priv(fs);
    char mp_path[DNL_EXT2_MP_PATH_MAX];
    uint32_t ino = 0u;
    struct ext4_inode raw;
    uint16_t full_mode;
    int rc;

    if (!priv || !dnl_ext2_writable(fs))
        return -EROFS;
    if (!path)
        return -EINVAL;

    rc = build_mp_path(priv, path, mp_path, sizeof(mp_path));
    if (rc != 0)
        return rc;

    rc = ext4_dir_mk(mp_path);
    if (rc != EOK)
        return -rc;

    rc = ext4_raw_inode_fill(mp_path, &ino, &raw);
    if (rc != EOK)
        return -rc;

    full_mode = (mode & 0xf000u) ? mode : (uint16_t)(0x4000u | (mode & 0x0fffu));
    rc = apply_inode_attrs(priv, ino, full_mode, uid, gid);
    if (rc != 0)
        return rc;

    if (inode_number)
        *inode_number = ino;
    return flush_fs(fs, priv);
}

int dnl_ext2_rmdir(dnl_ext2_fs_t *fs, const char *path) {
    lwext4_mount_t *priv = get_mount_priv(fs);
    char mp_path[DNL_EXT2_MP_PATH_MAX];
    int rc;

    if (!priv || !dnl_ext2_writable(fs))
        return -EROFS;
    if (!path)
        return -EINVAL;

    rc = build_mp_path(priv, path, mp_path, sizeof(mp_path));
    if (rc != 0)
        return rc;

    rc = ext4_dir_rm(mp_path);
    if (rc != EOK)
        return -rc;
    return flush_fs(fs, priv);
}

int dnl_ext2_unlink(dnl_ext2_fs_t *fs, const char *path) {
    lwext4_mount_t *priv = get_mount_priv(fs);
    char mp_path[DNL_EXT2_MP_PATH_MAX];
    int rc;

    if (!priv || !dnl_ext2_writable(fs))
        return -EROFS;
    if (!path)
        return -EINVAL;

    rc = build_mp_path(priv, path, mp_path, sizeof(mp_path));
    if (rc != 0)
        return rc;

    rc = ext4_fremove(mp_path);
    if (rc != EOK)
        return -rc;
    return flush_fs(fs, priv);
}

int dnl_ext2_chmod(dnl_ext2_fs_t *fs, uint32_t inode_number, uint16_t mode) {
    lwext4_mount_t *priv = get_mount_priv(fs);
    struct ext4_inode_ref ref;
    int rc;

    if (!priv || !dnl_ext2_writable(fs))
        return -EROFS;
    if (inode_number == 0u)
        return -EINVAL;

    rc = ext4_fs_get_inode_ref(priv->bdev.fs, inode_number, &ref);
    if (rc != EOK)
        return -rc;

    ext4_inode_set_mode(&priv->bdev.fs->sb, ref.inode, mode);
    ref.dirty = true;
    rc = ext4_fs_put_inode_ref(&ref);
    if (rc != EOK)
        return -rc;

    return flush_fs(fs, priv);
}

int dnl_ext2_readdir(dnl_ext2_fs_t *fs, const dnl_ext2_inode_t *dir,
                     uint64_t offset, dnl_ext2_dirent_t *out) {
    lwext4_mount_t *priv = get_mount_priv(fs);
    uint32_t block_size;
    uint64_t cur;

    if (!priv || !dir || !out)
        return -EINVAL;
    if ((dir->mode & 0xf000u) != 0x4000u)
        return -ENOTDIR;

    block_size = fs->block_size;
    cur = offset;

    while (cur < (uint64_t)dir->size) {
        uint32_t logical = (uint32_t)(cur / block_size);
        uint32_t in_blk = (uint32_t)(cur % block_size);
        uint32_t phys = 0u;
        struct ext4_block blk;
        int rc;

        if (in_blk + 8u > block_size) {
            cur = ((uint64_t)logical + 1u) * block_size;
            continue;
        }

        rc = resolve_block_from_inode(&priv->bdev, block_size, dir, logical, &phys);
        if (rc != 0)
            return rc;
        if (phys == 0u) {
            cur = ((uint64_t)logical + 1u) * block_size;
            continue;
        }

        rc = ext4_block_get(&priv->bdev, &blk, phys);
        if (rc != EOK)
            return -rc;

        while (in_blk + 8u <= block_size && cur < (uint64_t)dir->size) {
            const uint8_t *p = blk.data + in_blk;
            uint32_t ino = read_le32(p);
            uint16_t rec_len = read_le16(p + 4);
            uint8_t name_len = p[6];
            uint8_t file_type = p[7];

            if (rec_len < 8u || in_blk + rec_len > block_size) {
                (void)ext4_block_set(&priv->bdev, &blk);
                return -EIO;
            }

            if (ino != 0u && name_len > 0u &&
                (uint32_t)(8u + name_len) <= rec_len) {
                uint8_t copy_len = name_len;
                memset(out, 0, sizeof(*out));
                out->inode = ino;
                out->next_offset = (uint32_t)(cur + rec_len);
                out->file_type = file_type;
                out->name_len = copy_len;
                memcpy(out->name, p + 8, copy_len);
                out->name[copy_len] = '\0';
                (void)ext4_block_set(&priv->bdev, &blk);
                return 1;
            }

            in_blk += rec_len;
            cur += rec_len;
        }

        (void)ext4_block_set(&priv->bdev, &blk);
    }

    return 0;
}

int64_t dnl_ext2_read(dnl_ext2_fs_t *fs, const dnl_ext2_inode_t *inode,
                      uint64_t offset, void *buffer, size_t count) {
    lwext4_mount_t *priv = get_mount_priv(fs);
    uint8_t *dst = (uint8_t *)buffer;
    size_t done = 0u;
    uint32_t block_size;
    size_t to_read;

    if (!priv || !inode)
        return -EINVAL;
    if (!buffer && count > 0u)
        return -EFAULT;
    if (offset >= (uint64_t)inode->size || count == 0u)
        return 0;

    to_read = count;
    if (to_read > (size_t)((uint64_t)inode->size - offset))
        to_read = (size_t)((uint64_t)inode->size - offset);

    block_size = fs->block_size;

    while (done < to_read) {
        uint64_t pos = offset + done;
        uint32_t logical = (uint32_t)(pos / block_size);
        uint32_t in_blk = (uint32_t)(pos % block_size);
        size_t chunk = (size_t)(block_size - in_blk);
        uint32_t phys = 0u;
        int rc;

        if (chunk > to_read - done)
            chunk = to_read - done;

        rc = resolve_block_from_inode(&priv->bdev, block_size, inode, logical, &phys);
        if (rc != 0)
            return done ? (int64_t)done : (int64_t)rc;

        if (phys == 0u) {
            memset(dst + done, 0, chunk);
        } else {
            struct ext4_block blk;
            rc = ext4_block_get(&priv->bdev, &blk, phys);
            if (rc != EOK)
                return done ? (int64_t)done : (int64_t)(-rc);
            memcpy(dst + done, blk.data + in_blk, chunk);
            (void)ext4_block_set(&priv->bdev, &blk);
        }

        done += chunk;
    }

    return (int64_t)done;
}

int dnl_ext2_truncate(dnl_ext2_fs_t *fs, dnl_ext2_inode_t *inode,
                      uint32_t inode_number, uint32_t size) {
    lwext4_mount_t *priv = get_mount_priv(fs);
    struct ext4_inode_ref ref;
    uint64_t cur_size;
    int rc;

    if (!priv || !dnl_ext2_writable(fs))
        return -EROFS;
    if (inode_number == 0u)
        return -EINVAL;

    rc = ext4_fs_get_inode_ref(priv->bdev.fs, inode_number, &ref);
    if (rc != EOK)
        return -rc;

    cur_size = ext4_inode_get_size(&priv->bdev.fs->sb, ref.inode);
    if ((uint64_t)size < cur_size) {
        rc = ext4_fs_truncate_inode(&ref, (uint64_t)size);
        if (rc != EOK) {
            (void)ext4_fs_put_inode_ref(&ref);
            return -rc;
        }
    } else if ((uint64_t)size > cur_size) {
        ext4_inode_set_size(ref.inode, (uint64_t)size);
        ref.dirty = true;
    }

    if (inode)
        ext4_to_dnl_inode(&priv->bdev.fs->sb, ref.inode, inode);

    rc = ext4_fs_put_inode_ref(&ref);
    if (rc != EOK)
        return -rc;

    return flush_fs(fs, priv);
}

int64_t dnl_ext2_write(dnl_ext2_fs_t *fs, dnl_ext2_inode_t *inode,
                       uint32_t inode_number, uint64_t offset,
                       const void *buffer, size_t count) {
    lwext4_mount_t *priv = get_mount_priv(fs);
    struct ext4_inode_ref ref;
    const uint8_t *src = (const uint8_t *)buffer;
    uint32_t block_size;
    size_t done = 0u;
    uint64_t cur_size;
    int rc;

    if (!priv || !dnl_ext2_writable(fs))
        return -EROFS;
    if (inode_number == 0u)
        return -EINVAL;
    if (!buffer && count > 0u)
        return -EFAULT;
    if (count == 0u)
        return 0;

    rc = ext4_fs_get_inode_ref(priv->bdev.fs, inode_number, &ref);
    if (rc != EOK)
        return -rc;

    block_size = fs->block_size;
    cur_size = ext4_inode_get_size(&priv->bdev.fs->sb, ref.inode);

    while (done < count) {
        uint64_t pos = offset + done;
        ext4_lblk_t iblk = (ext4_lblk_t)(pos / block_size);
        uint32_t in_blk = (uint32_t)(pos % block_size);
        size_t chunk = (size_t)(block_size - in_blk);
        ext4_fsblk_t fblk = 0u;
        struct ext4_block blk;

        if (chunk > count - done)
            chunk = count - done;

        rc = ext4_fs_get_inode_dblk_idx(&ref, iblk, &fblk, false);
        if (rc != EOK) {
            rc = -rc;
            break;
        }

        while (fblk == 0u) {
            ext4_lblk_t alloc_iblk = 0u;
            ext4_fsblk_t alloc_fblk = 0u;
            rc = ext4_fs_append_inode_dblk(&ref, &alloc_fblk, &alloc_iblk);
            if (rc != EOK) {
                rc = -rc;
                goto out_err;
            }
            if (chunk < block_size || alloc_iblk < iblk) {
                struct ext4_block zblk;
                int zrc = ext4_block_get_noread(&priv->bdev, &zblk, alloc_fblk);
                if (zrc != EOK) {
                    rc = -zrc;
                    goto out_err;
                }
                memset(zblk.data, 0, block_size);
                ext4_bcache_set_dirty(zblk.buf);
                (void)ext4_block_set(&priv->bdev, &zblk);
            }
            if (alloc_iblk == iblk) {
                fblk = alloc_fblk;
                break;
            }
        }

        if (chunk == block_size) {
            rc = ext4_block_get_noread(&priv->bdev, &blk, fblk);
        } else {
            rc = ext4_block_get(&priv->bdev, &blk, fblk);
        }
        if (rc != EOK) {
            rc = -rc;
            break;
        }

        memcpy(blk.data + in_blk, src + done, chunk);
        ext4_bcache_set_dirty(blk.buf);
        rc = ext4_block_set(&priv->bdev, &blk);
        if (rc != EOK) {
            rc = -rc;
            break;
        }

        done += chunk;
        rc = 0;
    }

out_err:
    if (done > 0u && offset + done > cur_size) {
        ext4_inode_set_size(ref.inode, offset + done);
        ref.dirty = true;
    }

    if (inode)
        ext4_to_dnl_inode(&priv->bdev.fs->sb, ref.inode, inode);

    (void)ext4_fs_put_inode_ref(&ref);
    (void)flush_fs(fs, priv);

    return done > 0u ? (int64_t)done : (int64_t)rc;
}
