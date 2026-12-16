#include "comms_store.h"
#include <errno.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>
#include "zephyr/fs/fs.h"
#include "zephyr/logging/log.h"

/// TODO: Synchronization is not implemented yet! threads can read and write at the same time!

LOG_MODULE_REGISTER(comms_store);

// flash device
#define PARTITION_NODE DT_NODELABEL(lfs1)
#if DT_NODE_EXISTS(PARTITION_NODE)
FS_FSTAB_DECLARE_ENTRY(PARTITION_NODE);
#else
#error "Unsupported board: flash partition node is not defined"
#endif


// FIXME: temporary arbitrary file cap for ring buffer based on 32KiB ram simulation size
#define COMMS_STORE_LOG_CAPACITY (8u * 1024u)
#define COMMS_STORE_PAYLOAD_CAPACITY (8U * 1024U)
#define COMMS_STORE_IMAGE_CAPACITY (16U * 1024U)

#define COMMS_STORE_NUM_FILES 3

struct comms_store_fi {
    size_t head_seq;
    size_t tail_seq;
    size_t capacity;
    FileCategory category;
    const char *filename;
};

// we might want to support more or less files in the future, so keep it flexible
// it's not really that flexible since this would get tough to support with 1000s of files, but we can always refactor as needed. best not to overengineer too early
// if we do want to stick to a fixed number of files we might just declare each one individually and use switch case for lookup.
// I'm not totally sold on any option at the moment. it's a stiff api
static struct comms_store_fi fis[COMMS_STORE_NUM_FILES];

K_MUTEX_DEFINE(s_store_mutex);

// mount point
static struct fs_mount_t *s_mountpoint = &FS_FSTAB_ENTRY(PARTITION_NODE);

static struct comms_store_fi *get_fi(FileCategory category)
{
    const size_t idx = (size_t)category;
    if (idx >= COMMS_STORE_NUM_FILES) {
        return NULL;
    }

    struct comms_store_fi *fi = &fis[idx];
    if (fi->filename == NULL || fi->capacity == 0) {
        return NULL;
    }
    return fi;
}

static void init_fi(FileCategory category, size_t capacity) 
{
    fis[category].head_seq = 0;
    fis[category].tail_seq = 0;
    fis[category].capacity = capacity;
    fis[category].category = category;
    fis[category].filename = file_category_to_str(category);
}

int comms_store_init(void)
{
    k_mutex_lock(&s_store_mutex, K_FOREVER);

    init_fi(FileCategory_logs, COMMS_STORE_LOG_CAPACITY);
    init_fi(FileCategory_payload, COMMS_STORE_PAYLOAD_CAPACITY);
    init_fi(FileCategory_image, COMMS_STORE_IMAGE_CAPACITY);

    int ret = fs_mount(s_mountpoint);
    if (ret < 0) {
        k_mutex_unlock(&s_store_mutex);
        return ret;
    }

    struct fs_statvfs statbuf;
    ret = fs_statvfs(s_mountpoint->mnt_point, &statbuf);
    if (ret < 0) {
        (void)fs_unmount(s_mountpoint);
        k_mutex_unlock(&s_store_mutex);
        return ret;
    }

    k_mutex_unlock(&s_store_mutex);
    return 0;
}

int comms_store_write(FileCategory category, const uint8_t *data, size_t length)
{
    if (length > 0 && data == NULL) {
        return -EINVAL;
    }

    k_mutex_lock(&s_store_mutex, K_FOREVER);

    struct comms_store_fi *fi = get_fi(category);
    if (fi == NULL) {
        k_mutex_unlock(&s_store_mutex);
        return -EINVAL;
    }

    if (length == 0) {
        k_mutex_unlock(&s_store_mutex);
        return 0;
    }

    if (length > fi->capacity) {
        k_mutex_unlock(&s_store_mutex);
        return -ENOSPC;
    }

    struct fs_file_t file;
    fs_file_t_init(&file);

    int ret = fs_open(&file, fi->filename, FS_O_CREATE | FS_O_WRITE);
    if (ret < 0) {
        k_mutex_unlock(&s_store_mutex);
        return ret;
    }

    // seek to tail
    size_t file_offset = fi->tail_seq % fi->capacity;
    ret = fs_seek(&file, (off_t)file_offset, FS_SEEK_SET);
    if (ret < 0) {
        fs_close(&file);
        k_mutex_unlock(&s_store_mutex);
        return ret;
    }
    
    // write to tail
    size_t first = MIN(length, fi->capacity - file_offset);
    ret = fs_write(&file, data, first);
    if (ret < 0 || (size_t)ret != first) {
        fs_close(&file);
        k_mutex_unlock(&s_store_mutex);
        return (ret < 0) ? ret : -EIO;
    }

    // write the rest if needed
    if (first < length) {
        // wrap around to the beginning of the file
        ret = fs_seek(&file, 0, FS_SEEK_SET);
        if (ret < 0) {
            fs_close(&file);
            k_mutex_unlock(&s_store_mutex);
            return ret;
        }
        const size_t second = length - first;
        ret = fs_write(&file, data + first, second);
        if (ret < 0 || (size_t)ret != second) {
            fs_close(&file);
            k_mutex_unlock(&s_store_mutex);
            return (ret < 0) ? ret : -EIO;
        }
    }

    fi->tail_seq += length;
    if (fi->tail_seq - fi->head_seq > fi->capacity) {
        // if we wrote more than the capacity, move head forward to maintain ring buffer
        fi->head_seq = fi->tail_seq - fi->capacity;
    }

    fs_close(&file);
    k_mutex_unlock(&s_store_mutex);
    return 0;
}

int comms_store_file_size(FileCategory category, size_t *size_out)
{
    if (size_out == NULL) {
        return -EINVAL;
    }

    k_mutex_lock(&s_store_mutex, K_FOREVER);

    const struct comms_store_fi *fi = get_fi(category);
    if (fi == NULL) {
        k_mutex_unlock(&s_store_mutex);
        return -EINVAL;
    }

    *size_out = fi->tail_seq - fi->head_seq;
    k_mutex_unlock(&s_store_mutex);
    return 0;
}

int comms_store_read_chunk(FileCategory category, size_t offset, uint8_t *buffer, size_t buffer_length, size_t *bytes_read, size_t *actual_offset_out)
{
    if (buffer == NULL || bytes_read == NULL) {
        return -EINVAL;
    }

    *bytes_read = 0;

    k_mutex_lock(&s_store_mutex, K_FOREVER);

    struct comms_store_fi *fi = get_fi(category);
    if (fi == NULL) {
        k_mutex_unlock(&s_store_mutex);
        return -EINVAL;
    }

    if (offset >= fi->tail_seq) {
        if (actual_offset_out != NULL) {
            *actual_offset_out = fi->tail_seq;
        }
        k_mutex_unlock(&s_store_mutex);
        return 0;
    }

    if (offset < fi->head_seq) {
        // requested offset is before the head, so we can only read from head
        offset = fi->head_seq;
    }

    if (actual_offset_out != NULL) {
        *actual_offset_out = offset;
    }

    if (buffer_length == 0) {
        k_mutex_unlock(&s_store_mutex);
        return 0;
    }

    struct fs_file_t file;
    fs_file_t_init(&file);

    int ret = fs_open(&file, fi->filename, FS_O_READ);
    if (ret < 0) {
        k_mutex_unlock(&s_store_mutex);
        return ret;
    }

    // seek to head
    size_t file_offset = offset % fi->capacity;
    ret = fs_seek(&file, (off_t)file_offset, FS_SEEK_SET);
    if (ret < 0) {
        fs_close(&file);
        k_mutex_unlock(&s_store_mutex);
        return ret;
    }

    const size_t to_read = MIN(buffer_length, fi->tail_seq - offset);
    const size_t first = MIN(to_read, fi->capacity - file_offset);
    // read from head
    ret = fs_read(&file, buffer, first);
    if (ret < 0) {
        fs_close(&file);
        k_mutex_unlock(&s_store_mutex);
        return ret;
    }

    size_t actual_read = (size_t)ret;

    // read the rest if needed
    if (first < to_read && actual_read == first) {
        // wrap around to the beginning of the file
        ret = fs_seek(&file, 0, FS_SEEK_SET);
        if (ret < 0) {
            fs_close(&file);
            k_mutex_unlock(&s_store_mutex);
            return ret;
        }
        int second_read = fs_read(&file, buffer + first, to_read - first);
        if (second_read < 0) {
            fs_close(&file);
            k_mutex_unlock(&s_store_mutex);
            return second_read;
        }
        actual_read += (size_t)second_read;
    }

    *bytes_read = actual_read;
    fs_close(&file);
    k_mutex_unlock(&s_store_mutex);
    return 0;
}
