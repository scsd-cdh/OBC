#pragma once
#include <stddef.h>
#include <stdint.h>


/**
 * @brief Handles an incoming CSP packet payload.
 * @param rx_buf The buffer containing the received payload bytes.
 * @param rx_len The length of the received payload.
 * @param tx_buf The buffer to store the encoded response payload.
 * @param tx_cap The capacity of the transmit buffer.
 * @param tx_len A pointer to store the length of the encoded response payload.
 * @return 0 on success, -ERROR_CODE on failure.
 */
int comms_control_handle_payload(const uint8_t *rx_buf, size_t rx_len,
                                 uint8_t *tx_buf, size_t tx_cap,
                                 size_t *tx_len);
