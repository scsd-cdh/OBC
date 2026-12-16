#pragma once

#include <stdbool.h>
#include <asn1/bms.h>

/*-- BMSCriticalTelemetry ---------------------------------------------------*/
/**
 * Latest BMS responses that can affect the CDH mode. Filled in place by the request_bms_* functions below.
 */
typedef struct {
    BMSPowerStatusResponse batteryStatus;
    BMSTemperatureStatusResponse temperatureStatus;
} BMSCriticalTelemetry;

/**
 * Get BMS system status over i2c. Optionally print. Optionally mocked depending on MOCK_BMS. Puts the response on the telemetry queue.
 * Not critical (it never affects the mode), so the response is decoded into a local and not returned to the caller.
 */
void request_bms_system_status(void);

/**
 * Get BMS power status over i2c. Optionally print. Optionally mocked depending on MOCK_BMS.
 * Decodes the response into p_telemetry->batteryStatus. The caller decides whether to go into safe mode
 * (see bms_power_status_requires_safe_mode()).
 * If not in safe mode, puts the response on the telemetry queue.
 *
 * @returns true if p_telemetry->batteryStatus now holds a freshly decoded response, false otherwise
 *          (in which case it must NOT be used to make mode decisions).
 */
bool request_bms_power_status(BMSCriticalTelemetry *p_telemetry);

/**
 * Get BMS temperature status over i2c. Optionally print. Optionally mocked depending on MOCK_BMS. Puts the response on the telemetry queue.
 * Decodes the response into p_telemetry->temperatureStatus.
 *
 * @returns true if p_telemetry->temperatureStatus now holds a freshly decoded response, false otherwise.
 */
bool request_bms_temperature_status(BMSCriticalTelemetry *p_telemetry);

/**
 * Decide whether the BMS power status calls for safe mode, with hysteresis:
 * enter on protection fault (overcurrent / undervoltage) or voltage below the entry threshold,
 * leave only when both packs are above the exit threshold and there is no protection fault.
 *
 * @param status The BMS power status to evaluate.
 * @param currently_safe Whether the CDH is currently in safe mode.
 * @returns true if the CDH should be in safe mode, false if it should be in standby.
 */
bool bms_power_status_requires_safe_mode(const BMSPowerStatusResponse *status, bool currently_safe);
