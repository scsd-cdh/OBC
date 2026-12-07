# pragma once
#include <stddef.h>
#include <stdint.h>


/**
 * @brief Handles a communication frame.
 * @param rx_buf The buffer containing the received data.
 * @param rx_len The length of the received data.
 * @param tx_buf The buffer to store the transmitted data.
 * @param tx_cap The capacity of the transmit buffer.
 * @param tx_len A pointer to store the length of the transmitted data.
 * @return 0 on success, -ERROR_CODE on failure.
 */
int comms_control_handle_frame(const uint8_t *rx_buf, size_t rx_len,
                               uint8_t *tx_buf, size_t tx_cap,
                               size_t *tx_len);

