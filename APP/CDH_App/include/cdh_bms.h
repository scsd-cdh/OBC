#pragma once

#include <stdbool.h>
#include <asn1/bms.h>

/*-- BMSCriticalTelemetry ---------------------------------------------------*/
/**
 * Latest BMS responses sampled by the CDH critical thread.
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
 * Decodes the response into p_telemetry->batteryStatus. A BMS safety fault may force SAFE;
 * COMMS requests other mode changes.
 * If not in safe mode, puts the response on the telemetry queue.
 *
 * @returns true if p_telemetry->batteryStatus now holds a freshly decoded response, false otherwise.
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
 * Decide whether the BMS power status requires a SAFE override, with hysteresis:
 * enter on protection fault (overcurrent / undervoltage) or voltage below the entry threshold;
 * release the override only when both packs are above the exit threshold and no protection fault remains.
 *
 * @param status The BMS power status to evaluate.
 * @param currently_safe Whether the CDH is currently in safe mode.
 * @returns true if the CDH should be forced to SAFE, false otherwise.
 */
bool bms_power_status_requires_safe_mode(const BMSPowerStatusResponse *status, bool currently_safe);
