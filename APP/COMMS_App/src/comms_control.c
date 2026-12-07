/**
 * @file comms_control.c
 *
 * Control layer for incoming ground station commands.
 * This layer is responsible for parsing incoming commands, validating them, and
 * dispatching them to the appropriate subsystem or handler.
 */

#include "comms_control.h"

#include <errno.h>
#include <stddef.h>
#include <stdint.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include "asn1/comms.h"

LOG_MODULE_REGISTER(comms_control, LOG_LEVEL_INF);

#define COMMS_PROTOCOL_VERSION 1U

static void handle_ping(const CommsCommand *cmd, CommsResponse *resp)
{
    resp->result = CommandResult_ok;
    resp->exist.responseBody = 1;
    resp->responseBody.kind = pong_PRESENT;
    resp->responseBody.u.pong.nonce = cmd->request.u.ping.nonce;
    resp->responseBody.u.pong.protocolVersion = COMMS_PROTOCOL_VERSION;
    resp->responseBody.u.pong.commsUptimeSecs =
        (uint32_t)(k_uptime_get() / MSEC_PER_SEC);
}

static void dispatch_command(const CommsCommand *cmd, CommsResponse *resp)
{
    resp->commandId = cmd->commandId;

    switch (cmd->request.kind) {
    case ping_PRESENT:
        handle_ping(cmd, resp);
        break;
    case cdh_PRESENT:
        /* TODO: Forward to CDH via comms_sink_send_command() */
        resp->result = CommandResult_unsupported;
        break;
    default:
        LOG_WRN("Unsupported command kind=%d (cmdId=%u)",
                (int)cmd->request.kind,
                (unsigned int)cmd->commandId);
        resp->result = CommandResult_unsupported;
        break;
    }
}

int comms_control_handle_frame(const uint8_t *rx_buf, size_t rx_len,
                               uint8_t *tx_buf, size_t tx_cap,
                               size_t *tx_len)
{
    if (rx_buf == NULL || tx_buf == NULL || tx_len == NULL) {
        return -EINVAL;
    }

    *tx_len = 0;

    if (tx_cap < CommsResponse_REQUIRED_BYTES_FOR_ENCODING) {
        return -ENOSPC;
    }

    static CommsCommand cmd;
    static CommsResponse resp;
    BitStream bs;
    int err = 0;

    CommsCommand_Initialize(&cmd);
    CommsResponse_Initialize(&resp);

    BitStream_AttachBuffer(&bs, (byte *)rx_buf, (long)rx_len);
    if (!CommsCommand_Decode(&cmd, &bs, &err)) {
        LOG_WRN("CommsCommand_Decode failed: err=%d (rx_len=%zu)", err, rx_len);
        resp.commandId = 0;
        resp.result = CommandResult_malformed;
    } else {
        dispatch_command(&cmd, &resp);
    }

    BitStream_Init(&bs, tx_buf, (long)tx_cap);
    if (!CommsResponse_Encode(&resp, &bs, &err, TRUE)) {
        LOG_ERR("CommsResponse_Encode failed: err=%d", err);
        return -EIO;
    }

    *tx_len = (size_t)BitStream_GetLength(&bs);
    return 0;
}
