#include <csp/csp_debug.h>
#include <string.h>
#include <unistd.h>
#include <stdlib.h>

#include <csp/csp.h>
#include <csp/drivers/usart.h>
#include <csp/drivers/can_socketcan.h>
#include <csp/csp_rtable.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/printk.h>

#include "main.h"


LOG_MODULE_REGISTER(client);

void client_task(void * p1, void * p2, void * p3) {
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    LOG_INF("Client task started");

    // Add interface
    const char * kiss_device = DEVICE_DT_NAME(DT_ALIAS(uart2));

    csp_iface_t * client_iface = NULL;
    csp_usart_conf_t conf = {
        .device = kiss_device,
        .baudrate = 9600,
        .databits = 8,
        .stopbits = 1,
        .paritysetting = 0,
    };
    int error = csp_usart_open_and_add_kiss_interface(&conf, "UART_CLIENT", MY_CLIENT_ADDRESS, &client_iface);
    if (error != CSP_ERR_NONE || client_iface == NULL) {
        LOG_INF("Failed to add KISS interface [%s], error: %d\n", kiss_device, error);
        exit(1);
    }

    LOG_INF("Interface registered: %s, address: %u", client_iface->name, client_iface->addr);

    csp_iflist_print();

    // address, netmask, iface, via
    int rtable_error = csp_rtable_set(MY_SERVER_ADDRESS, -1, client_iface, CSP_NO_VIA_ADDRESS);
    if (rtable_error != CSP_ERR_NONE) {
        LOG_INF("Failed to add rtable entry, error: %d\n", rtable_error);
        exit(1);
    }

    LOG_INF("Route set in rtable");

    csp_rtable_print();

    unsigned int count = 'A';  // Counts up using ascii characters

    while (1) {

        /* Send ping to server, timeout 1000 mS, ping size 100 bytes */
        int result = csp_ping(MY_SERVER_ADDRESS, 10000, 100, CSP_O_NONE);
        LOG_INF("Ping address: %u, result %d [mS]", MY_SERVER_ADDRESS, result);
        (void) result;

        /* Send data packet (string) to server */

        /* 1. Connect to host on 'MY_SERVER_ADDRESS', port MY_SERVER_PORT with regular UDP-like protocol and 1000 ms timeout */
        csp_conn_t * conn = csp_connect(CSP_PRIO_NORM, MY_SERVER_ADDRESS, MY_SERVER_PORT, 10000, CSP_O_NONE);
        if (conn == NULL) {
            /* Connect failed */
            LOG_INF("Connection failed");
            return;
        }

        /* 2. Get packet buffer for message/data */
        csp_packet_t * packet = csp_buffer_get(100);
        if (packet == NULL) {
            LOG_INF("Failed to get buffer");
            csp_close(conn);
        }

        /* 3. Copy data to packet */
        memcpy(packet->data, "Hello world ", 12);
        memcpy(packet->data + 12, &count, 1);
        memset(packet->data + 13, 0, 1);

        LOG_INF("Sent %c to server", count);

        count++;

        //memcpy(packet->data, "A", 1);
        //memset(packet->data + 1, 0, 1);

        /* 4. Set packet length */
        packet->length = (strlen((char *) packet->data)); /* include the 0 termination */

        /* 5. Send packet */
        csp_send(conn, packet);

        csp_packet_t *packet_recv;
        packet_recv = csp_read(conn, 5000);
        if (packet_recv != NULL) {
            LOG_INF("Packet received on MY_CLIENT_PORT: %s", (char *) packet_recv->data);
            csp_buffer_free(packet_recv);
        } else {
            LOG_INF("nope, nothing");
        }


        csp_iflist_print();  // Shows "frame" counter going up if CRC error

        /* 6. Close connection */
        csp_close(conn);
    }

}