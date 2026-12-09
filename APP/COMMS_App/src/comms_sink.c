#include "comms_sink.h"

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zephyr/logging/log.h>

#include "asn1/_systems.h"
#include "asn1_lfp.h"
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
#define COMMS_SINK_STACK_SIZE    2048
#define CDH_RESP_QUEUE_DEPTH     2

K_MUTEX_DEFINE(cmd_req_mutex);

K_MSGQ_DEFINE(cdh_resp_q, sizeof(CdhCommandResponse), CDH_RESP_QUEUE_DEPTH, 4);

static void handle_cdh_cmd_response(const CdhCommandResponse *decoded,
                                    const asn1_lfp_decode_data_t *data)
{
    ARG_UNUSED(data);

    if (k_msgq_put(&cdh_resp_q, decoded, K_NO_WAIT) != 0) {
        LOG_WRN("CDH response queue full, dropping cmdId=%u",
                (unsigned int)decoded->commandId);
    }
}

static void handle_decode_error(int error_code, const asn1_lfp_decode_data_t *data)
{
    LOG_WRN("ASN.1 decode failed: err=%d target=%u endpoint=%u dir=%u len=%u",
            error_code,
            data->p_header->target,
            data->p_header->endpoint,
            data->p_header->direction,
            data->body_length);
}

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

    LOG_DBG("COMMS sink message: length=%d initiator=%d target=%d endpoint=%d dir=%d body_length=%u",
            header->encoded_length,
            header->initiator,
            header->target,
            header->endpoint,
            header->direction,
            body_length);

    const asn1_lfp_decode_data_t decode_data = {
        .p_header = header,
        .p_body = body,
        .body_length = body_length,
        .p_ctx = NULL,
        .p_on_error_cb = handle_decode_error,
    };

    // if it is a response from CDH to a command from groundstation, put it in the message queue via handle_cdh_cmd_response() so comms_sink_send_command() can read it.
    if (ASN1_LFP_HANDLE_MSG(decode_data, cdhSystemId, CdhCommandResponse, handle_cdh_cmd_response)) {
        return;
    }

    // TODO: Store incoming logs/payload data via comms_store
    // TODO: Handle incoming CdhModeNotification (and send CdhModeNotificationAck)
    LOG_DBG("Unhandled LFP message: compositeId=0x%04x", lfp_composite_id(header));
}

static void command_on_error(lfp_code_t reason, void *user_data)
{
    ARG_UNUSED(user_data);

    LOG_ERR("COMMS sink error: reason=%s", lfp_code_to_string(reason));
}

static void comms_sink_task(void *p1, void *p2, void *p3)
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

    while (1) {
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

K_THREAD_DEFINE(p_comms_sink_thread, COMMS_SINK_STACK_SIZE, comms_sink_task,
                NULL, NULL, NULL, 3, 0, K_TICKS_FOREVER);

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

int comms_sink_send_command(const CdhCommandRequest *req,
                            CdhCommandResponse *resp,
                            k_timeout_t timeout)
{
    if (req == NULL || resp == NULL) {
        return -EINVAL;
    }

    if (k_current_get() == p_comms_sink_thread) {
        return -EDEADLK;
    }

    const k_timepoint_t end = sys_timepoint_calc(timeout);

    // guard against multiple threads sending commands at the same time. tx_buf is static
    int ret = k_mutex_lock(&cmd_req_mutex, sys_timepoint_timeout(end));
    if (ret != 0) {
        return -ETIMEDOUT;
    }

    static uint8_t tx_buf[ASN1_LFP_SEND_BUF_SIZE(CdhCommandRequest)];
    const uint32_t tx_len = ASN1_LFP_SERIALIZE(
        commsSystemId, cdhSystemId, CdhCommandRequest,
        tx_buf, sizeof(tx_buf), *req
    );
    if (tx_len == 0) {
        LOG_ERR("Failed to serialize CdhCommandRequest: lfp=%d asn1=%d",
                (int)ASN1_LFP_ERROR_CODE.lfp, ASN1_LFP_ERROR_CODE.asn1);
        k_mutex_unlock(&cmd_req_mutex);
        return -EIO;
    }

    // Clear the response queue so we don't accidentally read a stale response from a previous command
    k_msgq_purge(&cdh_resp_q);

    ret = uart_transport_write(cdh_link, tx_buf, tx_len);
    if (ret < 0) {
        LOG_ERR("Failed to write CdhCommandRequest over UART: %d", ret);
        k_mutex_unlock(&cmd_req_mutex);
        return ret;
    }

    // if we send multiple commands in a row before cdh has time to respond (cdh busy during first command, we send a second before it has time to respond to the first)
    // response would then come into the messsage queue out of order, so we need to loop until we get the response with the matching commandId.
    // in this scenario the first command times out, and is flushed on the next call to comms_sink_send_command() (k_msgq_purge).
    while (1) {
        ret = k_msgq_get(&cdh_resp_q, resp, sys_timepoint_timeout(end));
        if (ret != 0) {
            ret = -ETIMEDOUT;
            break;
        }
        if (resp->commandId == req->commandId) {
            ret = 0;
            break;
        }
        LOG_WRN("Ignoring stale CDH response cmdId=%u (expected %u)",
                (unsigned int)resp->commandId, (unsigned int)req->commandId);
    }

    k_mutex_unlock(&cmd_req_mutex);
    return ret;
}
