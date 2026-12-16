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

/**
 * Convert a file category to its corresponding string PATH representation.
 * @param category asn1 file category
 * @return the string path corresponding to the category, or NULL if the category is invalid
 */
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

/**
 * @brief Initialize comms store, mounts filesystem and initializes ring buffer logic
 * @return 0 on success, negative errno on failure
 */
int comms_store_init(void);

/**
 * @brief Append data to the comms store, overwrite oldest data. ring buffer
 * @param category Asn1 file category to write to (file path is determined by category)
 * @param data raw data buffer to write
 * @param length length of data buffer
 * @return number of bytes written on success, negative errno on failure
 */
int comms_store_write(FileCategory category, const uint8_t *data, size_t length);

/**
 * @brief Get the size of a file in the comms store
 * @param category Asn1 file category
 * @param size_out pointer to where the size will be stored
 * @return 0 on success, negative errno on failure
 */
int comms_store_file_size(FileCategory category, size_t *size_out);

/**
 * @brief Read a chunk of data from a file in the comms store
 * @param category Asn1 file category
 * @param offset offset to start reading from
 * @param buffer buffer to read into
 * @param buffer_length length of the buffer
 * @param bytes_read pointer to where the number of bytes read will be stored
 * @param actual_offset_out pointer to where the actual offset will be stored
 * @return num bytes read on success, negative errno on failure
 */
int comms_store_read_chunk(FileCategory category, size_t offset, uint8_t *buffer, size_t buffer_length, size_t *bytes_read, size_t *actual_offset_out);
