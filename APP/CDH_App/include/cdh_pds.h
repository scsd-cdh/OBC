#pragma once

#include <stdbool.h>
#include <asn1/pds.h>

/*-- PDSCriticalTelemetry ---------------------------------------------------*/
/**
 * Latest PDS responses that can affect the CDH mode. Filled in place by the request_pds_* functions below.
 */
typedef struct {
    PDSConverterMonitorResponse converterMonitor;
    PDSHealthCheckResponse healthCheck;
} PDSCriticalTelemetry;

/**
 * Get PDS system status over i2c. Optionally print. Optionally mocked depending on MOCK_PDS. Puts the response on the telemetry queue.
 * Not critical (it never affects the mode), so the response is decoded into a local and not returned to the caller.
 */
void request_pds_system_status(void);

/**
 * Get PDS health check over i2c. Optionally print. Optionally mocked depending on MOCK_PDS. Puts the response on the telemetry queue.
 * Decodes the response into p_telemetry->healthCheck.
 *
 * @returns true if p_telemetry->healthCheck now holds a freshly decoded response, false otherwise.
 */
bool request_pds_health_check(PDSCriticalTelemetry *p_telemetry);

/**
 * Get PDS converter monitor over i2c. Optionally print. Optionally mocked depending on MOCK_PDS. Puts the response on the telemetry queue.
 * Decodes the response into p_telemetry->converterMonitor.
 *
 * @returns true if p_telemetry->converterMonitor now holds a freshly decoded response, false otherwise.
 */
bool request_pds_converter_monitor(PDSCriticalTelemetry *p_telemetry);
