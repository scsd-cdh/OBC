#include "comms_sink.h"
#include "zephyr/logging/log.h"
#include "uart/uart_transport.h"

#include <lfp/stream.h>

LOG_MODULE_REGISTER(comms_sink, LOG_LEVEL_DBG);

#if DT_NODE_HAS_STATUS(DT_ALIAS(cdh_link), okay)
static const struct device *cdh_link = DEVICE_DT_GET(DT_ALIAS(cdh_link));
#else
#error "Unsupported board: cdh_link devicetree alias is not defined"
#endif

#define COMMAND_BODY_BUFFER_SIZE 256
#define COMMAND_RX_BACKOFF_MS    10

static bool command_on_header(const lfp_header_t *header, void *user_data)
{
    ARG_UNUSED(user_data);

    LOG_DBG("COMMS sink header: length=%d initiator=%d target=%d endpoint=%d",
            header->encoded_length,
            header->initiator,
            header->target,
            header->endpoint);
    return true;
}

// This is where we decide what to do with incoming messages from CDH
static void command_on_message(
    const lfp_header_t *header,
    const uint8_t *body,
    uint16_t body_length,
    void *user_data
)
{
    ARG_UNUSED(user_data);

    // FIXME: just logging for now, here is where the COMMS sink would decide what to do with incoming messages from CDH
    LOG_DBG("COMMS sink message: length=%d initiator=%d target=%d endpoint=%d body_length=%u",
            header->encoded_length,
            header->initiator,
            header->target,
            header->endpoint,
            body_length);

    // TODO: Store logs and results
    // TODO: Handle incoming mode commands
    //         important: beaconing / safe / comms or transmission
    // TODO: ???
}

static void command_on_error(lfp_code_t reason, void *user_data)
{
    ARG_UNUSED(user_data);

    LOG_ERR("COMMS sink error: reason=%s", lfp_code_to_string(reason));
}


static void comms_sink_task(void * p1, void * p2, void * p3)
{
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    static uint8_t body_buffer[COMMAND_BODY_BUFFER_SIZE];
    static lfp_stream_ctx_t stream;

    lfp_stream_init(
        &stream,
        body_buffer,
        sizeof(body_buffer),
        command_on_header,
        command_on_message,
        command_on_error,
        NULL
    );

    LOG_INF("COMMS sink thread started");

    while (1)
    {
        uint8_t byte;
        const int ret = uart_transport_read(&byte, sizeof(byte), K_FOREVER);

        if (ret <= 0) {
            // FIXME: actually handle runtime errors, look into static atomic_t last_err, comms_sink_get_last_error() and event queue pattern (common zephyr error handling patterns)
            if (ret < 0) {
                LOG_WRN("Failed to read from UART2: %d", ret);
            }
            // Never spin
            k_msleep(COMMAND_RX_BACKOFF_MS);
            continue;
        }

        lfp_stream_update(&stream, byte);
    }
}

K_THREAD_DEFINE(p_comms_sink_thread, 1024, comms_sink_task, NULL, NULL, NULL,
        3, 0, K_TICKS_FOREVER);

int comms_sink_start(void)
{

    int ret = uart_transport_open(cdh_link);
    // FIXME: retry?
    if (ret != 0) {
        LOG_ERR("Failed to open UART2: %d", ret);
        return ret;
    }

    k_thread_start(p_comms_sink_thread);
    return 0;
}
