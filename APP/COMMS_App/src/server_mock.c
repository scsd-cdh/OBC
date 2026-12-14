#include "server.h"

#include <errno.h>
#include <stddef.h>
#include <stdint.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/toolchain.h>

#include "asn1/comms.h"
#include "comms_control.h"
#include "comms_sink.h"
#include "comms_store.h"

LOG_MODULE_REGISTER(server_mock, LOG_LEVEL_INF);

#define MOCK_SERVER_STACK_SIZE 4096
#define MOCK_SERVER_PRIORITY   0
#define MOCK_RESP_BUF_SIZE     256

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
        LOG_ERR("CommsResponse_Decode failed: err=%d (resp_len=%zu)", err, resp_len);
        return;
    }

    LOG_INF("cmdId=%u -> result=%d (hasBody=%u, hasDetail=%u)",
            (unsigned int)resp.commandId,
            (int)resp.result,
            (unsigned int)resp.exist.responseBody,
            (unsigned int)resp.exist.detail);

    if (resp.exist.responseBody && resp.responseBody.kind == modeStatus_PRESENT) {
        const CdhModeStatus *ms = &resp.responseBody.u.modeStatus;
        LOG_INF("  modeStatus: cur=%d prev=%d reason=%d uptime=%us valid=%u",
                (int)ms->currentMode,
                (int)ms->previousMode,
                (int)ms->reason,
                (unsigned int)ms->cdhUptimeSeconds,
                (unsigned int)ms->valid);
    }

    if (resp.exist.detail && resp.detail.nCount > 0) {
        LOG_INF("  detail: %.*s", resp.detail.nCount, (const char *)resp.detail.arr);
    }
}

static void mock_server_task(void *p1, void *p2, void *p3)
{
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    LOG_INF("Mock server task started (CSP bypassed)");

    int mount_rc = comms_store_mount();
    if (mount_rc != 0) {
        LOG_ERR("comms_store_mount failed: %d", mount_rc);
        return;
    }

    const int sink_rc = comms_sink_start();
    if (sink_rc != 0) {
        LOG_ERR("comms_sink_start failed: %d", sink_rc);
        return;
    }

    uint32_t cmd_id = 1;
    while (1) {
        CommsCommand cmd;
        CommsCommand_Initialize(&cmd);
        cmd.commandId = cmd_id++;

        switch (cmd.commandId % 4) {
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
            cmd.request.u.readFileChunk.offset = 0;
            cmd.request.u.readFileChunk.maxBytes = 160;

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
