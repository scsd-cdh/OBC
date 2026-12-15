#include "comms_sink.h"

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <zephyr/logging/log.h>

#include "asn1/_systems.h"
#include "asn1/comms.h"
#include "asn1_lfp.h"
#include "uart/uart_transport.h"

#include <lfp/stream.h>

#include "comms_store.h"
#include "../../../MIDDLEWARE/LFP/crc.h"


LOG_MODULE_REGISTER(comms_sink);

// cdh link uart  device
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

static const char *system_id_to_str(SystemId id)
{
    if (id == groundSystemId) {
        return "ground";
    }
    if (id == cdhSystemId) {
        return "cdh";
    }
    if (id == bmsSystemId) {
        return "bms";
    }
    if (id == pdsSystemId) {
        return "pds";
    }
    if (id == commsSystemId) {
        return "comms";
    }
    return "unknown";
}

static const char *satellite_mode_to_str(SatelliteMode mode)
{
    switch (mode) {
    case SatelliteMode_unknown:    return "unknown";
    case SatelliteMode_boot:       return "boot";
    case SatelliteMode_safe:       return "safe";
    case SatelliteMode_detumble:   return "detumble";
    case SatelliteMode_standby:    return "standby";
    case SatelliteMode_uhfComm:    return "uhfComm";
    case SatelliteMode_beacon:     return "beacon";
    case SatelliteMode_imaging:    return "imaging";
    case SatelliteMode_inference:  return "inference";
    case SatelliteMode_laboratory: return "laboratory";
    case SatelliteMode_sBandComm:  return "sBandComm";
    case SatelliteMode_fault:      return "fault";
    default: break;
    }
    return "invalid";
}

static const char *satellite_mode_change_reason_to_str(ModeChangeReason reason)
{
    switch (reason) {
    case ModeChangeReason_unknown:          return "unknown";
    case ModeChangeReason_groundCommand:    return "groundCommand";
    case ModeChangeReason_autonomousSafe:   return "autonomousSafe";
    case ModeChangeReason_batteryRecovered: return "batteryRecovered";
    case ModeChangeReason_detumbleComplete: return "detumbleComplete";
    case ModeChangeReason_commWindow:       return "commWindow";
    case ModeChangeReason_commTimeout:      return "commTimeout";
    case ModeChangeReason_payloadComplete:  return "payloadComplete";
    case ModeChangeReason_fault:            return "fault";
    default: break;
    }
    return "invalid";
}

static const char *cdh_log_kind_to_str(CdhLogBody_selection kind)
{
    switch (kind) {
    case bmsPower_PRESENT:       return "bmsPower";
    case bmsTemperature_PRESENT: return "bmsTemperature";
    case pdsConverter_PRESENT:   return "pdsConverter";
    case pdsHealthCheck_PRESENT: return "pdsHealthCheck";
    case pdsSystem_PRESENT:      return "pdsSystem";
    default: break;
    }
    return "unknown";
}

static const char *unixtime_to_str(UnixTime ts, char *buf, size_t buf_size)
{
    if (ts == 0U) {
        return "unset";
    }

    const time_t t = (time_t)ts;
    struct tm tm_utc;

    if (gmtime_r(&t, &tm_utc) == NULL) {
        snprintf(buf, buf_size, "%u", (unsigned int)ts);
        return buf;
    }

    snprintf(buf, buf_size, "%04d-%02d-%02dT%02d:%02d:%02dZ",
             tm_utc.tm_year + 1900,
             tm_utc.tm_mon + 1,
             tm_utc.tm_mday,
             tm_utc.tm_hour,
             tm_utc.tm_min,
             tm_utc.tm_sec);
    return buf;
}

static void log_bms_pack(const BMSBatteryPackStatus *pack, int pack_id)
{
    LOG_DBG("  pack%d: V=%u Idraw=%u Ichg=%u OC=%u | cellA: V=%u OV=%u UV=%u | cellB: V=%u OV=%u UV=%u",
            pack_id,
            (unsigned int)pack->voltage,
            (unsigned int)pack->currentDraw,
            (unsigned int)pack->currentCharge,
            (unsigned int)pack->overcurrent,
            (unsigned int)pack->cellA.voltage,
            (unsigned int)pack->cellA.overvoltage,
            (unsigned int)pack->cellA.undervoltage,
            (unsigned int)pack->cellB.voltage,
            (unsigned int)pack->cellB.overvoltage,
            (unsigned int)pack->cellB.undervoltage);
}

static void log_cdh_log_body(const CdhLogBody *body)
{
    switch (body->kind) {
    case bmsPower_PRESENT:
        log_bms_pack(&body->u.bmsPower.batteryPack1, 1);
        log_bms_pack(&body->u.bmsPower.batteryPack2, 2);
        break;

    case bmsTemperature_PRESENT: {
        const BMSTemperatureStatusResponse *t = &body->u.bmsTemperature;

        LOG_DBG("  thermistors (mC): T1=%ld T2=%ld T3=%ld T4=%ld T5=%ld T6=%ld T7=%ld T8=%ld",
                (long)t->thermistors.arr[0],
                (long)t->thermistors.arr[1],
                (long)t->thermistors.arr[2],
                (long)t->thermistors.arr[3],
                (long)t->thermistors.arr[4],
                (long)t->thermistors.arr[5],
                (long)t->thermistors.arr[6],
                (long)t->thermistors.arr[7]);
        break;
    }

    case pdsConverter_PRESENT: {
        const PDSConverterMonitorResponse *c = &body->u.pdsConverter;

        LOG_DBG("  converter (raw): int5v=%u reg5v=%u convA=%u convB=%u temp=%u",
                (unsigned int)c->int5vVs,
                (unsigned int)c->reg5vVs,
                (unsigned int)c->converterA5vVs,
                (unsigned int)c->converterB5vVs,
                (unsigned int)c->temperatureSense);
        break;
    }

    case pdsHealthCheck_PRESENT: {
        const PDSHealthCheckResponse *h = &body->u.pdsHealthCheck;
        uint8_t hash[ARRAY_SIZE(h->hash.arr)];

        for (size_t i = 0; i < ARRAY_SIZE(hash); ++i) {
            hash[i] = (uint8_t)h->hash.arr[i];
        }
        LOG_HEXDUMP_DBG(hash, sizeof(hash), "  healthCheck hash:");
        break;
    }

    case pdsSystem_PRESENT: {
        const PDSSystemStatusResponse *s = &body->u.pdsSystem;

        LOG_DBG("  pdsSystem: version=%u uptime=0x%08x",
                (unsigned int)s->version,
                (unsigned int)s->uptime);
        break;
    }

    default:
        LOG_WRN("  unknown CdhLogBody kind=%d", (int)body->kind);
        break;
    }
}

static void handle_cdh_mode_notification(const CdhModeNotification *decoded,
                                         const asn1_lfp_decode_data_t *data)
{
    ARG_UNUSED(data);
    const CdhModeStatus *status = &decoded->status;
    char changed_at_buf[32];

    LOG_DBG("Received CdhModeNotification: commandId=%u, currentMode=%s, previousMode=%s, reason=%s, changedAt=%s, cdhUptimeSeconds=%u, valid=%s",
            status->exist.commandId ? (unsigned int)status->commandId : 0U,
            satellite_mode_to_str(status->currentMode),
            satellite_mode_to_str(status->previousMode),
            satellite_mode_change_reason_to_str(status->reason),
            unixtime_to_str(status->changedAt, changed_at_buf, sizeof(changed_at_buf)),
            (unsigned int)status->cdhUptimeSeconds,
            status->valid ? "true" : "false");
}

static void handle_cdh_log_telemetry(const CdhLogTelemetry *decoded,
                                     const asn1_lfp_decode_data_t *data)
{
    const CdhLogBody *telemetry = &decoded->data;
    char timestamp_buf[32];

    LOG_DBG("Received CdhLogTelemetry: timestamp=%s, source=%s(%u), kind=%s -- storing to LittleFS",
            unixtime_to_str(decoded->timestamp, timestamp_buf, sizeof(timestamp_buf)),
            system_id_to_str(decoded->sourceId),
            (unsigned int)decoded->sourceId,
            cdh_log_kind_to_str(telemetry->kind));
    log_cdh_log_body(telemetry);

    if (data->body_length == 0 ||
        data->body_length > CdhLogTelemetry_REQUIRED_BYTES_FOR_ENCODING) {
        LOG_ERR("Invalid CdhLogTelemetry encoded length: %u (max=%u)",
                (unsigned int)data->body_length,
                (unsigned int)CdhLogTelemetry_REQUIRED_BYTES_FOR_ENCODING);
        return;
    }

    // Framed log record: [sync:1][len:2 LE][uPER payload:len][crc16:2 LE over len+payload]
    uint8_t store_buf[COMMS_STORE_RECORD_OVERHEAD + CdhLogTelemetry_REQUIRED_BYTES_FOR_ENCODING];
    const size_t record_size = COMMS_STORE_RECORD_OVERHEAD + (size_t)data->body_length;

    store_buf[0] = COMMS_STORE_RECORD_SYNC;
    store_buf[1] = (uint8_t)(data->body_length & 0xFFU);
    store_buf[2] = (uint8_t)(data->body_length >> 8);
    memcpy(store_buf + COMMS_STORE_RECORD_HEADER_SIZE, data->p_body, data->body_length);

    const uint16_t crc = lfp_crc16(store_buf + 1, 2U + (size_t)data->body_length);
    store_buf[COMMS_STORE_RECORD_HEADER_SIZE + data->body_length] = (uint8_t)(crc & 0xFFU);
    store_buf[COMMS_STORE_RECORD_HEADER_SIZE + data->body_length + 1] = (uint8_t)(crc >> 8);

    if (comms_store_write(FileCategory_logs, store_buf, record_size) < 0) {
        LOG_ERR("Failed to write log to LittleFS");
    }
}

static void handle_cdh_payload_telemetry(const CdhPayloadTelemetry *decoded,
                                         const asn1_lfp_decode_data_t *data)
{
    ARG_UNUSED(data);
    const PayloadEntryBody *telemetry = &decoded->data;
    char timestamp_buf[32];

    LOG_DBG("Received CdhPayloadTelemetry: timestamp=%s, source=%s(%u), placeholder=%u",
            unixtime_to_str(decoded->timestamp, timestamp_buf, sizeof(timestamp_buf)),
            system_id_to_str(decoded->sourceId),
            (unsigned int)decoded->sourceId,
            (unsigned int)telemetry->placeholder);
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

    // TODO: Handle incoming CdhModeNotification (and send CdhModeNotificationAck)
    if (ASN1_LFP_HANDLE_MSG(decode_data, commsSystemId, CdhModeNotification, handle_cdh_mode_notification)) {
        return;
    }

    // Put incoming CDH telemetry messages into LittleFS for later retrieval by groundstation
    if (ASN1_LFP_HANDLE_MSG(decode_data, commsSystemId, CdhLogTelemetry, handle_cdh_log_telemetry)) {
        return;
    }

    if (ASN1_LFP_HANDLE_MSG(decode_data, commsSystemId, CdhPayloadTelemetry, handle_cdh_payload_telemetry)) {
        return;
    }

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
