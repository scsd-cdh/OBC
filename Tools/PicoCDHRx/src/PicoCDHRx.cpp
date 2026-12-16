#include "PicoCDHRx.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/*
 * The LFP and ASN.1 libraries are plain C.  The ASN.1 headers already carry
 * their own extern "C" guards; the LFP headers do not, so wrap them here.
 */
extern "C" {
#include "asn1/_systems.h"
#include "asn1/asn1_lfp.h"
#include "asn1/bms.h"
#include "asn1/comms.h"
#include "asn1/pds.h"
#include "lfp.h"
#include "lfp/body.h"
#include "lfp/stream.h"
}

#define PICO_CDH_BODY_BUFFER 512
#define PICO_CDH_RX_HISTORY 64
#define PICO_CDH_DELAY_SLOTS 4

static const char *systemName(uint8_t id)
{
    if (id == groundSystemId) {
        return "GROUND";
    }
    if (id == cdhSystemId) {
        return "CDH";
    }
    if (id == bmsSystemId) {
        return "BMS";
    }
    if (id == pdsSystemId) {
        return "PDS";
    }
    if (id == commsSystemId) {
        return "COMMS";
    }
    return "?";
}

static const char *directionName(lfp_direction_t direction)
{
    return direction == LFP_DIRECTION_RESPONSE ? "response" : "request";
}

static const char *satelliteModeName(SatelliteMode mode)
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
    default:                       return "?";
    }
}

static const char *modeReasonName(ModeChangeReason reason)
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
    default:                                return "?";
    }
}

static const char *commandResultName(CommandResult res)
{
    switch (res) {
    case CommandResult_ok:           return "ok";
    case CommandResult_accepted:     return "accepted";
    case CommandResult_pending:      return "pending";
    case CommandResult_rejected:     return "rejected";
    case CommandResult_unsupported:  return "unsupported";
    case CommandResult_badState:     return "badState";
    case CommandResult_unauthorized: return "unauthorized";
    case CommandResult_timeout:      return "timeout";
    case CommandResult_storageFull:  return "storageFull";
    case CommandResult_busy:         return "busy";
    case CommandResult_malformed:    return "malformed";
    default:                         return "?";
    }
}

static const char *commandOriginName(CommandOrigin origin)
{
    switch (origin) {
    case CommandOrigin_ground: return "ground";
    case CommandOrigin_comms:  return "comms";
    default:                   return "?";
    }
}

struct DelayedReply {
    bool inUse;
    uint32_t sendAtMs;
    uint32_t len;
    uint8_t buf[ASN1_LFP_SEND_BUF_SIZE(CdhCommandResponse)];
};

struct Impl {
    Stream *link;
    Print *out;

    lfp_stream_ctx_t stream;
    uint8_t body[PICO_CDH_BODY_BUFFER];

    uint8_t history[PICO_CDH_RX_HISTORY];
    uint8_t historyNext;
    uint8_t historyCount;

    bool verbose;
    bool frameLog;
    bool quiet;
    bool ready;

    uint32_t frames;
    uint32_t errorCount;
    uint32_t rxBytes;
    uint32_t lastFrameMs;

    /* Mock CDH state */
    bool cdhMockMode;
    uint32_t replyDelayMs;
    SatelliteMode currentMode;
    SatelliteMode previousMode;
    ModeChangeReason reason;
    UnixTime changedAt;
    bool hasLastCmdId;
    CommandIdentifier lastCmdId;
    bool unixTimeSet;
    uint32_t unixBaseSec;
    uint32_t unixBaseMs;
    DelayedReply delayed[PICO_CDH_DELAY_SLOTS];

    void resetStream();
    void line(const char *fmt, ...);
    void printHex(const char *label, const uint8_t *data, size_t len);
    void formatVolts(uint16_t raw, char *buf, size_t len) const;

    UnixTime mockUnixNow() const;
    void fillModeStatus(CdhModeStatus &status) const;
    void queueOrSendReply(const CdhCommandResponse &resp);
    void flushDelayedReplies();

    void onHeader(const lfp_header_t *header);
    void onMessage(const lfp_header_t *header, const uint8_t *body,
                   uint16_t bodyLength);
    void onLfpError(lfp_code_t reason);
    void onAsn1Error(int code, const asn1_lfp_decode_data_t *data);
    void decode(asn1_lfp_decode_data_t *data);

    uint32_t encodeDummy(uint8_t *buf, uint32_t len, uint32_t placeholder);
    uint32_t encodeBmsPowerStatus(uint8_t *buf, uint32_t len,
                                  const PicoBmsPowerStatus &status);
    uint32_t encodeBmsTemperature(uint8_t *buf, uint32_t len,
                                  const int32_t thermistors[8]);
    uint32_t encodePdsSystemStatus(uint8_t *buf, uint32_t len, uint8_t version,
                                   uint32_t uptime);
    uint32_t encodePdsHealthCheck(uint8_t *buf, uint32_t len,
                                  const uint8_t hash[16]);
    uint32_t encodePdsConverter(uint8_t *buf, uint32_t len,
                                const PicoPdsConverterMonitor &monitor);
    uint32_t encodeCdhCommandRequest(uint8_t *buf, uint32_t len,
                                     const CdhCommandRequest &req);
    uint32_t encodeCdhCommandResponse(uint8_t *buf, uint32_t len,
                                      const CdhCommandResponse &resp);
    uint32_t encodeCdhModeNotification(uint8_t *buf, uint32_t len,
                                       const CdhModeNotification &notif);
    uint32_t encodeCdhLogPdsSystemStatus(uint8_t *buf, uint32_t len,
                                         uint8_t version, uint32_t uptime,
                                         uint32_t timestamp);

    bool writeFrame(const uint8_t *buf, uint32_t len, const char *name);
};

/* ------------------------------------------------------------------------- */
/* ASN.1 message handlers                                                    */
/* ------------------------------------------------------------------------- */

static void setDetailString(CdhCommandResponse &resp, const char *text)
{
    if (!text) {
        return;
    }
    size_t n = strlen(text);
    if (n > sizeof(resp.detail.arr)) {
        n = sizeof(resp.detail.arr);
    }
    resp.exist.detail = 1;
    resp.detail.nCount = (int)n;
    memcpy(resp.detail.arr, text, n);
}

static void handleCdhCommandRequest(CdhCommandRequest *payload,
                                    asn1_lfp_decode_data_t *data)
{
    Impl *self = static_cast<Impl *>(data->p_ctx);
    if (!self) {
        return;
    }

    const CdhCommand &cmd = payload->command;
    if (!self->quiet) {
        switch (cmd.kind) {
        case nop_PRESENT:
            self->line("[CDH RX] CdhCommandRequest cmdId=%lu origin=%s t=%lu cmd=nop",
                       (unsigned long)payload->commandId,
                       commandOriginName(payload->origin),
                       (unsigned long)payload->requestTime);
            break;
        case getMode_PRESENT:
            self->line("[CDH RX] CdhCommandRequest cmdId=%lu origin=%s t=%lu cmd=getMode",
                       (unsigned long)payload->commandId,
                       commandOriginName(payload->origin),
                       (unsigned long)payload->requestTime);
            break;
        case setMode_PRESENT:
            self->line("[CDH RX] CdhCommandRequest cmdId=%lu origin=%s t=%lu cmd=setMode(%s, reason=%s)",
                       (unsigned long)payload->commandId,
                       commandOriginName(payload->origin),
                       (unsigned long)payload->requestTime,
                       satelliteModeName(cmd.u.setMode.requestedMode),
                       modeReasonName(cmd.u.setMode.reason));
            break;
        case setTime_PRESENT:
            self->line("[CDH RX] CdhCommandRequest cmdId=%lu origin=%s t=%lu cmd=setTime(%lu)",
                       (unsigned long)payload->commandId,
                       commandOriginName(payload->origin),
                       (unsigned long)payload->requestTime,
                       (unsigned long)cmd.u.setTime);
            break;
        case updateTle_PRESENT:
            self->line("[CDH RX] CdhCommandRequest cmdId=%lu origin=%s t=%lu cmd=updateTle(norad=%lu epoch=%lu)",
                       (unsigned long)payload->commandId,
                       commandOriginName(payload->origin),
                       (unsigned long)payload->requestTime,
                       (unsigned long)cmd.u.updateTle.noradId,
                       (unsigned long)cmd.u.updateTle.epochUnixSeconds);
            break;
        case rebootSystem_PRESENT:
            self->line("[CDH RX] CdhCommandRequest cmdId=%lu origin=%s t=%lu cmd=rebootSystem(target=%u token=0x%08lX)",
                       (unsigned long)payload->commandId,
                       commandOriginName(payload->origin),
                       (unsigned long)payload->requestTime,
                       (unsigned)cmd.u.rebootSystem.targetSystem,
                       (unsigned long)cmd.u.rebootSystem.confirmToken);
            break;
        default:
            self->line("[CDH RX] CdhCommandRequest cmdId=%lu kind=%d",
                       (unsigned long)payload->commandId, (int)cmd.kind);
            break;
        }
    }

    if (!self->cdhMockMode) {
        return;
    }

    CdhCommandResponse resp;
    CdhCommandResponse_Initialize(&resp);
    resp.commandId = payload->commandId;

    switch (cmd.kind) {
    case nop_PRESENT:
        resp.result = CommandResult_ok;
        setDetailString(resp, "mock cdh nop ok");
        break;

    case getMode_PRESENT:
        resp.result = CommandResult_ok;
        resp.exist.modeStatus = 1;
        self->fillModeStatus(resp.modeStatus);
        break;

    case setMode_PRESENT:
        self->previousMode = self->currentMode;
        self->currentMode = cmd.u.setMode.requestedMode;
        self->reason = cmd.u.setMode.reason;
        self->changedAt = self->mockUnixNow();
        self->hasLastCmdId = true;
        self->lastCmdId = payload->commandId;

        resp.result = CommandResult_ok;
        resp.exist.modeStatus = 1;
        self->fillModeStatus(resp.modeStatus);
        setDetailString(resp, "mode updated");
        break;

    case setTime_PRESENT:
        self->unixTimeSet = (cmd.u.setTime != 0);
        self->unixBaseSec = cmd.u.setTime;
        self->unixBaseMs = millis();
        resp.result = CommandResult_ok;
        setDetailString(resp, "time updated");
        break;

    case updateTle_PRESENT:
        resp.result = CommandResult_ok;
        setDetailString(resp, "tle updated");
        break;

    case rebootSystem_PRESENT:
        resp.result = CommandResult_accepted;
        setDetailString(resp, "reboot simulated");
        break;

    default:
        resp.result = CommandResult_unsupported;
        setDetailString(resp, "unsupported cmd");
        break;
    }

    self->queueOrSendReply(resp);
}

static void handleCdhCommandResponse(CdhCommandResponse *payload,
                                     asn1_lfp_decode_data_t *data)
{
    Impl *self = static_cast<Impl *>(data->p_ctx);
    if (!self || self->quiet) {
        return;
    }

    if (payload->exist.modeStatus) {
        self->line("[CDH] CdhCommandResponse cmdId=%lu result=%s mode=%s prev=%s uptime=%lus",
                   (unsigned long)payload->commandId,
                   commandResultName(payload->result),
                   satelliteModeName(payload->modeStatus.currentMode),
                   satelliteModeName(payload->modeStatus.previousMode),
                   (unsigned long)payload->modeStatus.cdhUptimeSeconds);
    } else {
        self->line("[CDH] CdhCommandResponse cmdId=%lu result=%s detailLen=%d",
                   (unsigned long)payload->commandId,
                   commandResultName(payload->result),
                   payload->exist.detail ? payload->detail.nCount : 0);
    }
}

static void handleCdhModeNotification(CdhModeNotification *payload,
                                      asn1_lfp_decode_data_t *data)
{
    Impl *self = static_cast<Impl *>(data->p_ctx);
    if (!self || self->quiet) {
        return;
    }
    self->line("[CDH] CdhModeNotification mode=%s prev=%s reason=%s uptime=%lus valid=%u",
               satelliteModeName(payload->status.currentMode),
               satelliteModeName(payload->status.previousMode),
               modeReasonName(payload->status.reason),
               (unsigned long)payload->status.cdhUptimeSeconds,
               (unsigned)payload->status.valid);
}

static void handleCdhModeNotificationAck(CdhModeNotificationAck *payload,
                                         asn1_lfp_decode_data_t *data)
{
    Impl *self = static_cast<Impl *>(data->p_ctx);
    if (!self || self->quiet) {
        return;
    }
    self->line("[COMMS] CdhModeNotificationAck acknowledgedMode=%s",
               satelliteModeName(payload->acknowledgedMode));
}

static void handleBmsPowerStatus(BMSPowerStatusResponse *payload,
                                 asn1_lfp_decode_data_t *data)
{
    Impl *self = static_cast<Impl *>(data->p_ctx);
    if (!self || self->quiet) {
        return;
    }

    const BMSBatteryPackStatus *packs[2] = {
        &payload->batteryPack1,
        &payload->batteryPack2,
    };

    for (int i = 0; i < 2; ++i) {
        const BMSBatteryPackStatus *p = packs[i];
        char v[16], drawn[16], charge[16], cellA[16], cellB[16];

        self->formatVolts(p->voltage, v, sizeof(v));
        self->formatVolts(p->currentDraw, drawn, sizeof(drawn));
        self->formatVolts(p->currentCharge, charge, sizeof(charge));
        self->formatVolts(p->cellA.voltage, cellA, sizeof(cellA));
        self->formatVolts(p->cellB.voltage, cellB, sizeof(cellB));

        self->line("[BMS] BMSPowerStatusResponse pack%d V=%s I=%s Q=%s OC=%u | "
                   "cellA %s OV=%u UV=%u | cellB %s OV=%u UV=%u",
                   i + 1, v, drawn, charge, (unsigned)p->overcurrent,
                   cellA, (unsigned)p->cellA.overvoltage,
                   (unsigned)p->cellA.undervoltage,
                   cellB, (unsigned)p->cellB.overvoltage,
                   (unsigned)p->cellB.undervoltage);
    }
}

static void handleBmsTemperature(BMSTemperatureStatusResponse *payload,
                                 asn1_lfp_decode_data_t *data)
{
    Impl *self = static_cast<Impl *>(data->p_ctx);
    if (!self || self->quiet) {
        return;
    }
    self->line("[BMS] BMSTemperatureStatusResponse (mC): T1=%ld T2=%ld T3=%ld T4=%ld "
               "T5=%ld T6=%ld T7=%ld T8=%ld",
               (long)payload->thermistors.arr[0], (long)payload->thermistors.arr[1],
               (long)payload->thermistors.arr[2], (long)payload->thermistors.arr[3],
               (long)payload->thermistors.arr[4], (long)payload->thermistors.arr[5],
               (long)payload->thermistors.arr[6], (long)payload->thermistors.arr[7]);
}

static void handlePdsSystemStatus(PDSSystemStatusResponse *payload,
                                  asn1_lfp_decode_data_t *data)
{
    Impl *self = static_cast<Impl *>(data->p_ctx);
    if (!self || self->quiet) {
        return;
    }
    self->line("[PDS] PDSSystemStatusResponse: version=%u uptime=0x%lX (%lu)",
               (unsigned)payload->version,
               (unsigned long)payload->uptime,
               (unsigned long)payload->uptime);
}

static void handlePdsHealthCheck(PDSHealthCheckResponse *payload,
                                 asn1_lfp_decode_data_t *data)
{
    Impl *self = static_cast<Impl *>(data->p_ctx);
    if (!self || self->quiet) {
        return;
    }

    uint8_t hash[sizeof(payload->hash.arr) / sizeof(payload->hash.arr[0])];
    for (size_t i = 0; i < sizeof(hash); ++i) {
        hash[i] = (uint8_t)payload->hash.arr[i];
    }
    self->printHex("[PDS] PDSHealthCheckResponse hash", hash, sizeof(hash));
}

static void handlePdsConverter(PDSConverterMonitorResponse *payload,
                               asn1_lfp_decode_data_t *data)
{
    Impl *self = static_cast<Impl *>(data->p_ctx);
    if (!self || self->quiet) {
        return;
    }

    char int5v[16], reg5v[16], a5v[16], b5v[16], temp[16];
    self->formatVolts(payload->int5vVs, int5v, sizeof(int5v));
    self->formatVolts(payload->reg5vVs, reg5v, sizeof(reg5v));
    self->formatVolts(payload->converterA5vVs, a5v, sizeof(a5v));
    self->formatVolts(payload->converterB5vVs, b5v, sizeof(b5v));
    self->formatVolts(payload->temperatureSense, temp, sizeof(temp));

    self->line("[PDS] PDSConverterMonitorResponse: int5v=%s reg5v=%s A5v=%s B5v=%s temp=%s",
               int5v, reg5v, a5v, b5v, temp);
}

static void handleCdhLogTelemetry(CdhLogTelemetry *payload,
                                  asn1_lfp_decode_data_t *data)
{
    Impl *self = static_cast<Impl *>(data->p_ctx);
    if (!self || self->quiet) {
        return;
    }

    switch (payload->data.kind) {
    case pdsSystem_PRESENT:
        self->line("[CDH LOG] ts=%lu src=%s pdsSystem version=%u uptime=0x%lX (%lu)",
                   (unsigned long)payload->timestamp,
                   systemName((uint8_t)payload->sourceId),
                   (unsigned)payload->data.u.pdsSystem.version,
                   (unsigned long)payload->data.u.pdsSystem.uptime,
                   (unsigned long)payload->data.u.pdsSystem.uptime);
        break;
    default:
        self->line("[CDH LOG] ts=%lu src=%s kind=%d",
                   (unsigned long)payload->timestamp,
                   systemName((uint8_t)payload->sourceId),
                   (int)payload->data.kind);
        break;
    }
}

#define ASN1_RESPONSE_MESSAGES(X)                                              \
    X(cdhSystemId, CdhCommandRequest, handleCdhCommandRequest)                 \
    X(cdhSystemId, CdhCommandResponse, handleCdhCommandResponse)               \
    X(commsSystemId, CdhModeNotification, handleCdhModeNotification)           \
    X(commsSystemId, CdhModeNotificationAck, handleCdhModeNotificationAck)     \
    X(commsSystemId, CdhLogTelemetry, handleCdhLogTelemetry)                   \
    X(bmsSystemId, BMSPowerStatusResponse, handleBmsPowerStatus)               \
    X(bmsSystemId, BMSTemperatureStatusResponse, handleBmsTemperature)         \
    X(pdsSystemId, PDSSystemStatusResponse, handlePdsSystemStatus)             \
    X(pdsSystemId, PDSHealthCheckResponse, handlePdsHealthCheck)               \
    X(pdsSystemId, PDSConverterMonitorResponse, handlePdsConverter)

#define TRY_ASN1_MESSAGE(target, type, callback)                               \
    {                                                                          \
        type payload_##type;                                                   \
        if (ASN1_LFP_HANDLE_MSG(tmp, target, type, payload_##type, callback)) {\
            return;                                                            \
        }                                                                      \
    }

/* ------------------------------------------------------------------------- */
/* LFP stream callbacks                                                      */
/* ------------------------------------------------------------------------- */

static bool lfpHeaderCallback(const lfp_header_t *header, void *user)
{
    static_cast<Impl *>(user)->onHeader(header);
    return true;
}

static void lfpMessageCallback(const lfp_header_t *header, const uint8_t *body,
                               uint16_t bodyLength, void *user)
{
    static_cast<Impl *>(user)->onMessage(header, body, bodyLength);
}

static void lfpErrorCallback(lfp_code_t reason, void *user)
{
    static_cast<Impl *>(user)->onLfpError(reason);
}

static void asn1ErrorCallback(int code, const asn1_lfp_decode_data_t *data)
{
    Impl *self = data ? static_cast<Impl *>(data->p_ctx) : nullptr;
    if (self) {
        self->onAsn1Error(code, data);
    }
}

/* ------------------------------------------------------------------------- */
/* Impl                                                                      */
/* ------------------------------------------------------------------------- */

void Impl::resetStream()
{
    lfp_stream_init(&stream, body, sizeof(body), lfpHeaderCallback,
                    lfpMessageCallback, lfpErrorCallback, this);
    historyNext = 0;
    historyCount = 0;
    ready = true;
}

void Impl::line(const char *fmt, ...)
{
    if (!out || quiet) {
        return;
    }

    char buf[192];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    out->println(buf);
}

void Impl::printHex(const char *label, const uint8_t *data, size_t len)
{
    if (!out || quiet) {
        return;
    }

    char hex[3 * 16 + 1];
    for (size_t offset = 0; offset < len; offset += 16) {
        const size_t count = (len - offset) < 16 ? (len - offset) : 16;
        size_t pos = 0;
        for (size_t i = 0; i < count; ++i) {
            pos += snprintf(&hex[pos], sizeof(hex) - pos, "%02X ",
                            data[offset + i]);
        }
        hex[pos] = '\0';
        line("%s [%u]: %s", label, (unsigned)offset, hex);
    }
    if (len == 0) {
        line("%s: (empty)", label);
    }
}

void Impl::formatVolts(uint16_t raw, char *buf, size_t len) const
{
    /* Matches cdh_adc_to_float(): raw * 3.3 / 4096, printed as millivolts. */
    const uint32_t mv = ((uint32_t)raw * 3300u) / 4096u;
    snprintf(buf, len, "%lu.%03lu V",
             (unsigned long)(mv / 1000u), (unsigned long)(mv % 1000u));
}

UnixTime Impl::mockUnixNow() const
{
    if (!unixTimeSet) {
        return 0;
    }
    return unixBaseSec + ((millis() - unixBaseMs) / 1000u);
}

void Impl::fillModeStatus(CdhModeStatus &status) const
{
    CdhModeStatus_Initialize(&status);
    status.currentMode = currentMode;
    status.previousMode = previousMode;
    status.reason = reason;
    status.changedAt = changedAt;
    status.cdhUptimeSeconds = millis() / 1000u;
    status.valid = true;
    if (hasLastCmdId) {
        status.exist.commandId = 1;
        status.commandId = lastCmdId;
    }
}

void Impl::queueOrSendReply(const CdhCommandResponse &resp)
{
    uint8_t buf[ASN1_LFP_SEND_BUF_SIZE(CdhCommandResponse)];
    const uint32_t len = encodeCdhCommandResponse(buf, sizeof(buf), resp);
    if (len == 0) {
        line("[CDH TX] Failed to encode CdhCommandResponse (asn1=%d lfp=%d)",
             ASN1_LFP_ERROR_CODE.asn1, ASN1_LFP_ERROR_CODE.lfp);
        return;
    }

    if (replyDelayMs == 0) {
        writeFrame(buf, len, "CdhCommandResponse");
        return;
    }

    for (int i = 0; i < PICO_CDH_DELAY_SLOTS; ++i) {
        if (!delayed[i].inUse) {
            delayed[i].inUse = true;
            delayed[i].sendAtMs = millis() + replyDelayMs;
            delayed[i].len = len;
            memcpy(delayed[i].buf, buf, len);
            line("[CDH TX] Queued CdhCommandResponse cmdId=%lu (delay=%lums)",
                 (unsigned long)resp.commandId, (unsigned long)replyDelayMs);
            return;
        }
    }

    line("[CDH TX] Delay queue full, sending CdhCommandResponse immediately");
    writeFrame(buf, len, "CdhCommandResponse");
}

void Impl::flushDelayedReplies()
{
    const uint32_t now = millis();
    for (int i = 0; i < PICO_CDH_DELAY_SLOTS; ++i) {
        if (delayed[i].inUse && (int32_t)(now - delayed[i].sendAtMs) >= 0) {
            delayed[i].inUse = false;
            writeFrame(delayed[i].buf, delayed[i].len,
                       "CdhCommandResponse (delayed)");
        }
    }
}

void Impl::onHeader(const lfp_header_t *header)
{
    if (!verbose) {
        return;
    }
    line("[RX] header len=%u initiator=%u target=%u endpoint=0x%02X dir=%u",
         (unsigned)header->encoded_length, (unsigned)header->initiator,
         (unsigned)header->target, (unsigned)header->endpoint,
         (unsigned)header->direction);
}

void Impl::onMessage(const lfp_header_t *header, const uint8_t *bodyBytes,
                     uint16_t bodyLength)
{
    frames++;
    lastFrameMs = millis();

    if (frameLog) {
        line("[FRAME] #%lu %lums len=%u initiator=%u(%s) target=%u(%s) "
             "endpoint=0x%02X dir=%s",
             (unsigned long)frames, (unsigned long)lastFrameMs,
             (unsigned)bodyLength, (unsigned)header->initiator,
             systemName(header->initiator), (unsigned)header->target,
             systemName(header->target), (unsigned)header->endpoint,
             directionName(header->direction));
        printHex("[FRAME] body", bodyBytes, bodyLength);
    }

    asn1_lfp_decode_data_t data;
    memset(&data, 0, sizeof(data));
    data.p_on_error_cb = asn1ErrorCallback;
    data.p_header = header;
    data.p_body = bodyBytes;
    data.body_length = bodyLength;
    data.p_ctx = this;

    decode(&data);
}

void Impl::onLfpError(lfp_code_t reasonCode)
{
    errorCount++;
    if (quiet) {
        return;
    }

    line("[ERR] LFP stream error %ld", (long)reasonCode);

    uint8_t tail[PICO_CDH_RX_HISTORY];
    for (size_t i = 0; i < historyCount; ++i) {
        const size_t index = (historyNext + PICO_CDH_RX_HISTORY - historyCount +
                              i) % PICO_CDH_RX_HISTORY;
        tail[i] = history[index];
    }
    printHex("[ERR] UART tail", tail, historyCount);
}

void Impl::onAsn1Error(int code, const asn1_lfp_decode_data_t *data)
{
    errorCount++;
    if (quiet) {
        return;
    }

    char target[16];
    char endpoint[16];

    if (data->p_header->target == cdhSystemId) {
        snprintf(target, sizeof(target), "CDH(%d)", data->p_header->target);
    } else if (data->p_header->target == commsSystemId) {
        snprintf(target, sizeof(target), "COMMS(%d)", data->p_header->target);
    } else if (data->p_header->target == bmsSystemId) {
        snprintf(target, sizeof(target), "BMS(%d)", data->p_header->target);
    } else if (data->p_header->target == pdsSystemId) {
        snprintf(target, sizeof(target), "PDS(%d)", data->p_header->target);
    } else {
        snprintf(target, sizeof(target), "Unknown(%d)",
                 data->p_header->target);
    }

    snprintf(endpoint, sizeof(endpoint), "0x%02X", data->p_header->endpoint);
    line("[ERR] ASN.1 decode failed code=%d target=%s endpoint=%s", code,
         target, endpoint);
    printHex("[ERR] body", data->p_body, data->body_length);
}

void Impl::decode(asn1_lfp_decode_data_t *data)
{
    asn1_lfp_decode_data_t tmp = *data;
    ASN1_RESPONSE_MESSAGES(TRY_ASN1_MESSAGE)

    if (verbose && !quiet) {
        line("[RX] No ASN.1 handler for target=%u endpoint=0x%02X dir=%u len=%u",
             (unsigned)data->p_header->target,
             (unsigned)data->p_header->endpoint,
             (unsigned)data->p_header->direction,
             (unsigned)data->body_length);
        printHex("[RX] body", data->p_body, data->body_length);
    }
}

/* ------------------------------------------------------------------------- */
/* Encoding                                                                  */
/* ------------------------------------------------------------------------- */

uint32_t Impl::encodeDummy(uint8_t *buf, uint32_t len, uint32_t placeholder)
{
    COMMSDummyRequest msg;
    memset(&msg, 0, sizeof(msg));
    msg.placeholder = placeholder;

    /* Same direction as CDH_Rx/src/main.c: COMMS -> CDH request. */
    return ASN1_LFP_SERIALIZE((uint8_t)commsSystemId, (uint8_t)cdhSystemId,
                              COMMSDummyRequest, buf, len, msg);
}

uint32_t Impl::encodeBmsPowerStatus(uint8_t *buf, uint32_t len,
                                    const PicoBmsPowerStatus &status)
{
    BMSPowerStatusResponse msg;
    memset(&msg, 0, sizeof(msg));

    const PicoBmsPack *src[2] = {&status.batteryPack1, &status.batteryPack2};
    BMSBatteryPackStatus *dst[2] = {&msg.batteryPack1, &msg.batteryPack2};

    for (int i = 0; i < 2; ++i) {
        dst[i]->cellA.overvoltage = src[i]->cellA.overvoltage;
        dst[i]->cellA.undervoltage = src[i]->cellA.undervoltage;
        dst[i]->cellA.voltage = src[i]->cellA.voltage;
        dst[i]->cellB.overvoltage = src[i]->cellB.overvoltage;
        dst[i]->cellB.undervoltage = src[i]->cellB.undervoltage;
        dst[i]->cellB.voltage = src[i]->cellB.voltage;
        dst[i]->currentDraw = src[i]->currentDraw;
        dst[i]->currentCharge = src[i]->currentCharge;
        dst[i]->voltage = src[i]->voltage;
        dst[i]->overcurrent = src[i]->overcurrent;
    }

    return ASN1_LFP_SERIALIZE((uint8_t)bmsSystemId, (uint8_t)cdhSystemId,
                              BMSPowerStatusResponse, buf, len, msg);
}

uint32_t Impl::encodeBmsTemperature(uint8_t *buf, uint32_t len,
                                    const int32_t thermistors[8])
{
    BMSTemperatureStatusResponse msg;
    memset(&msg, 0, sizeof(msg));
    for (int i = 0; i < 8; ++i) {
        msg.thermistors.arr[i] = thermistors[i];
    }
    return ASN1_LFP_SERIALIZE((uint8_t)bmsSystemId, (uint8_t)cdhSystemId,
                              BMSTemperatureStatusResponse, buf, len, msg);
}

uint32_t Impl::encodePdsSystemStatus(uint8_t *buf, uint32_t len,
                                     uint8_t version, uint32_t uptime)
{
    PDSSystemStatusResponse msg;
    memset(&msg, 0, sizeof(msg));
    msg.version = version;
    msg.uptime = uptime;
    return ASN1_LFP_SERIALIZE((uint8_t)pdsSystemId, (uint8_t)cdhSystemId,
                              PDSSystemStatusResponse, buf, len, msg);
}

uint32_t Impl::encodePdsHealthCheck(uint8_t *buf, uint32_t len,
                                    const uint8_t hash[16])
{
    PDSHealthCheckResponse msg;
    memset(&msg, 0, sizeof(msg));
    for (int i = 0; i < 16; ++i) {
        msg.hash.arr[i] = hash[i];
    }
    return ASN1_LFP_SERIALIZE((uint8_t)pdsSystemId, (uint8_t)cdhSystemId,
                              PDSHealthCheckResponse, buf, len, msg);
}

uint32_t Impl::encodePdsConverter(uint8_t *buf, uint32_t len,
                                  const PicoPdsConverterMonitor &monitor)
{
    PDSConverterMonitorResponse msg;
    memset(&msg, 0, sizeof(msg));
    msg.int5vVs = monitor.int5vVs;
    msg.reg5vVs = monitor.reg5vVs;
    msg.converterA5vVs = monitor.converterA5vVs;
    msg.converterB5vVs = monitor.converterB5vVs;
    msg.temperatureSense = monitor.temperatureSense;
    return ASN1_LFP_SERIALIZE((uint8_t)pdsSystemId, (uint8_t)cdhSystemId,
                              PDSConverterMonitorResponse, buf, len, msg);
}

uint32_t Impl::encodeCdhCommandRequest(uint8_t *buf, uint32_t len,
                                       const CdhCommandRequest &req)
{
    return ASN1_LFP_SERIALIZE((uint8_t)commsSystemId, (uint8_t)cdhSystemId,
                              CdhCommandRequest, buf, len, req);
}

uint32_t Impl::encodeCdhCommandResponse(uint8_t *buf, uint32_t len,
                                        const CdhCommandResponse &resp)
{
    /* Transaction initiator = COMMS, target = CDH, odd lfpId => dir 1 (response). */
    return ASN1_LFP_SERIALIZE((uint8_t)commsSystemId, (uint8_t)cdhSystemId,
                              CdhCommandResponse, buf, len, resp);
}

uint32_t Impl::encodeCdhModeNotification(uint8_t *buf, uint32_t len,
                                         const CdhModeNotification &notif)
{
    /* Unsolicited push: initiator = CDH, target = COMMS, even lfpId => dir 0. */
    return ASN1_LFP_SERIALIZE((uint8_t)cdhSystemId, (uint8_t)commsSystemId,
                              CdhModeNotification, buf, len, notif);
}

uint32_t Impl::encodeCdhLogPdsSystemStatus(uint8_t *buf, uint32_t len,
                                           uint8_t version, uint32_t uptime,
                                           uint32_t timestamp)
{
    CdhLogTelemetry msg;
    CdhLogTelemetry_Initialize(&msg);
    msg.timestamp = (timestamp != 0) ? timestamp : mockUnixNow();
    msg.sourceId = (SystemId)pdsSystemId;
    msg.data.kind = pdsSystem_PRESENT;
    msg.data.u.pdsSystem.version = version;
    msg.data.u.pdsSystem.uptime = uptime;

    /* Unsolicited log push: initiator = CDH, target = COMMS, even lfpId => dir 0. */
    return ASN1_LFP_SERIALIZE((uint8_t)cdhSystemId, (uint8_t)commsSystemId,
                              CdhLogTelemetry, buf, len, msg);
}

bool Impl::writeFrame(const uint8_t *buf, uint32_t len, const char *name)
{
    if (len == 0) {
        if (verbose) {
            line("[TX] %s encode failed (asn1=%d lfp=%d)", name,
                 ASN1_LFP_ERROR_CODE.asn1, ASN1_LFP_ERROR_CODE.lfp);
        }
        return false;
    }

    if (!link) {
        if (verbose) {
            line("[TX] %s: no link attached", name);
        }
        return false;
    }

    const size_t written = link->write(buf, len);
    if (verbose) {
        line("[TX] %s: %u bytes", name, (unsigned)written);
    }
    return written == len;
}

/* ------------------------------------------------------------------------- */
/* Public API                                                                */
/* ------------------------------------------------------------------------- */

PicoCDHRx::PicoCDHRx()
    : impl_(new Impl())
{
    Impl *self = static_cast<Impl *>(impl_);
    self->link = nullptr;
    self->out = nullptr;
    self->verbose = true;
    self->frameLog = false;
    self->quiet = false;
    self->frames = 0;
    self->errorCount = 0;
    self->rxBytes = 0;
    self->lastFrameMs = 0;

    self->cdhMockMode = false;
    self->replyDelayMs = 0;
    self->currentMode = SatelliteMode_standby;
    self->previousMode = SatelliteMode_boot;
    self->reason = ModeChangeReason_unknown;
    self->changedAt = 0;
    self->hasLastCmdId = false;
    self->lastCmdId = 0;
    self->unixTimeSet = false;
    self->unixBaseSec = 0;
    self->unixBaseMs = 0;
    memset(self->delayed, 0, sizeof(self->delayed));

    self->resetStream();
}

PicoCDHRx::~PicoCDHRx()
{
    delete static_cast<Impl *>(impl_);
    impl_ = nullptr;
}

bool PicoCDHRx::begin(Stream &link, Print &out)
{
    Impl *self = static_cast<Impl *>(impl_);
    if (!self) {
        return false;
    }

    self->link = &link;
    self->out = &out;
    self->frames = 0;
    self->errorCount = 0;
    self->rxBytes = 0;
    self->lastFrameMs = 0;
    memset(self->delayed, 0, sizeof(self->delayed));
    self->resetStream();
    return true;
}

void PicoCDHRx::end()
{
    Impl *self = static_cast<Impl *>(impl_);
    if (!self) {
        return;
    }
    self->link = nullptr;
    self->out = nullptr;
    self->ready = false;
}

void PicoCDHRx::poll()
{
    Impl *self = static_cast<Impl *>(impl_);
    if (!self || !self->link) {
        return;
    }

    self->flushDelayedReplies();

    /* Bound the work per call so a busy link cannot starve loop() forever. */
    for (int i = 0; i < 256 && self->link->available() > 0; ++i) {
        const int value = self->link->read();
        if (value < 0) {
            break;
        }
        feedByte((uint8_t)value);
    }

    self->flushDelayedReplies();
}

void PicoCDHRx::feed(const uint8_t *data, size_t len)
{
    if (!data) {
        return;
    }
    for (size_t i = 0; i < len; ++i) {
        feedByte(data[i]);
    }
}

void PicoCDHRx::feedByte(uint8_t byte)
{
    Impl *self = static_cast<Impl *>(impl_);
    if (!self || !self->ready) {
        return;
    }

    self->history[self->historyNext] = byte;
    self->historyNext = (self->historyNext + 1) % PICO_CDH_RX_HISTORY;
    if (self->historyCount < PICO_CDH_RX_HISTORY) {
        self->historyCount++;
    }

    self->rxBytes++;
    lfp_stream_update(&self->stream, byte);
}

bool PicoCDHRx::sendDummyRequest(uint32_t placeholder)
{
    Impl *self = static_cast<Impl *>(impl_);
    if (!self) {
        return false;
    }
    uint8_t buf[ASN1_LFP_SEND_BUF_SIZE(COMMSDummyRequest)];
    const uint32_t len = self->encodeDummy(buf, sizeof(buf), placeholder);
    return self->writeFrame(buf, len, "COMMS dummy request");
}

bool PicoCDHRx::sendBmsPowerStatus(const PicoBmsPowerStatus &status)
{
    Impl *self = static_cast<Impl *>(impl_);
    if (!self) {
        return false;
    }
    uint8_t buf[ASN1_LFP_SEND_BUF_SIZE(BMSPowerStatusResponse)];
    const uint32_t len = self->encodeBmsPowerStatus(buf, sizeof(buf), status);
    return self->writeFrame(buf, len, "BMS power status");
}

bool PicoCDHRx::sendBmsTemperatureStatus(const int32_t thermistors[8])
{
    Impl *self = static_cast<Impl *>(impl_);
    if (!self || !thermistors) {
        return false;
    }
    uint8_t buf[ASN1_LFP_SEND_BUF_SIZE(BMSTemperatureStatusResponse)];
    const uint32_t len =
        self->encodeBmsTemperature(buf, sizeof(buf), thermistors);
    return self->writeFrame(buf, len, "BMS temperature status");
}

bool PicoCDHRx::sendPdsSystemStatus(uint8_t version, uint32_t uptime)
{
    Impl *self = static_cast<Impl *>(impl_);
    if (!self) {
        return false;
    }
    uint8_t buf[ASN1_LFP_SEND_BUF_SIZE(PDSSystemStatusResponse)];
    const uint32_t len =
        self->encodePdsSystemStatus(buf, sizeof(buf), version, uptime);
    return self->writeFrame(buf, len, "PDS system status");
}

bool PicoCDHRx::sendPdsHealthCheck(const uint8_t hash[16])
{
    Impl *self = static_cast<Impl *>(impl_);
    if (!self || !hash) {
        return false;
    }
    uint8_t buf[ASN1_LFP_SEND_BUF_SIZE(PDSHealthCheckResponse)];
    const uint32_t len = self->encodePdsHealthCheck(buf, sizeof(buf), hash);
    return self->writeFrame(buf, len, "PDS health check");
}

bool PicoCDHRx::sendPdsConverterMonitor(const PicoPdsConverterMonitor &monitor)
{
    Impl *self = static_cast<Impl *>(impl_);
    if (!self) {
        return false;
    }
    uint8_t buf[ASN1_LFP_SEND_BUF_SIZE(PDSConverterMonitorResponse)];
    const uint32_t len = self->encodePdsConverter(buf, sizeof(buf), monitor);
    return self->writeFrame(buf, len, "PDS converter monitor");
}

void PicoCDHRx::setCdhMockMode(bool enabled)
{
    Impl *self = static_cast<Impl *>(impl_);
    if (self) {
        self->cdhMockMode = enabled;
    }
}

bool PicoCDHRx::cdhMockMode() const
{
    const Impl *self = static_cast<const Impl *>(impl_);
    return self ? self->cdhMockMode : false;
}

void PicoCDHRx::setReplyDelayMs(uint32_t delayMs)
{
    Impl *self = static_cast<Impl *>(impl_);
    if (self) {
        self->replyDelayMs = delayMs;
    }
}

uint32_t PicoCDHRx::replyDelayMs() const
{
    const Impl *self = static_cast<const Impl *>(impl_);
    return self ? self->replyDelayMs : 0;
}

bool PicoCDHRx::sendCdhModeNotification()
{
    Impl *self = static_cast<Impl *>(impl_);
    if (!self) {
        return false;
    }

    CdhModeNotification notif;
    CdhModeNotification_Initialize(&notif);
    self->fillModeStatus(notif.status);

    uint8_t buf[ASN1_LFP_SEND_BUF_SIZE(CdhModeNotification)];
    const uint32_t len = self->encodeCdhModeNotification(buf, sizeof(buf), notif);
    return self->writeFrame(buf, len, "CdhModeNotification");
}

bool PicoCDHRx::sendCdhLogPdsSystemStatus(uint8_t version, uint32_t uptime,
                                          uint32_t timestamp)
{
    Impl *self = static_cast<Impl *>(impl_);
    if (!self) {
        return false;
    }

    uint8_t buf[ASN1_LFP_SEND_BUF_SIZE(CdhLogTelemetry)];
    const uint32_t len = self->encodeCdhLogPdsSystemStatus(buf, sizeof(buf),
                                                           version, uptime,
                                                           timestamp);
    return self->writeFrame(buf, len, "CdhLogTelemetry (pdsSystem)");
}

void PicoCDHRx::printCdhState()
{
    Impl *self = static_cast<Impl *>(impl_);
    if (!self) {
        return;
    }
    self->line("[CDH STATE] mode=%s prev=%s reason=%s uptime=%lus unix=%lu delay=%lums frames=%lu err=%lu rxBytes=%lu",
               satelliteModeName(self->currentMode),
               satelliteModeName(self->previousMode),
               modeReasonName(self->reason),
               (unsigned long)(millis() / 1000u),
               (unsigned long)self->mockUnixNow(),
               (unsigned long)self->replyDelayMs,
               (unsigned long)self->frames,
               (unsigned long)self->errorCount,
               (unsigned long)self->rxBytes);
}

void PicoCDHRx::setVerbose(bool enabled)
{
    Impl *self = static_cast<Impl *>(impl_);
    if (self) {
        self->verbose = enabled;
    }
}

bool PicoCDHRx::verbose() const
{
    const Impl *self = static_cast<const Impl *>(impl_);
    return self ? self->verbose : false;
}

void PicoCDHRx::setFrameLog(bool enabled)
{
    Impl *self = static_cast<Impl *>(impl_);
    if (self) {
        self->frameLog = enabled;
    }
}

bool PicoCDHRx::frameLog() const
{
    const Impl *self = static_cast<const Impl *>(impl_);
    return self ? self->frameLog : false;
}

uint32_t PicoCDHRx::framesDecoded() const
{
    const Impl *self = static_cast<const Impl *>(impl_);
    return self ? self->frames : 0;
}

uint32_t PicoCDHRx::errors() const
{
    const Impl *self = static_cast<const Impl *>(impl_);
    return self ? self->errorCount : 0;
}

uint32_t PicoCDHRx::bytesReceived() const
{
    const Impl *self = static_cast<const Impl *>(impl_);
    return self ? self->rxBytes : 0;
}

uint32_t PicoCDHRx::lastFrameMillis() const
{
    const Impl *self = static_cast<const Impl *>(impl_);
    return self ? self->lastFrameMs : 0;
}

bool PicoCDHRx::selfTest(Print &out)
{
    Impl *self = static_cast<Impl *>(impl_);
    if (!self) {
        return false;
    }

    const bool previousQuiet = self->quiet;
    const bool previousMock = self->cdhMockMode;
    const uint32_t frames0 = self->frames;
    const uint32_t errors0 = self->errorCount;
    const uint32_t bytes0 = self->rxBytes;
    const uint32_t last0 = self->lastFrameMs;

    self->quiet = true;
    self->cdhMockMode = false;
    self->frames = 0;
    self->errorCount = 0;
    self->rxBytes = 0;
    self->resetStream();

    int passed = 0;
    int failed = 0;

    auto check = [&](const char *name, bool ok) {
        out.print(ok ? "  [PASS] " : "  [FAIL] ");
        out.println(name);
        if (ok) {
            passed++;
        } else {
            failed++;
        }
    };

    uint8_t buf[512];

    auto runFrame = [&](const char *name, uint32_t len) {
        if (len == 0) {
            check(name, false);
            return;
        }
        const uint32_t f0 = self->frames;
        const uint32_t e0 = self->errorCount;
        this->feed(buf, len);
        check(name, self->frames == f0 + 1 && self->errorCount == e0);
    };

    out.println();
    out.println("PicoCDHRx self-test: encode -> LFP stream -> ASN.1 decode");

    PicoBmsPowerStatus power;
    memset(&power, 0, sizeof(power));
    power.batteryPack1.cellA.voltage = 0x1000;
    power.batteryPack1.cellB.voltage = 0x0FFF;
    power.batteryPack1.voltage = 0x3000;
    power.batteryPack1.currentDraw = 0x0200;
    power.batteryPack1.currentCharge = 0x0100;
    power.batteryPack2.cellA.voltage = 0x1001;
    power.batteryPack2.cellB.voltage = 0x0FFE;
    power.batteryPack2.voltage = 0x2FFF;
    power.batteryPack2.currentDraw = 0x0210;
    power.batteryPack2.currentCharge = 0x0110;
    power.batteryPack1.overcurrent = true;
    power.batteryPack2.cellB.undervoltage = true;

    uint32_t len = self->encodeBmsPowerStatus(buf, sizeof(buf), power);
    runFrame("BMS power status", len);

    const int32_t temperatures[8] = {25000, 26000, 27000, 28000,
                                     29000, 30000, 31000, 32000};
    len = self->encodeBmsTemperature(buf, sizeof(buf), temperatures);
    runFrame("BMS temperature status", len);

    len = self->encodePdsSystemStatus(buf, sizeof(buf), 2, 0xDEADBEEF);
    runFrame("PDS system status", len);

    uint8_t hash[16];
    for (int i = 0; i < 16; ++i) {
        hash[i] = (uint8_t)(0xA0 + i);
    }
    len = self->encodePdsHealthCheck(buf, sizeof(buf), hash);
    runFrame("PDS health check", len);

    PicoPdsConverterMonitor converter;
    converter.int5vVs = 0x0F00;
    converter.reg5vVs = 0x1000;
    converter.converterA5vVs = 0x1100;
    converter.converterB5vVs = 0x1200;
    converter.temperatureSense = 0x0800;
    len = self->encodePdsConverter(buf, sizeof(buf), converter);
    runFrame("PDS converter monitor", len);

    CdhCommandRequest cdhReq;
    CdhCommandRequest_Initialize(&cdhReq);
    cdhReq.commandId = 42;
    cdhReq.origin = CommandOrigin_ground;
    cdhReq.requestTime = 1700000000;
    cdhReq.command.kind = setMode_PRESENT;
    cdhReq.command.u.setMode.requestedMode = SatelliteMode_uhfComm;
    cdhReq.command.u.setMode.reason = ModeChangeReason_groundCommand;
    len = self->encodeCdhCommandRequest(buf, sizeof(buf), cdhReq);
    runFrame("CDH command request", len);

    CdhCommandResponse cdhResp;
    CdhCommandResponse_Initialize(&cdhResp);
    cdhResp.commandId = 42;
    cdhResp.result = CommandResult_ok;
    cdhResp.exist.modeStatus = 1;
    self->fillModeStatus(cdhResp.modeStatus);
    setDetailString(cdhResp, "ok");
    len = self->encodeCdhCommandResponse(buf, sizeof(buf), cdhResp);
    runFrame("CDH command response", len);

    CdhModeNotification notif;
    CdhModeNotification_Initialize(&notif);
    self->fillModeStatus(notif.status);
    len = self->encodeCdhModeNotification(buf, sizeof(buf), notif);
    runFrame("CDH mode notification", len);

    len = self->encodeCdhLogPdsSystemStatus(buf, sizeof(buf), 1, 0x1234, 1700000000);
    runFrame("CDH log telemetry (pdsSystem)", len);

    /* COMMS dummy requests have no ASN.1 decoder here; this proves framing only. */
    len = self->encodeDummy(buf, sizeof(buf), 0xDEADBEEF);
    runFrame("COMMS dummy request (framing)", len);

    /* Corrupt the final CRC byte and make sure the parser rejects the frame. */
    len = self->encodePdsSystemStatus(buf, sizeof(buf), 1, 1);
    if (len > 0) {
        buf[len - 1] ^= 0x5A;
        const uint32_t e0 = self->errorCount;
        this->feed(buf, len);
        check("corrupt frame rejected", self->errorCount > e0);
    } else {
        check("corrupt frame rejected", false);
    }

    char result[96];
    snprintf(result, sizeof(result), "Self-test result: %d passed, %d failed",
             passed, failed);
    out.println(result);
    out.println();

    self->frames = frames0;
    self->errorCount = errors0;
    self->rxBytes = bytes0;
    self->lastFrameMs = last0;
    self->cdhMockMode = previousMock;
    self->quiet = previousQuiet;
    self->resetStream();

    return failed == 0;
}
