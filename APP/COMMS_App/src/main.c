#include <csp/csp_debug.h>
#include <string.h>
#include <unistd.h>
#include <stdlib.h>

#include <csp/csp.h>
#include <csp/drivers/usart.h>
#include <csp/drivers/can_socketcan.h>
#include <csp/interfaces/csp_if_zmqhub.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include "main.h"
#include "client.h"
#include "comms_sink.h"
#include "comms_store.h"
#include "server.h"


LOG_MODULE_REGISTER(main);

// Clean initialization storage variables at top of C block
unsigned int server_received = 0;
unsigned int run_duration_in_sec = 3; 

#if !defined(COMMS_MOCK_SERVER)
static void router_task(void * p1, void * p2, void * p3) {

	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	/* Here there be routing */
	while (1) {
		csp_route_work();
		/* FIX: Yield execution back to the OS so client/server tasks can run */
		k_msleep(1); 
	}
}
#endif

typedef struct {
	char name[CSP_IFLIST_NAME_MAX + 1];
	csp_usart_callback_t rx_callback;
	void * user_data;
	csp_usart_fd_t fd;
	struct k_thread rx_thread;
	int cbuf_len;
	uint8_t cbuf[CONFIG_CSP_UART_RX_BUFFER_LENGTH + 1];
} usart_context_t;


K_THREAD_DEFINE(p_server_thread, 4096,
				server_task, NULL, NULL, NULL,
				0, 0, K_TICKS_FOREVER);

K_THREAD_DEFINE(p_client_thread, 2048,
				client_task, NULL, NULL, NULL,
				0, 0, K_TICKS_FOREVER);

#if !defined(COMMS_MOCK_SERVER)
K_THREAD_DEFINE(p_router_thread, 2048,
				router_task, NULL, NULL, NULL,
				0, 0, K_TICKS_FOREVER);
#endif


/* main - initialization of COMMS subsystems, CSP, and server/client tasks */
int main(int argc, char * argv[]) {

	LOG_INF("Starting main");

	int rc = comms_store_init();
	if (rc != 0) {
		LOG_ERR("comms_store_init failed: %d", rc);
		return rc;
	}

	/* Starts the CDH <-> COMMS LFP UART link on DT_ALIAS(cdh_link) (uart2).
	 * NOTE: When COMMS_MOCK_SERVER=OFF, server.c should use DT_ALIAS(transmitter)
	 * (uart4) rather than uart2 to avoid colliding with cdh_link. */
	rc = comms_sink_start();
	if (rc != 0) {
		LOG_ERR("comms_sink_start failed: %d", rc);
		return rc;
	}

#if !defined(COMMS_MOCK_SERVER)
	LOG_INF("Initialising CSP");

	/* Init CSP */
	csp_init();

	/* Start router */
	k_thread_start(p_router_thread);
#endif

	/* Start server thread */
	k_thread_start(p_server_thread);
	// csp_if_lo.is_default = 1;

	/* Start client thread */
	//k_thread_start(p_client_thread);
	return 0;
}
