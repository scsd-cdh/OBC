#include "cdh_comms.h"

#include <errno.h>

#include <asn1/_systems.h>
#include <asn1/comms.h>
#include <lfp/stream.h>
#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include "threads.h"

LOG_MODULE_REGISTER(cdh_comms);

int cdh_comms_fwd_lfp_msg(
    const asn1_lfp_decode_data_t *data,
    uint8_t *send_buf,
    size_t send_buf_size
)
{
    return lfp_encode(
        data->p_header->initiator,
        data->p_header->target,
        data->p_header->endpoint,
        data->p_header->direction,
        data->p_body,
        data->body_length,
        send_buf,
        send_buf_size
    );
}

int cdh_comms_enqueue_log_telemetry(SystemId source_id, const CdhLogBody *body)
{
    if (body == NULL) {
        return -EINVAL;
    }

    uint8_t encode_buf[ASN1_LFP_SEND_BUF_SIZE(CdhLogTelemetry)];
    const CdhLogTelemetry log_telemetry = {
        .timestamp = 0xdeadbeef, // placeholder until get_unix_time() is implemented
        .sourceId = source_id,
        .data = *body,
    };

    const uint32_t encoded_size = ASN1_LFP_SERIALIZE(
        cdhSystemId, commsSystemId, CdhLogTelemetry,
        encode_buf, sizeof(encode_buf), log_telemetry);
    if (!encoded_size) {
        LOG_WRN("Failed to serialize CdhLogTelemetry (src=%u kind=%d): a:%d l:%d",
                source_id, body->kind,
                ASN1_LFP_ERROR_CODE.asn1, ASN1_LFP_ERROR_CODE.lfp);
        return -EIO;
    }

    const int enqueue_ret = cdh_telemetry_enqueue(encode_buf, encoded_size);
    if (enqueue_ret != 0) {
        LOG_WRN("Failed to queue CdhLogTelemetry (src=%u kind=%d): %d",
                source_id, body->kind, enqueue_ret);
    }
    return enqueue_ret;
}
