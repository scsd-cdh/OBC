#pragma once

#include <asn1/comms.h>
#include <asn1_lfp.h>
#include <stddef.h>
#include <stdint.h>
#include <zephyr/device.h>
#include <zephyr/kernel.h>

#if DT_NODE_HAS_STATUS(DT_ALIAS(transmitter), okay)
static const struct device *transmitter = DEVICE_DT_GET(DT_ALIAS(transmitter));
#else
#error "Unsupported board: transmitter devicetree alias is not defined"
#endif

int cdh_comms_fwd_lfp_msg(
    const asn1_lfp_decode_data_t *data,
    uint8_t *send_buf,
    size_t send_buf_size
);

int cdh_comms_enqueue_log_telemetry(SystemId source_id, const CdhLogBody *body);

#define CDH_COMMS_ENQUEUE_LOG(source_id, field, value)             \
    cdh_comms_enqueue_log_telemetry((source_id), &(const CdhLogBody){ \
        .kind = field##_PRESENT,                                   \
        .u.field = (value),                                        \
    })
