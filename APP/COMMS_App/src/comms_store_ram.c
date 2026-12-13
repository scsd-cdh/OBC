#include "comms_store.h"
#include <errno.h>
#include "zephyr/fs/fs.h"
#include "zephyr/logging/log.h"

LOG_MODULE_REGISTER(comms_store, LOG_LEVEL_DBG);

// flash device
#define PARTITION_NODE DT_NODELABEL(lfs1)
#if DT_NODE_EXISTS(PARTITION_NODE)
FS_FSTAB_DECLARE_ENTRY(PARTITION_NODE);
#else
#error "Unsupported board: flash partition node is not defined"
#endif

/// TODO: Synchronization is not implemented yet! threads can read and write at the same time!
///       No concern for ring buffer! no idea what would happen if file overflow!

// mount point
static struct fs_mount_t *s_mountpoint = &FS_FSTAB_ENTRY(PARTITION_NODE);

int comms_store_mount(void)
{
    LOG_DBG("Mounting filesystem at %s", s_mountpoint->mnt_point);
    int ret = fs_mount(s_mountpoint);
    if (ret < 0) {
        return ret;
    }
    LOG_DBG("Filesystem mounted successfully: %s", s_mountpoint->mnt_point);

    struct fs_statvfs statbuf;
    ret = fs_statvfs(s_mountpoint->mnt_point, &statbuf);
    if (ret < 0) {
        LOG_ERR("Failed to get filesystem statistics: %d", ret);
        int umnt = fs_unmount(s_mountpoint);
        LOG_DBG("Unmounted filesystem: %s, result=%d", s_mountpoint->mnt_point, umnt);
        return ret;
    }

    LOG_DBG("Filesystem statistics: block size=%lu, total blocks=%lu, free blocks=%lu",
            statbuf.f_bsize, statbuf.f_blocks, statbuf.f_bfree);

    return 0;
}


int comms_store_write(const char *filename, const uint8_t *data, size_t length)
{
    struct fs_file_t file;
    fs_file_t_init(&file);

    int ret = fs_open(&file, filename, FS_O_CREATE | FS_O_WRITE | FS_O_APPEND);
    if (ret < 0) {
        return ret;
    }

    ret = fs_write(&file, data, length);
    if (ret < 0) {
        LOG_ERR("Failed to write to log file: %d", ret);
    } else {
        LOG_DBG("Wrote %d bytes to log file", ret);
    }

    fs_close(&file);
    return ret;
}

int comms_store_file_size(const char *filename, size_t *size_out)
{
    if (filename == NULL || size_out == NULL) {
        return -EINVAL;
    }

    struct fs_dirent entry;
    int ret = fs_stat(filename, &entry);
    if (ret < 0) {
        return ret;
    }

    *size_out = entry.size;
    return 0;
}

int comms_store_read_chunk(const char *filename, size_t offset, uint8_t *buffer, size_t buffer_length, size_t *bytes_read)
{
    if (filename == NULL || buffer == NULL || bytes_read == NULL) {
        return -EINVAL;
    }

    *bytes_read = 0;

    struct fs_file_t file;
    fs_file_t_init(&file);

    int ret = fs_open(&file, filename, FS_O_READ);
    if (ret < 0) {
        return ret;
    }

    ret = fs_seek(&file, (off_t)offset, FS_SEEK_SET);
    if (ret < 0) {
        fs_close(&file);
        return ret;
    }

    ret = fs_read(&file, buffer, buffer_length);
    if (ret < 0) {
        LOG_ERR("Failed to read from file %s: %d", filename, ret);
    } else {
        *bytes_read = (size_t)ret;
        LOG_DBG("Read %d bytes from file %s", ret, filename);
    }

    fs_close(&file);
    return ret;
}
