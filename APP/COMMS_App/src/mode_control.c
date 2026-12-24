#include "mode_control.h"

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <asn1/comms.h>
#include <asn1/_systems.h>
#include <asn1_lfp.h>
#include <lfp/stream.h>
#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include "uart/uart_transport.h"

LOG_MODULE_REGISTER(comms_mode_control);

#define MODE_RESPONSE_TIMEOUT_MS 5000
#define MODE_RESPONSE_BODY_SIZE  32

static const struct device *const comms_uart = DEVICE_DT_GET(DT_ALIAS(uart2));
K_MUTEX_DEFINE(mode_request_lock);

struct mode_response_context {
    bool received;
    bool accepted;
    bool invalid;
    enum obc_mode current_mode;
};

static bool mode_response_on_header(const lfp_header_t *header, void *user_data)
{
    ARG_UNUSED(user_data);

    return header->initiator == commsSystemId &&
           header->target == cdhSystemId &&
           header->direction == LFP_DIRECTION_RESPONSE &&
           header->endpoint == (lfpIdCOMMSModeChangeResponse & 0xFE);
}

static void mode_response_decode_error(int error_code,
                                       const asn1_lfp_decode_data_t *data)
{
    ARG_UNUSED(data);
    LOG_WRN("Mode change confirmation ASN.1 decode failed: %d", error_code);
}

static void mode_response_decoded(COMMSModeChangeResponse *response,
                                  asn1_lfp_decode_data_t *data)
{
    struct mode_response_context *context = data->p_ctx;
    if (response->currentMode > OBC_MODE_LAB) {
        context->invalid = true;
        return;
    }

    context->received = true;
    context->accepted = response->accepted;
    context->current_mode = (enum obc_mode)response->currentMode;
}

static void mode_response_on_message(const lfp_header_t *header,
                                     const uint8_t *body,
                                     uint16_t body_length,
                                     void *user_data)
{
    struct mode_response_context *context = user_data;
    COMMSModeChangeResponse response = {0};
    asn1_lfp_decode_data_t data = {
        .p_header = header,
        .p_body = body,
        .body_length = body_length,
        .p_ctx = context,
        .p_on_error_cb = mode_response_decode_error,
    };

    if (ASN1_LFP_HANDLE_EXPOSED_MSG(data, cdhSystemId,
                                    COMMSModeChangeResponse, response,
                                    mode_response_decoded) &&
        !data.decoded) {
        context->invalid = true;
    }
}

static void mode_response_stream_error(lfp_code_t error, void *user_data)
{
    ARG_UNUSED(user_data);
    LOG_WRN("Mode change confirmation LFP stream error: %d", error);
}

int comms_request_mode(enum obc_mode requested_mode, enum obc_mode *confirmed_mode)
{
    if (confirmed_mode == NULL ||
        requested_mode < OBC_MODE_BOOT ||
        requested_mode > OBC_MODE_LAB) {
        return -EINVAL;
    }

    int ret = k_mutex_lock(&mode_request_lock, K_FOREVER);
    if (ret != 0) {
        return ret;
    }

    uint8_t request_buffer[ASN1_LFP_SEND_BUF_SIZE(COMMSModeChangeRequest)];
    const COMMSModeChangeRequest request = {
        .requestedMode = requested_mode,
    };
    const uint32_t request_size = ASN1_LFP_SERIALIZE(
        commsSystemId, cdhSystemId, COMMSModeChangeRequest,
        request_buffer, sizeof(request_buffer), request);
    if (request_size == 0) {
        LOG_ERR("Failed to serialize mode change request: asn1=%d lfp=%d",
                ASN1_LFP_ERROR_CODE.asn1, ASN1_LFP_ERROR_CODE.lfp);
        ret = -EBADMSG;
        goto out;
    }

    ret = uart_transport_write(comms_uart, request_buffer, request_size);
    if (ret < 0) {
        LOG_ERR("Failed to send mode change request: %d", ret);
        goto out;
    }

    struct mode_response_context context = {0};
    lfp_stream_ctx_t stream;
    uint8_t body_buffer[MODE_RESPONSE_BODY_SIZE];
    lfp_stream_init(&stream, body_buffer, sizeof(body_buffer),
                    mode_response_on_header, mode_response_on_message,
                    mode_response_stream_error, &context);

    const int64_t deadline = k_uptime_get() + MODE_RESPONSE_TIMEOUT_MS;
    while (!context.received && !context.invalid) {
        if (k_uptime_get() >= deadline) {
            ret = -ETIMEDOUT;
            goto out;
        }

        uint8_t byte;
        ret = uart_transport_read(&byte, sizeof(byte), K_MSEC(100));
        if (ret < 0) {
            LOG_ERR("Failed to receive mode change confirmation: %d", ret);
            goto out;
        }
        if (ret > 0) {
            lfp_stream_update(&stream, byte);
        }
    }

    if (context.invalid) {
        ret = -EBADMSG;
        goto out;
    }

    *confirmed_mode = context.current_mode;
    ret = context.accepted ? 0 : -ECANCELED;

out:
    k_mutex_unlock(&mode_request_lock);
    return ret;
}
