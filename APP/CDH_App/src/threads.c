#include "threads.h"
#include "cdh_bms.h"
#include "cdh_pds.h"
#include "cdh_comms.h"
#include "zephyr/logging/log.h"
#include "uart/uart_transport.h"
#include <string.h>

#include <asn1/comms.h>
#include <asn1/_systems.h>
#include <asn1_lfp.h>
#include "lfp/stream.h"

LOG_MODULE_REGISTER(cdh_threads);

/* Given by cdh_command_start() once UART2 is open. */
K_SEM_DEFINE(command_start_sem, 0, 1);

#define COMMAND_BODY_BUFFER_SIZE 256
#define COMMAND_RX_BACKOFF_MS    10

static enum obc_mode cdh_mode = OBC_MODE_SAFE;
static bool cdh_safe_mode_forced = true; /* Cleared only after fresh BMS status passes hysteresis. */
K_MUTEX_DEFINE(cdh_mode_lock);

static const char *cdh_mode_name(enum obc_mode mode)
{
    switch (mode) {
    case OBC_MODE_BOOT: return "BOOT";
    case OBC_MODE_SAFE: return "SAFE";
    case OBC_MODE_DETUMBLING: return "DETUMBLING";
    case OBC_MODE_STANDBY: return "STANDBY";
    case OBC_MODE_COMMS: return "COMMS";
    case OBC_MODE_BEACONING: return "BEACONING";
    case OBC_MODE_IMAGING: return "IMAGING";
    case OBC_MODE_INFERENCE: return "INFERENCE";
    case OBC_MODE_LAB: return "LAB";
    default: return "INVALID";
    }
}

static inline enum obc_mode cdh_get_mode(void)
{
    k_mutex_lock(&cdh_mode_lock, K_FOREVER);
    const enum obc_mode mode = cdh_mode;
    k_mutex_unlock(&cdh_mode_lock);
    return mode;
}

static inline void cdh_update_mode_control(const enum obc_mode new_mode)
{
    // TODO: From the new_mode determine what boards the OBC should still interface with
}


static bool cdh_transition_to_mode(const enum obc_mode next_mode,
                                   const enum cdh_mode_change_authority authority)
{
    k_mutex_lock(&cdh_mode_lock, K_FOREVER);
    if (authority == CDH_MODE_CHANGE_BMS_SAFETY) {
        if (next_mode != OBC_MODE_SAFE) {
            k_mutex_unlock(&cdh_mode_lock);
            return false;
        }
        cdh_safe_mode_forced = true;
    } 

    else if (cdh_safe_mode_forced && next_mode != OBC_MODE_SAFE) {
        k_mutex_unlock(&cdh_mode_lock);
        return false;
    }

    const enum obc_mode previous_mode = cdh_mode;
    cdh_mode = next_mode;
    k_mutex_unlock(&cdh_mode_lock);

    if (previous_mode != next_mode) {
        LOG_INF("CDH mode changing from %s to %s",
                cdh_mode_name(previous_mode), cdh_mode_name(next_mode));
        cdh_update_mode_control(next_mode);
    }
    return true;
}

static inline void cdh_apply_bms_safe_mode_override(const bool requires_safe_mode)
{
    if (requires_safe_mode) {
        (void)cdh_transition_to_mode(OBC_MODE_SAFE, CDH_MODE_CHANGE_BMS_SAFETY);
        return;
    }

    k_mutex_lock(&cdh_mode_lock, K_FOREVER);
    cdh_safe_mode_forced = false;
    k_mutex_unlock(&cdh_mode_lock);
}

inline bool cdh_critical_is_safe(void)
{
    return cdh_get_mode() == OBC_MODE_SAFE;
}

K_MSGQ_DEFINE(telemetry_queue, sizeof(struct cdh_telemetry_message),
              TELEMETRY_QUEUE_DEPTH, sizeof(size_t));

int cdh_telemetry_enqueue(const uint8_t *data, size_t length)
{
    if (data == NULL || length == 0 || length > TELEMETRY_BUFFER_SIZE) {
        return -EINVAL;
    }

    struct cdh_telemetry_message message = {
        .length = length,
    };
    memcpy(message.data, data, length);

    // This is thread safe
    return k_msgq_put(&telemetry_queue, &message, K_NO_WAIT);
}

static void transmit_queued_telemetry(void)
{
    struct cdh_telemetry_message message;

    while (k_msgq_get(&telemetry_queue, &message, K_NO_WAIT) == 0) {
        const int ret = uart_transport_write(transmitter, message.data,
                                             message.length);
        if (ret < 0) {
            LOG_WRN("Failed to transmit telemetry: %d", ret);
        }
    }
}

static void discard_queued_telemetry(void)
{
    k_msgq_purge(&telemetry_queue);
}

static bool command_on_header(const lfp_header_t *header, void *user_data)
{
    ARG_UNUSED(user_data);

    const bool accepted =
        header->initiator == commsSystemId &&
        header->target == cdhSystemId &&
        header->direction == LFP_DIRECTION_REQUEST &&
        header->endpoint == (lfpIdCOMMSModeChangeRequest & 0xFE);
    if (!accepted) {
        LOG_WRN("Rejecting command header: initiator=%u target=%u endpoint=%u direction=%u",
                header->initiator, header->target, header->endpoint, header->direction);
    }
    return accepted;
}

static void command_asn1_error(int error_code, const asn1_lfp_decode_data_t *data)
{
    ARG_UNUSED(data);
    LOG_WRN("Mode request ASN.1 decode failed: %d", error_code);
}

static void cdh_mode_change_request(COMMSModeChangeRequest *request,
                                    asn1_lfp_decode_data_t *data)
{
    ARG_UNUSED(data);

    const bool valid_mode =
        request->requestedMode >= OBC_MODE_BOOT &&
        request->requestedMode <= OBC_MODE_LAB;
    const bool accepted = valid_mode &&
        cdh_transition_to_mode((enum obc_mode)request->requestedMode,
                               CDH_MODE_CHANGE_COMMS);

    const COMMSModeChangeResponse response = {
        .accepted = accepted,
        .currentMode = cdh_get_mode(),
    };
    uint8_t response_buffer[ASN1_LFP_SEND_BUF_SIZE(COMMSModeChangeResponse)];
    const uint32_t response_size = ASN1_LFP_SERIALIZE(
        commsSystemId, cdhSystemId, COMMSModeChangeResponse,
        response_buffer, sizeof(response_buffer), response);
    if (response_size == 0) {
        LOG_ERR("Failed to serialize mode change confirmation: asn1=%d lfp=%d",
                ASN1_LFP_ERROR_CODE.asn1, ASN1_LFP_ERROR_CODE.lfp);
        return;
    }

    const int ret = uart_transport_write(transmitter, response_buffer, response_size);
    if (ret < 0) {
        LOG_ERR("Failed to send mode change confirmation: %d", ret);
    }
}

static void command_on_message(
    const lfp_header_t *header,
    const uint8_t *body,
    uint16_t body_length,
    void *user_data
)
{
    ARG_UNUSED(user_data);

    asn1_lfp_decode_data_t data = {
        .p_header = header,
        .p_body = body,
        .body_length = body_length,
        .p_on_error_cb = command_asn1_error,
    };
    if (!ASN1_LFP_HANDLE_MSG(data, cdhSystemId, COMMSModeChangeRequest,
                             cdh_mode_change_request)) {
        LOG_WRN("Received an unsupported COMMS command endpoint: %u", header->endpoint);
    }
}

static void command_on_error(lfp_code_t reason, void *user_data)
{
    ARG_UNUSED(user_data);

    LOG_WRN("Command LFP stream error: %d", reason);

    const uint32_t dropped = uart_transport_debug_dropped();
    if (dropped != 0) {
        LOG_WRN("UART RX ring has dropped %u bytes", dropped);
    }
}

/**
 * Poll BMS power status and enforce its SAFE-mode override. Other mode changes
 * are requested by COMMS.
 */
static inline void cdh_critical_poll_bms_power(CriticalTelemetryResponse *p_critical_telemetry,
                                              CriticalTelemetryResponseValidity *p_validity)
{
    p_validity->battery_response_ok =
        request_bms_power_status(&p_critical_telemetry->bms_critical_telemetry);
    if (p_validity->battery_response_ok) {
        const bool requires_safe_mode = bms_power_status_requires_safe_mode(
            &p_critical_telemetry->bms_critical_telemetry.batteryStatus,
            cdh_critical_is_safe());
        cdh_apply_bms_safe_mode_override(requires_safe_mode);
    } else {
        LOG_WRN("No valid BMS power status this cycle; keeping current mode");
    }

    /* TODO: Determine which additional ConOps system faults should activate the CDH SAFE override. */
}

static inline void cdh_request_all_critical_telemetry(CriticalTelemetryResponse* p_critical_telemetry,
                                                  CriticalTelemetryResponseValidity* p_critical_telemetry_response_validity)
{
    CriticalTelemetryResponse* p_response = p_critical_telemetry;
    CriticalTelemetryResponseValidity* p_validity = p_critical_telemetry_response_validity;

    p_validity->temperature_response_ok = request_bms_temperature_status(&p_response->bms_critical_telemetry);
    p_validity->converter_response_ok = request_pds_converter_monitor(&p_response->pds_critical_telemetry);
    p_validity->health_response_ok = request_pds_health_check(&p_response->pds_critical_telemetry);
    LOG_DBG("Fresh critical telemetry: bms_temperature=%d pds_converter=%d pds_health=%d",
            p_validity->temperature_response_ok,
            p_validity->temperature_response_ok,
            p_validity->converter_response_ok,
            p_validity->health_response_ok);

    /* TODO: evaluate temperatureStatus / converterMonitor / healthCheck here, each only when its
     * *_ok flag is true. No thresholds are defined for them yet. */

}

static inline void cdh_interpret_critical_telemetry(const CriticalTelemetryResponse* p_critical_telemetry,
                                                const CriticalTelemetryResponseValidity* p_critical_telemetry_response_validity)
{
    //TODO
    //Interpret telemetry here without changing the mode; the BMS SAFE override runs separately.

    //Intentionally out of range
    //new_mode becoming a valid mode within switch case indicates mode switch
    enum obc_mode new_mode = 99;
    switch (cdh_get_mode())
    {
        case OBC_MODE_DETUMBLING:
            break;
        case OBC_MODE_STANDBY:
            break;
        case OBC_MODE_COMMS:
            break;
        case OBC_MODE_BEACONING:
            break;
        case OBC_MODE_IMAGING:
            break;
        case OBC_MODE_INFERENCE:
            break;
        case OBC_MODE_LAB:
            break;
        case OBC_MODE_BOOT:
        case OBC_MODE_SAFE:
            break;
    }

    if(new_mode >= OBC_MODE_BOOT && new_mode <= OBC_MODE_LAB){
        cdh_transition_to_mode(new_mode, CDH_MODE_CHANGE_CRITICAL_TELEMETRY);
    }
}

/*
 * CDH Command (Highest Priority)
 * Reacts to commands delivered from the Comms board when uplinking information from ground station
 * Note: CDH Command is awoken by an external UART interrupt from COMMS
 */
static void command_thread(void *p1, void *p2, void *p3)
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

    // Only start listening on uart once main has allowed us to.
    k_sem_take(&command_start_sem, K_FOREVER);
    LOG_INF("Command thread started, listening for commands on UART2");

    while (1) {
        uint8_t byte;
        /*
         * Timeout of K_FOREVER makes it so that command task blocks on reading until
         * a UART IRQ is raised and fills the buffer
         */
        const int ret = uart_transport_read(&byte, sizeof(byte), K_FOREVER);

        if (ret <= 0) {
            if (ret < 0) {
                LOG_WRN("Failed to read from UART2: %d", ret);
            }
            /* Highest priority thread: never spin, or the critical and
             * telemetry threads starve. */
            k_msleep(COMMAND_RX_BACKOFF_MS);
            continue;
        }

        lfp_stream_update(&stream, byte);
    }
}

/*
 * Critical Loop (High Priority)
 * Sequentially poll peripheral boards for critical telemetry.
 * CDH may force SAFE from BMS status; COMMS requests other mode changes.
 */
static void critical_thread(void *p1, void *p2, void *p3)
{
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    while (1) {
        LOG_DBG("Critical thread waking up, requesting BMS power status");
        CriticalTelemetryResponse critical_telemetry = {0};
        CriticalTelemetryResponseValidity critical_telemetry_response_validity= {FALSE};

        cdh_critical_poll_bms_power(&critical_telemetry, &critical_telemetry_response_validity);
        if (cdh_critical_is_safe()) {
            LOG_DBG("CDH is in SAFE mode; skipping non-BMS critical telemetry");
            k_sleep(K_MSEC(CRITICAL_PERIOD_MS));
            continue;
        }

        cdh_request_all_critical_telemetry(&critical_telemetry, &critical_telemetry_response_validity);
        cdh_interpret_critical_telemetry(&critical_telemetry, &critical_telemetry_response_validity);

        LOG_DBG("Critical thread sleeping for %d seconds", CRITICAL_PERIOD_MS / 1000);
        k_sleep(K_MSEC(CRITICAL_PERIOD_MS));
    }
}

/*
 * Telemetry Loop (Normal Priority)
 * Sequentially poll each peripheral boards for non-critical telemetry used to monitor the health of the satellite
 */
static void telemetry_thread(void *p1, void *p2, void *p3)
{
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    while (1) {
        // Pretty sure we don't log in safe mode
        if (cdh_critical_is_safe()) {
            LOG_DBG("CDH is in SAFE mode; skipping regular telemetry");
            discard_queued_telemetry();
            k_sleep(K_MSEC(TELEMETRY_PERIOD_MS));
            continue;
        }

        LOG_DBG("Telemetry thread waking up, transmitting queued telemetry and requesting BMS and PDS system status");
        transmit_queued_telemetry();
        // request_bms_system_status();
        request_pds_system_status();
        transmit_queued_telemetry();
        LOG_DBG("Telemetry thread sleeping for %d seconds", TELEMETRY_PERIOD_MS / 1000);
        k_sleep(K_MSEC(TELEMETRY_PERIOD_MS));
    }
}

void cdh_command_start(void)
{
    k_sem_give(&command_start_sem);
}

K_THREAD_DEFINE(p_command_thread, THREAD_STACK_SIZE, command_thread,
        NULL, NULL, NULL, THREAD_PRIORITY_COMMAND, 0, 0);


K_THREAD_DEFINE(p_critical_thread, THREAD_STACK_SIZE, critical_thread, NULL, NULL, NULL,
        THREAD_PRIORITY_CRITICAL, 0, 0);

K_THREAD_DEFINE(p_telemetry_thread, THREAD_STACK_SIZE, telemetry_thread, NULL, NULL, NULL,
        THREAD_PRIORITY_TELEMETRY, 0, 2000);
