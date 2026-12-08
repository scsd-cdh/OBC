#include "main.h"

#include <stdlib.h>
#include <csp/csp.h>
#include <csp/interfaces/csp_if_kiss.h>
#include <csp/interfaces/csp_if_lo.h>
#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include "csp_kiss_uart.h"
#include "server.h"
#include "test_client.h"

LOG_MODULE_REGISTER(main);

static void router_task(void * p1, void * p2, void * p3) {
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	/* Here there be routing */
	while (1) {
		csp_route_work();
	}
}

K_THREAD_DEFINE(p_router_thread, 1024,
                router_task, NULL, NULL, NULL,
                0, 0, K_TICKS_FOREVER);

int main(void) {
	const struct device * kiss_dev = DEVICE_DT_GET(DT_ALIAS(transmitter));

	LOG_INF("Initialising CSP");

	csp_conf.version = 1;

	/* Init CSP */
	csp_init();

	/* Start router */
	k_thread_start(p_router_thread);

	/* Add interrupt-driven KISS UART interface */
	csp_iface_t * p_iface = NULL;
	const int error = csp_kiss_uart_init(kiss_dev, CSP_IF_KISS_DEFAULT_NAME,
	                                     SERVER_ADDRESS, &p_iface);
	if (error != CSP_ERR_NONE) {
		LOG_ERR("failed to add KISS interface [%s], error: %d", kiss_dev->name, error);
		exit(1);
	}
	p_iface->is_default = 1;
	// csp_if_lo.is_default = 1;

	/* Start server thread */
	start_server();

	/* Start client thread */
	// start_client();
}
