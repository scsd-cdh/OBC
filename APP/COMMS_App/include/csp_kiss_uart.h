#pragma once

#include <stdint.h>

#include <csp/csp_interface.h>
#include <zephyr/device.h>

/**
 * @brief Register an interrupt-driven Zephyr UART interface for CSP KISS.
 *
 * Uses UART RX interrupts + a ring buffer instead of libcsp's polling
 * usart_zephyr.c driver so back-to-back bytes do not overrun single-byte
 * hardware RX registers (e.g. SAMV71 UART4).
 *
 * @param uart_dev  Zephyr UART device (must be ready).
 * @param ifname    CSP interface name (e.g. CSP_IF_KISS_DEFAULT_NAME).
 * @param addr      Local CSP node address for this interface.
 * @param out_iface Optional pointer receiving the registered csp_iface_t*.
 * @return CSP_ERR_NONE on success, or a negative CSP_ERR_* code on failure.
 */
int csp_kiss_uart_init(const struct device *uart_dev,
                       const char *ifname,
                       uint16_t addr,
                       csp_iface_t **out_iface);
