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

LOG_MODULE_REGISTER(server);

static void handle_connection(csp_conn_t *conn) {
    int is_rdp = (csp_conn_flags(conn) & CSP_FRDP) != 0;
    int require_rdp = csp_conn_dport(conn) != CSP_PING;
    if (is_rdp != require_rdp) {
        csp_close(conn);
        return;
    }

    csp_packet_t *packet;
    while ((packet = csp_read(conn, 100)) != NULL) {
        switch (csp_conn_dport(conn)) {
            case MY_SERVER_PORT:
                LOG_INF("%.*s", packet->length, (char *)packet->data);
                LOG_HEXDUMP_INF(packet->data, packet->length, "Payload bytes:");
                /* TODO: Wire CSP payload handling into comms_control_handle_payload()
                 * (see send_mock_cmd() in server_mock.c for an end-to-end example):
                 *   1. Allocate a response csp_packet_t (CommsResponse_REQUIRED_BYTES_FOR_ENCODING <= CSP_BUFFER_SIZE).
                 *   2. Call comms_control_handle_payload(packet->data, packet->length, resp->data, CSP_BUFFER_SIZE, &tx_len).
                 *   3. Set resp->length = tx_len and csp_send(conn, resp).
                 */
                csp_buffer_free(packet);
                break;
            default:
                csp_service_handler(packet);
                break;
        }
    }
    LOG_INF("No more packets received.");

    csp_close(conn);
}

void server_task(void * p1, void * p2, void * p3) {
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    LOG_INF("Server task started");

    // Add interface
    // TODO: Switch to DT_ALIAS(transmitter) (uart4) so this does not collide with
    // comms_sink on DT_ALIAS(cdh_link) (uart2).
    const char * kiss_device = DEVICE_DT_NAME(DT_ALIAS(uart2));

    csp_iface_t * server_iface = NULL;
    csp_usart_conf_t conf = {
        .device = kiss_device,
        .baudrate = 9600,
        .databits = 8,
        .stopbits = 1,
        .paritysetting = 0,
    };
    int error = csp_usart_open_and_add_kiss_interface(&conf, "UART_SERVER", MY_SERVER_ADDRESS, &server_iface);
    if (error != CSP_ERR_NONE || server_iface == NULL) {
        LOG_INF("Failed to add KISS interface [%s], error: %d\n", kiss_device, error);
        exit(1);
    }

    LOG_INF("Interface registered: %s, address: %u", server_iface->name, server_iface->addr);


    // Print the list of interfaces (should see server_iface)
    csp_iflist_print();

    // address, netmask, iface, via
    int rtable_error = csp_rtable_set(MY_CLIENT_ADDRESS, -1, server_iface, CSP_NO_VIA_ADDRESS);
    if (rtable_error != CSP_ERR_NONE) {
        LOG_INF("Failed to add rtable entry, error: %d\n", rtable_error);
        exit(1);
    }

    LOG_INF("Route set in rtable");

    // Print routing table
    csp_rtable_print();



    csp_socket_t ping_sock = {0};
    error = csp_bind(&ping_sock, CSP_PING);
    if (error != CSP_ERR_NONE) {
        LOG_INF("Failed to bind ping socket, error: %d", error);
        exit(1);
    }
    error = csp_listen(&ping_sock, 10);
    if (error != CSP_ERR_NONE) {
        LOG_INF("Failed to listen on ping socket, error: %d", error);
        exit(1);
    }

    csp_socket_t rdp_sock = {0};
    rdp_sock.opts = CSP_SO_RDPREQ;
    error = csp_bind(&rdp_sock, CSP_ANY);
    if (error != CSP_ERR_NONE) {
        LOG_INF("Failed to bind RDP socket, error: %d", error);
        exit(1);
    }
    error = csp_listen(&rdp_sock, 10);
    if (error != CSP_ERR_NONE) {
        LOG_INF("Failed to listen on RDP socket, error: %d", error);
        exit(1);
    }

    /* Wait for connections and then process packets on the connection */
    while (1) {
        csp_conn_t *conn = csp_accept(&ping_sock, 20);
        if (conn != NULL) {
            handle_connection(conn);
        }

        conn = csp_accept(&rdp_sock, 20);
        if (conn != NULL) {
            handle_connection(conn);
        }
    }
}