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
#include <string.h>

#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

#include "comms_sink.h"
#include "comms_store.h"
#include "asn1/comms.h"

LOG_MODULE_REGISTER(comms_control, LOG_LEVEL_INF);

static void dispatch_command(const CommsCommand *cmd, CommsResponse *resp)
{
    resp->commandId = cmd->commandId;

    switch (cmd->request.kind) {
    case cdh_PRESENT: {
        LOG_INF("Forwarding command to CDH: cmdId=%u", (unsigned int)cmd->commandId);

        CdhCommandResponse cdh_resp;
        CdhCommandResponse_Initialize(&cdh_resp);

        const CdhCommandRequest cdh_request = {
            .commandId = cmd->commandId,
            .origin = CommandOrigin_ground,
            .requestTime = 0, // FIXME: use get_unix_time()
            .command = cmd->request.u.cdh,
        };

        const int rc = comms_sink_send_command(&cdh_request, &cdh_resp, K_MSEC(1000));
        if (rc == -ETIMEDOUT) {
            LOG_WRN("CDH command timed out: cmdId=%u", (unsigned int)cmd->commandId);
            resp->result = CommandResult_timeout;
            break;
        }
        if (rc != 0) {
            LOG_ERR("Failed to forward command to CDH: cmdId=%u rc=%d",
                    (unsigned int)cmd->commandId, rc);
            resp->result = CommandResult_rejected;
            break;
        }

        resp->result = cdh_resp.result;
        if (cdh_resp.exist.modeStatus) {
            resp->exist.responseBody = 1;
            resp->responseBody.kind = modeStatus_PRESENT;
            resp->responseBody.u.modeStatus = cdh_resp.modeStatus;
        }
        if (cdh_resp.exist.detail) {
            const size_t n = MIN((size_t)cdh_resp.detail.nCount, sizeof(resp->detail.arr));
            resp->exist.detail = 1;
            resp->detail.nCount = (int)n;
            memcpy(resp->detail.arr, cdh_resp.detail.arr, n);
        }
        break;
    }
    case readFileChunk_PRESENT: {
        const FileChunkRequest *req = &cmd->request.u.readFileChunk;
        const char *filename = file_category_to_str(req->category);

        LOG_DBG("Reading file chunk from %s: categoryId=%d, maxBytes=%u, offset=%u",
                filename, (int)req->category, (unsigned int)req->maxBytes, (unsigned int)req->offset);

        if (filename == NULL) {
            LOG_WRN("Invalid file category=%d (cmdId=%u)",
                    (int)req->category, (unsigned int)cmd->commandId);
            resp->result = CommandResult_rejected;
            break;
        }

        size_t total_bytes = 0;
        int rc = comms_store_file_size(req->category, &total_bytes);
        if (rc == -ENOENT) {
            /* File has not been created yet; treat as empty queue. */
            total_bytes = 0;
        } else if (rc < 0) {
            LOG_WRN("Failed to stat file %s (categoryId=%d, cmdId=%u): rc=%d",
                    filename, (int)req->category, (unsigned int)cmd->commandId, rc);
            resp->result = CommandResult_rejected;
            break;
        }

        const size_t max_read = MIN((size_t)req->maxBytes, sizeof(resp->responseBody.u.fileChunk.data.arr));
        size_t bytes_read = 0;
        if (total_bytes > 0) {
            rc = comms_store_read_chunk(req->category, req->offset, resp->responseBody.u.fileChunk.data.arr, max_read, &bytes_read);
            if (rc == -ENODATA) {
                /* Ring buffer is currently empty; return an empty chunk. */
                bytes_read = 0;
                total_bytes = 0;
            } else if (rc < 0) {
                LOG_WRN("Failed to read file chunk: categoryId=%d (cmdId=%u) rc=%d",
                        (int)req->category, (unsigned int)cmd->commandId, rc);
                resp->result = CommandResult_rejected;
                break;
            }
        }

        LOG_DBG("Read %zu/%zu bytes from category=%d (cmdId=%u)",
                bytes_read, total_bytes, (int)req->category, (unsigned int)cmd->commandId);
        if (bytes_read > 0) {
            LOG_HEXDUMP_DBG(resp->responseBody.u.fileChunk.data.arr, bytes_read, "file chunk data");
        }

        resp->result = CommandResult_ok;

        resp->exist.responseBody = 1;
        resp->responseBody.kind = fileChunk_PRESENT;

        FileChunkResponse *chunk = &resp->responseBody.u.fileChunk;
        chunk->category = req->category;
        chunk->offset = req->offset;
        chunk->totalBytes = (FileChunkResponse_totalBytes)total_bytes;
        chunk->data.nCount = (int)bytes_read;
        break;
    }
    case listFiles_PRESENT:
        /* TODO: List stored LittleFS files via comms_store_list_files() */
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

int comms_control_handle_payload(const uint8_t *rx_buf, size_t rx_len,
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
