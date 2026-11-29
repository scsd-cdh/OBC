#include "threads.h"
#include "cdh_bms.h"
#include "cdh_pds.h"
#include "cdh_comms.h"
#include "cdh_adcs.h"
#include "zephyr/logging/log.h"
#include "uart/uart_transport.h"
#include <string.h>

#include "lfp/stream.h"

LOG_MODULE_REGISTER(cdh_threads);

/* Given by cdh_command_start() once UART2 is open. */
K_SEM_DEFINE(command_start_sem, 0, 1);

#define COMMAND_BODY_BUFFER_SIZE 256
#define COMMAND_RX_BACKOFF_MS    10

static enum cdh_mode cdh_mode = CDH_MODE_BOOT;

static void cdh_set_mode(enum cdh_mode next_mode)
{
    if (cdh_mode == next_mode) {
        return;
    }

    LOG_INF("CDH mode changing from %s to %s",
        cdh_mode == CDH_MODE_SAFE ? "SAFE" : "STANDBY",
        next_mode == CDH_MODE_SAFE ? "SAFE" : "STANDBY");
    cdh_mode = next_mode;

    /* TODO: Communicate mode changes to subsystems */
}

bool cdh_critical_is_safe(void)
{
    return cdh_mode == CDH_MODE_SAFE;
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

    LOG_DBG("Command header: length=%d initiator=%d target=%d endpoint=%d",
            header->encoded_length,
            header->initiator,
            header->target,
            header->endpoint);

    /* TODO: reject frames not addressed to the CDH (check lfp/stream.h for
     * what returning false does to the parser before relying on it). */
    return true;
}

static void command_on_message(
    const lfp_header_t *header,
    const uint8_t *body,
    uint16_t body_length,
    void *user_data
)
{
    ARG_UNUSED(user_data);

    LOG_INF("Command received: initiator=%d target=%d endpoint=%d body_length=%u",
            header->initiator,
            header->target,
            header->endpoint,
            body_length);
    LOG_HEXDUMP_INF(body, body_length, "Command body:");

    cdh_adcs_mock_respond_to_lfp_request(header);

    if (cdh_adcs_handle_lfp_message(header, body, body_length)) {
        return;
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
 * Apply the BMS power status to the CDH mode. Only call with a freshly decoded response.
 */
static inline void cdh_critical_evaluate_bms_power(const BMSPowerStatusResponse *p_status)
{
    const bool enter_safe_mode = bms_power_status_requires_safe_mode(p_status, cdh_critical_is_safe());
    cdh_set_mode(enter_safe_mode ? CDH_MODE_SAFE : CDH_MODE_STANDBY);
}

static inline void cdh_critical_safe_mode_check(CriticalTelemetryResponse *p_critical_telemetry,
                                                CriticalTelemetryResponseValidity *p_critical_telemetry_response_validity)
{
    CriticalTelemetryResponse* p_response = p_critical_telemetry;
    CriticalTelemetryResponseValidity* p_validity = p_critical_telemetry_response_validity;

    p_validity->battery_response_ok = request_bms_power_status(&p_response->bms_critical_telemetry);
    if (p_validity->battery_response_ok) {
        //Battery level takes highest importance when determining mode switching
        cdh_critical_evaluate_bms_power(&p_response->bms_critical_telemetry.batteryStatus);
    } else {
        LOG_WRN("No valid BMS power status this cycle; keeping current mode");
    }
    /* TODO: ConOps references System Faults as a condition to enter Safe Mode
     * Check what that means and see if we need to react immediately or do it seperately
     */

}

static inline void request_all_critical_telemetry(CriticalTelemetryResponse* p_critical_telemetry,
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

static inline void interpret_critical_telemetry(CriticalTelemetryResponse* p_critical_telemetry,
                                                CriticalTelemetryResponseValidity* p_critical_telemetry_response_validity)
{
    //TODO
    //Safe Mode shall be handled directly from critical_thread
    switch (cdh_mode)
    {
        case CDH_MODE_DETUMBLING:
            break;
            case CDH_MODE_STANDBY:
            break;
        case CDH_MODE_COMMS:
            break;
        case CDH_MODE_BEACONING:
            break;
        case CDH_MODE_IMAGING:
            break;
        case CDH_MODE_INFERENCE:
            break;
        case CDH_MODE_LAB:
            break;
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
 * Sequentially poll each peripheral boards for critical telemetry that dictate the satellite’s mode of operation
 * Mode of Operation is updated within the critial loop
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

        cdh_critical_safe_mode_check(&critical_telemetry, &critical_telemetry_response_validity);
        if (cdh_critical_is_safe()) {
            LOG_DBG("CDH is in SAFE mode; skipping non-BMS critical telemetry");
            k_sleep(K_MSEC(CRITICAL_PERIOD_MS));
            continue;
        }

        request_all_critical_telemetry(&critical_telemetry, &critical_telemetry_response_validity);
        interpret_critical_telemetry(&critical_telemetry, &critical_telemetry_response_validity);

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
    cdh_mode = CDH_MODE_SAFE;
    k_sem_give(&command_start_sem);
}

K_THREAD_DEFINE(p_command_thread, THREAD_STACK_SIZE, command_thread,
        NULL, NULL, NULL, THREAD_PRIORITY_COMMAND, 0, 0);


K_THREAD_DEFINE(p_critical_thread, THREAD_STACK_SIZE, critical_thread, NULL, NULL, NULL,
        THREAD_PRIORITY_CRITICAL, 0, 0);

K_THREAD_DEFINE(p_telemetry_thread, THREAD_STACK_SIZE, telemetry_thread, NULL, NULL, NULL,
        THREAD_PRIORITY_TELEMETRY, 0, 2000);
