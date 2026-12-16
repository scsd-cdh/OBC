#include "server.h"

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/toolchain.h>

#include "asn1/comms.h"
#include "comms_control.h"
#include "comms_sink.h"
#include "comms_store.h"
#include "../../../MIDDLEWARE/LFP/crc.h"

LOG_MODULE_REGISTER(server_mock);

#define MOCK_SERVER_STACK_SIZE    4096
#define MOCK_SERVER_PRIORITY      0
#define MOCK_RESP_BUF_SIZE        256
#define MOCK_FILE_CHUNK_MAX_BYTES 160U
#define MOCK_LOG_RECORD_MAX_SIZE  (COMMS_STORE_RECORD_OVERHEAD + CdhLogTelemetry_REQUIRED_BYTES_FOR_ENCODING)
#define MOCK_STREAM_BUF_SIZE      (MOCK_FILE_CHUNK_MAX_BYTES + MOCK_LOG_RECORD_MAX_SIZE)


static uint8_t stream_buf[MOCK_STREAM_BUF_SIZE];
static size_t stream_len = 0;
static uint32_t stream_base_offset = 0;
static uint32_t next_read_offset = 0;


static inline double bms_adc_to_float(const uint16_t val) {
    return ((double)val * 3.3) / (1 << 12);
}

static inline void print_batt_pack(const BMSBatteryPackStatus * p_pack, const int pack_id) {
    LOG_INF(
        "Battery %d:\n\tVoltage: %.3f | Current Draw: %.3f | Current Charge: %.3f | Overcurrent: %d\n"
        "\tCell A:\n\t\tVoltage: %.3f\n\t\tOV/UV: %d/%d\n"
        "\tCell B:\n\t\tVoltage: %.3f\n\t\tOV/UV: %d/%d",
        pack_id,
        bms_adc_to_float(p_pack->voltage), bms_adc_to_float(p_pack->currentDraw),
        bms_adc_to_float(p_pack->currentCharge),
        p_pack->overcurrent,

        bms_adc_to_float(p_pack->cellA.voltage),
        p_pack->cellA.overvoltage, p_pack->cellA.undervoltage,

        bms_adc_to_float(p_pack->cellB.voltage),
        p_pack->cellB.overvoltage, p_pack->cellB.undervoltage
    );
}

static void print_cdh_log_body(const CdhLogBody *body)
{
    switch (body->kind) {
    case CdhLogBody_NONE:
        LOG_INF("  kind=NONE");
        break;
    case bmsPower_PRESENT: {
        const BMSPowerStatusResponse *p_power = &body->u.bmsPower;
        LOG_INF("  kind=BMS_POWER");
        print_batt_pack(&p_power->batteryPack1, 1);
        print_batt_pack(&p_power->batteryPack2, 2);
        break;
    }

    case bmsTemperature_PRESENT: {
        const BMSTemperatureStatusResponse *p_status = &body->u.bmsTemperature;
        LOG_INF("  kind=BMS_TEMPERATURE");
        LOG_INF(
            "BMS Temperature Status: "
            "T1=%u T2=%u T3=%u T4=%u T5=%u T6=%u T7=%u T8=%u",
            p_status->thermistors.arr[0],
            p_status->thermistors.arr[1],
            p_status->thermistors.arr[2],
            p_status->thermistors.arr[3],
            p_status->thermistors.arr[4],
            p_status->thermistors.arr[5],
            p_status->thermistors.arr[6],
            p_status->thermistors.arr[7]
        );
        break;
    }
    case pdsConverter_PRESENT: {
        const PDSConverterMonitorResponse *p_converter = &body->u.pdsConverter;
        LOG_INF("  kind=PDS_CONVERTER");
        LOG_INF("  converter (raw): int5v=%u reg5v=%u convA=%u convB=%u temp=%u",
                (unsigned int)p_converter->int5vVs,
                (unsigned int)p_converter->reg5vVs,
                (unsigned int)p_converter->converterA5vVs,
                (unsigned int)p_converter->converterB5vVs,
                (unsigned int)p_converter->temperatureSense);
        break;
    }
    case pdsHealthCheck_PRESENT: {
        const PDSHealthCheckResponse *p_status = &body->u.pdsHealthCheck;
        uint8_t hash[sizeof(p_status->hash.arr) / sizeof(p_status->hash.arr[0])];

        for (size_t i = 0; i < sizeof(hash); ++i) {
            hash[i] = (uint8_t)p_status->hash.arr[i];
        }

        LOG_INF("  kind=PDS_HEALTHCHECK");
        LOG_HEXDUMP_INF(hash, sizeof(hash), "PDS Health Check Hash:");
        break;
    }
    case pdsSystem_PRESENT: {
        const PDSSystemStatusResponse *p_status = &body->u.pdsSystem;
        LOG_INF("  kind=PDS_SYSTEM");
        LOG_INF(
            "PDS System Status:\n\tVersion: %d\n\tUptime: 0x%x",
            p_status->version,
            p_status->uptime
        );
        break;
    }
    }
}

static size_t decode_stream(const uint8_t *data, size_t length, uint32_t base_offset)
{
    LOG_INF("Decoding stream data (len=%u, base_offset=%u)",
            (unsigned int)length, (unsigned int)base_offset);

    size_t i = 0;
    size_t skipped = 0;
    uint32_t skipped_start_offset = 0;

    while (i < length) {
        if (data[i] != COMMS_STORE_RECORD_SYNC) {
            if (skipped == 0) {
                skipped_start_offset = base_offset + (uint32_t)i;
            }
            skipped++;
            i++;
            continue;
        }

        if (skipped > 0) {
            LOG_WRN("Skipped %u unexpected byte(s) starting at offset %u",
                    (unsigned int)skipped, (unsigned int)skipped_start_offset);
            skipped = 0;
        }

        if (i + COMMS_STORE_RECORD_HEADER_SIZE > length) {
            break;
        }

        const uint16_t record_len =
            (uint16_t)data[i + 1] | ((uint16_t)data[i + 2] << 8);
        if (record_len == 0 || record_len > CdhLogTelemetry_REQUIRED_BYTES_FOR_ENCODING) {
            LOG_WRN("Invalid record length %u at offset %u, resyncing",
                    (unsigned int)record_len, (unsigned int)(base_offset + i));
            i++;
            continue;
        }

        const size_t total_record_size = COMMS_STORE_RECORD_OVERHEAD + (size_t)record_len;
        if (i + total_record_size > length) {
            LOG_DBG("Partial record at offset %u (need %u bytes, have %u)",
                    (unsigned int)(base_offset + i),
                    (unsigned int)total_record_size,
                    (unsigned int)(length - i));
            break;
        }

        const uint8_t *payload = data + i + COMMS_STORE_RECORD_HEADER_SIZE;
        const uint16_t expected_crc =
            (uint16_t)payload[record_len] | ((uint16_t)payload[record_len + 1] << 8);
        const uint16_t actual_crc = lfp_crc16(data + i + 1, 2U + (size_t)record_len);
        if (actual_crc != expected_crc) {
            LOG_WRN("CRC mismatch at offset %u (got 0x%04X, expected 0x%04X), resyncing",
                    (unsigned int)(base_offset + i),
                    (unsigned int)actual_crc,
                    (unsigned int)expected_crc);
            i++;
            continue;
        }

        LOG_DBG("Record at offset %u: length=%u",
                (unsigned int)(base_offset + i), (unsigned int)record_len);
        LOG_HEXDUMP_DBG(payload, record_len, "Record data");

        struct BitStream_t bs;
        BitStream_AttachBuffer(&bs, (byte *)payload, (long)record_len);
        CdhLogTelemetry decoded;
        CdhLogTelemetry_Initialize(&decoded);
        int err = 0;
        if (!CdhLogTelemetry_Decode(&decoded, &bs, &err)) {
            LOG_ERR("Failed to decode CdhLogTelemetry at offset %u: err=%d",
                    (unsigned int)(base_offset + i), err);
        } else {
            LOG_INF("Decoded CdhLogTelemetry at offset %u: timestamp=%u sourceId=%u kind=%d",
                    (unsigned int)(base_offset + i),
                    (unsigned int)decoded.timestamp,
                    (unsigned int)decoded.sourceId,
                    (int)decoded.data.kind);
            print_cdh_log_body(&decoded.data);
        }

        i += total_record_size;
        k_yield();
    }

    if (skipped > 0) {
        LOG_WRN("Skipped %u unexpected byte(s) starting at offset %u",
                (unsigned int)skipped, (unsigned int)skipped_start_offset);
    }

    return i;
}

static void send_mock_cmd(const CommsCommand *cmd)
{
    static uint8_t req_buf[CommsCommand_REQUIRED_BYTES_FOR_ENCODING];
    static uint8_t resp_buf[MOCK_RESP_BUF_SIZE];
    static CommsResponse resp;

    BitStream bs;
    int err = 0;

    BitStream_Init(&bs, req_buf, (long)sizeof(req_buf));
    if (!CommsCommand_Encode(cmd, &bs, &err, TRUE)) {
        LOG_ERR("CommsCommand_Encode failed: err=%d", err);
        return;
    }

    const size_t req_len = (size_t)BitStream_GetLength(&bs);
    size_t resp_len = 0;

    const int rc = comms_control_handle_payload(req_buf, req_len,
                                                resp_buf, sizeof(resp_buf),
                                                &resp_len);
    if (rc != 0) {
        LOG_WRN("comms_control_handle_payload returned %d", rc);
        return;
    }

    if (resp_len == 0) {
        LOG_WRN("comms_control_handle_payload produced empty response");
        return;
    }

    BitStream_AttachBuffer(&bs, resp_buf, (long)resp_len);
    if (!CommsResponse_Decode(&resp, &bs, &err)) {
        LOG_ERR("CommsResponse_Decode failed: err=%d (resp_len=%u)", err, (unsigned int)resp_len);
        return;
    }

    LOG_DBG("cmdId=%u -> result=%d (hasBody=%u, hasDetail=%u)",
            (unsigned int)resp.commandId,
            (int)resp.result,
            (unsigned int)resp.exist.responseBody,
            (unsigned int)resp.exist.detail);

    if (resp.exist.responseBody && resp.responseBody.kind == modeStatus_PRESENT) {
        const CdhModeStatus *ms = &resp.responseBody.u.modeStatus;
        LOG_DBG("  modeStatus: cur=%d prev=%d reason=%d uptime=%us valid=%u",
                (int)ms->currentMode,
                (int)ms->previousMode,
                (int)ms->reason,
                (unsigned int)ms->cdhUptimeSeconds,
                (unsigned int)ms->valid);
    }

    if (resp.exist.detail && resp.detail.nCount > 0) {
        LOG_DBG("  detail: %.*s", resp.detail.nCount, (const char *)resp.detail.arr);
    }

    if (resp.exist.responseBody && resp.responseBody.kind == fileChunk_PRESENT) {
        const FileChunkResponse *chunk = &resp.responseBody.u.fileChunk;
        LOG_DBG("  fileChunk: category=%d offset=%u totalBytes=%u dataLen=%d",
                (int)chunk->category,
                (unsigned int)chunk->offset,
                (unsigned int)chunk->totalBytes,
                (int)chunk->data.nCount);
        LOG_HEXDUMP_DBG(chunk->data.arr, chunk->data.nCount, "file chunk data");

        const size_t chunk_len = (size_t)chunk->data.nCount;
        if (chunk->offset != next_read_offset) {
            LOG_WRN("Read offset jumped from %u to %u (wrap or reset), resetting carry-over buffer",
                    (unsigned int)next_read_offset, (unsigned int)chunk->offset);
            stream_len = 0;
            stream_base_offset = chunk->offset;
            next_read_offset = chunk->offset;
        }
        if (chunk_len > 0) {
            if (stream_len + chunk_len > sizeof(stream_buf)) {
                LOG_WRN("Stream carry-over buffer overflow (len=%u, chunk=%u), resetting",
                        (unsigned int)stream_len, (unsigned int)chunk_len);
                stream_len = 0;
            }
            if (stream_len == 0) {
                stream_base_offset = chunk->offset;
            }
            if (chunk_len <= sizeof(stream_buf)) {
                memcpy(stream_buf + stream_len, chunk->data.arr, chunk_len);
                stream_len += chunk_len;
            }
            next_read_offset = chunk->offset + (uint32_t)chunk_len;

            const size_t consumed = decode_stream(stream_buf, stream_len, stream_base_offset);
            if (consumed > 0) {
                const size_t remaining = stream_len - consumed;
                if (remaining > 0) {
                    memmove(stream_buf, stream_buf + consumed, remaining);
                }
                stream_len = remaining;
                stream_base_offset += (uint32_t)consumed;
            }
        }
    }
}

static void mock_server_task(void *p1, void *p2, void *p3)
{
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    LOG_INF("Mock server task started (CSP bypassed)");

    int mount_rc = comms_store_init();
    if (mount_rc != 0) {
        LOG_ERR("comms_store_init failed: %d", mount_rc);
        return;
    }

    const int sink_rc = comms_sink_start();
    if (sink_rc != 0) {
        LOG_ERR("comms_sink_start failed: %d", sink_rc);
        return;
    }

    uint32_t cmd_id = 1;
    while (1) {
#define NUM_CMDS 5
        CommsCommand cmd;
        CommsCommand_Initialize(&cmd);
        cmd.commandId = cmd_id++;

        switch (cmd.commandId % NUM_CMDS) {
        case 1:
            cmd.request.kind = cdh_PRESENT;
            cmd.request.u.cdh.kind = getMode_PRESENT;
            cmd.request.u.cdh.u.getMode = 0;
            break;
        case 2:
            cmd.request.kind = cdh_PRESENT;
            cmd.request.u.cdh.kind = setMode_PRESENT;
            cmd.request.u.cdh.u.setMode.requestedMode = SatelliteMode_uhfComm;
            cmd.request.u.cdh.u.setMode.reason = ModeChangeReason_groundCommand;
            break;
        case 3:
            cmd.request.kind = cdh_PRESENT;
            cmd.request.u.cdh.kind = setTime_PRESENT;
            cmd.request.u.cdh.u.setTime = 1765200000U + cmd.commandId;
            break;
        case 4:
            cmd.request.kind = readFileChunk_PRESENT;
            cmd.request.u.readFileChunk.category = FileCategory_logs;
            cmd.request.u.readFileChunk.offset = next_read_offset;
            cmd.request.u.readFileChunk.maxBytes = MOCK_FILE_CHUNK_MAX_BYTES;

            break;
        default:
            cmd.request.kind = cdh_PRESENT;
            cmd.request.u.cdh.kind = nop_PRESENT;
            cmd.request.u.cdh.u.nop = 0;
            break;
        }

        send_mock_cmd(&cmd);
        k_sleep(K_SECONDS(3));
    }
}

K_THREAD_DEFINE(p_mock_server_thread, MOCK_SERVER_STACK_SIZE,
                mock_server_task, NULL, NULL, NULL,
                MOCK_SERVER_PRIORITY, 0, K_TICKS_FOREVER);

void start_server(void)
{
    k_thread_start(p_mock_server_thread);
}
