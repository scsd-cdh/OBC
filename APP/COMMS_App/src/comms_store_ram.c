#include "comms_store.h"
#include <errno.h>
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
#define COMMS_STORE_LOG_CAPACITY (8U * 1024U)
#define COMMS_STORE_PAYLOAD_CAPACITY (8U * 1024U)
#define COMMS_STORE_IMAGE_CAPACITY (16U * 1024U)

#define COMMS_STORE_NUM_FILES 3

struct comms_store_fi {
    size_t head;
    size_t tail;
    size_t capacity;
    size_t size;
    FileCategory category;
    const char *filename;
};

// we might want to support more or less files in the future, so keep it flexible
// it's not really that flexible since this would get tough to support with 1000s of files, but we can always refactor as needed. best not to overengineer too early
// if we do want to stick to a fixed number of files we might just declare each one individually and use switch case for lookup.
// I'm not totally sold on any option at the moment. it's a stiff api
static struct comms_store_fi fis[COMMS_STORE_NUM_FILES];

// mount point
static struct fs_mount_t *s_mountpoint = &FS_FSTAB_ENTRY(PARTITION_NODE);

static void init_fi(FileCategory category, size_t capacity) 
{
    fis[category].head = 0;
    fis[category].tail = 0;
    fis[category].capacity = capacity;
    fis[category].size = 0;
    fis[category].category = category;
    fis[category].filename = file_category_to_str(category);
}

int comms_store_init(void)
{
    init_fi(FileCategory_logs, COMMS_STORE_LOG_CAPACITY);
    init_fi(FileCategory_payload, COMMS_STORE_PAYLOAD_CAPACITY);
    init_fi(FileCategory_image, COMMS_STORE_IMAGE_CAPACITY);

    int ret = fs_mount(s_mountpoint);
    if (ret < 0) {
        return ret;
    }

    struct fs_statvfs statbuf;
    ret = fs_statvfs(s_mountpoint->mnt_point, &statbuf);
    if (ret < 0) {
        int umnt = fs_unmount(s_mountpoint);
        return ret;
    }

    return ret;
}

int comms_store_write(FileCategory category, const uint8_t *data, size_t length)
{
    struct comms_store_fi* fi = &fis[category];
    if (fi == NULL || fi->filename == NULL) {
        return -EINVAL;
    }
    if (fi->size + length > fi->capacity) {
        return -ENOSPC;
    }

    struct fs_file_t file;
    fs_file_t_init(&file);

    int ret = fs_open(&file, fi->filename, FS_O_CREATE | FS_O_WRITE);
    if (ret < 0) {
        return ret;
    }

    // seek to tail
    ret = fs_seek(&file, (off_t)fi->tail, FS_SEEK_SET);
    if (ret < 0) {
        fs_close(&file);
        return ret;
    }
    
    // write to tail
    size_t first = MIN(length, fi->capacity - fi->tail);
    ret = fs_write(&file, data, first);
    if (ret < 0) {
        fs_close(&file);
        return ret;
    }

    // write the rest if needed
    if (first < length) {
        // wrap around to the beginning of the file
        fs_seek(&file, 0, FS_SEEK_SET);
        ret = fs_write(&file, data + first, length - first);
        if (ret < 0) {
            fs_close(&file);
            return ret;
        }
    }

    fi->tail = (fi->tail + length) % fi->capacity;
    fi->size += length;

    fs_close(&file);
    return ret;
}

int comms_store_file_size(FileCategory category, size_t *size_out)
{
    const struct comms_store_fi* fi = &fis[category];
    if (fi == NULL || fi->filename == NULL || size_out == NULL) {
        return -EINVAL;
    }

    const char* filename = fi->filename;

    struct fs_dirent entry;
    int ret = fs_stat(filename, &entry);
    if (ret < 0) {
        return ret;
    }

    *size_out = entry.size;
    return 0;
}


// FIXME: This works if we want to always pop when we read, but we might want to read without popping for retry. I think what makes most sense is to pop only when the ring buffer is full, or periodically
//        another option could be to pop only when entries are successfully transmitted, sounds complicated though
int comms_store_read_chunk(FileCategory category, uint8_t *buffer, size_t buffer_length, size_t *bytes_read)
{
    struct comms_store_fi* fi = &fis[category];
    if (fi == NULL || fi->filename == NULL || buffer == NULL || bytes_read == NULL) {
        return -EINVAL;
    }

    *bytes_read = 0;

    if (fi->size == 0) {
        return -ENODATA;
    }

    if (buffer_length == 0) {
        return 0;
    }

    const size_t to_read = (buffer_length < fi->size) ? buffer_length : fi->size;

    struct fs_file_t file;
    fs_file_t_init(&file);

    int ret = fs_open(&file, fi->filename, FS_O_READ);
    if (ret < 0) {
        return ret;
    }

    // seek to head
    ret = fs_seek(&file, (off_t)fi->head, FS_SEEK_SET);
    if (ret < 0) {
        fs_close(&file);
        return ret;
    }

    // read from head
    size_t first = MIN(to_read, fi->capacity - fi->head);
    ret = fs_read(&file, buffer, first);
    if (ret < 0) {
        fs_close(&file);
        return ret;
    }

    // read the rest if needed
    if (first < to_read) {
        // wrap around to the beginning of the file
        fs_seek(&file, 0, FS_SEEK_SET);
        int second_read = fs_read(&file, buffer + first, to_read - first);
        if (second_read < 0) {
            fs_close(&file);
            return second_read;
        }
        ret = ret + second_read;
    }

    const size_t actual_read = (size_t)ret;
    *bytes_read = actual_read;
    fi->head = (fi->head + actual_read) % fi->capacity;
    fi->size -= actual_read;

    fs_close(&file);
    return ret;
}
