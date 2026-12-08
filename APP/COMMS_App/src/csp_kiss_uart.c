#include "csp_kiss_uart.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <csp/csp.h>
#include <csp/interfaces/csp_if_kiss.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/ring_buffer.h>

LOG_MODULE_REGISTER(csp_kiss_uart, LOG_LEVEL_INF);

#define KISS_RX_RING_SIZE    1024
#define KISS_RX_CHUNK_SIZE   64
#define KISS_RX_STACK_SIZE   1024
#define KISS_RX_PRIORITY     (-1)

RING_BUF_DECLARE(kiss_rx_ring, KISS_RX_RING_SIZE);
K_SEM_DEFINE(kiss_rx_sem, 0, 1);

static char kiss_ifname[CSP_IFLIST_NAME_MAX + 1];
static csp_iface_t kiss_iface;
static csp_kiss_interface_data_t kiss_ifdata;
static const struct device *kiss_uart_dev;

static int kiss_uart_tx(void *driver_data, const unsigned char *data, size_t data_length)
{
    const struct device *dev = (const struct device *)driver_data;

    for (size_t i = 0; i < data_length; i++) {
        uart_poll_out(dev, data[i]);
    }

    return CSP_ERR_NONE;
}

static void kiss_uart_isr(const struct device *dev, void *user_data)
{
    ARG_UNUSED(user_data);

    if (!uart_irq_update(dev)) {
        return;
    }

    bool got_data = false;

    while (uart_irq_rx_ready(dev)) {
        uint8_t buf[32];
        int n = uart_fifo_read(dev, buf, sizeof(buf));
        if (n <= 0) {
            break;
        }

        uint32_t written = ring_buf_put(&kiss_rx_ring, buf, (uint32_t)n);
        if (written < (uint32_t)n) {
            kiss_iface.drop++;
        }
        if (written > 0) {
            got_data = true;
        }
    }

    if (got_data) {
        k_sem_give(&kiss_rx_sem);
    }
}

static void kiss_rx_task(void *p1, void *p2, void *p3)
{
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    uint8_t chunk[KISS_RX_CHUNK_SIZE];

    while (true) {
        k_sem_take(&kiss_rx_sem, K_FOREVER);

        uint32_t n;
        while ((n = ring_buf_get(&kiss_rx_ring, chunk, sizeof(chunk))) > 0) {
            csp_kiss_rx(&kiss_iface, chunk, n, NULL);
        }
    }
}

K_THREAD_DEFINE(kiss_rx_thread, KISS_RX_STACK_SIZE,
                kiss_rx_task, NULL, NULL, NULL,
                KISS_RX_PRIORITY, 0, K_TICKS_FOREVER);

int csp_kiss_uart_init(const struct device *uart_dev,
                       const char *ifname,
                       uint16_t addr,
                       csp_iface_t **out_iface)
{
    if (uart_dev == NULL || !device_is_ready(uart_dev)) {
        LOG_ERR("KISS UART device not ready");
        return CSP_ERR_DRIVER;
    }

    if (kiss_uart_dev != NULL) {
        LOG_ERR("KISS UART already initialized");
        return CSP_ERR_ALREADY;
    }

    const char *name = (ifname != NULL) ? ifname : CSP_IF_KISS_DEFAULT_NAME;
    memset(&kiss_iface, 0, sizeof(kiss_iface));
    memset(&kiss_ifdata, 0, sizeof(kiss_ifdata));
    strncpy(kiss_ifname, name, sizeof(kiss_ifname) - 1);
    kiss_ifname[sizeof(kiss_ifname) - 1] = '\0';

    kiss_iface.name = kiss_ifname;
    kiss_iface.addr = addr;
    kiss_iface.driver_data = (void *)uart_dev;
    kiss_iface.interface_data = &kiss_ifdata;
    kiss_ifdata.tx_func = kiss_uart_tx;

    int res = csp_kiss_add_interface(&kiss_iface);
    if (res != CSP_ERR_NONE) {
        LOG_ERR("csp_kiss_add_interface failed: %d", res);
        return res;
    }

    ring_buf_reset(&kiss_rx_ring);
    k_sem_reset(&kiss_rx_sem);

    int rc = uart_irq_callback_user_data_set(uart_dev, kiss_uart_isr, NULL);
    if (rc != 0) {
        LOG_ERR("uart_irq_callback_user_data_set failed: %d", rc);
        return CSP_ERR_DRIVER;
    }

    kiss_uart_dev = uart_dev;
    k_thread_start(kiss_rx_thread);
    uart_irq_rx_enable(uart_dev);

    if (out_iface != NULL) {
        *out_iface = &kiss_iface;
    }

    LOG_INF("Interrupt-driven KISS interface [%s] ready on %s (addr=%u)",
            kiss_ifname, uart_dev->name, (unsigned)addr);
    return CSP_ERR_NONE;
}
