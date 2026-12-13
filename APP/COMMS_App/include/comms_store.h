#pragma once
#include <stddef.h>
#include <stdint.h>

#define COMMS_STORE_LOG_PATH     "/lfs/log"
#define COMMS_STORE_PAYLOAD_PATH "/lfs/payload"
#define COMMS_STORE_IMAGE_PATH   "/lfs/image"

int comms_store_mount(void);

int comms_store_write(const char *filename, const uint8_t *data, size_t length);

int comms_store_file_size(const char *filename, size_t *size_out);

int comms_store_read_chunk(const char *filename, size_t offset, uint8_t *buffer, size_t buffer_length, size_t *bytes_read);
