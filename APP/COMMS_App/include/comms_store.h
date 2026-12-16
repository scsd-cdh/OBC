#pragma once
#include <stddef.h>
#include <stdint.h>
#include "asn1/comms.h"

#define COMMS_STORE_LOG_PATH     "/lfs/log"
#define COMMS_STORE_PAYLOAD_PATH "/lfs/payload"
#define COMMS_STORE_IMAGE_PATH   "/lfs/image"

#define COMMS_STORE_RECORD_SYNC        0xA5U
#define COMMS_STORE_RECORD_HEADER_SIZE 3U /* [sync:1][len:2 little-endian] */
#define COMMS_STORE_RECORD_CRC_SIZE    2U /* [crc16:2 little-endian over len+payload] */
#define COMMS_STORE_RECORD_OVERHEAD    (COMMS_STORE_RECORD_HEADER_SIZE + COMMS_STORE_RECORD_CRC_SIZE)

static inline const char *file_category_to_str(FileCategory category)
{
    switch (category) {
    case FileCategory_logs:
        return COMMS_STORE_LOG_PATH;
    case FileCategory_payload:
        return COMMS_STORE_PAYLOAD_PATH;
    case FileCategory_image:
        return COMMS_STORE_IMAGE_PATH;
    default:
        break;
    }
    return NULL;
}

int comms_store_init(void);

int comms_store_write(FileCategory category, const uint8_t *data, size_t length);

int comms_store_file_size(FileCategory category, size_t *size_out);

int comms_store_read_chunk(FileCategory category, size_t offset, uint8_t *buffer, size_t buffer_length, size_t *bytes_read);
