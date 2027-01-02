#include <asn1/_systems.h>
#include <asn1/adcs.h>
#include <asn1_lfp.h>
#include <lfp/header.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <string.h>
#include "uart/uart_transport.h"
#include "cdh_adcs.h"
#include "cdh_comms.h"
#include "threads.h"

LOG_MODULE_REGISTER(cdh_adcs);

#define ADCS_RESPONSE_TIMEOUT K_SECONDS(2)

static uint8_t lfp_send_buf[MAX_FROM_LIST( // NOLINT(bugprone-branch-clone)
  MAX_FROM_LIST(
    ASN1_LFP_SEND_BUF_SIZE(ADCSSystemStatusRequest),
    ASN1_LFP_SEND_BUF_SIZE(ADCSPositionRequest),
    ASN1_LFP_SEND_BUF_SIZE(ADCSVelocityRequest),
    ASN1_LFP_SEND_BUF_SIZE(ADCSAttitudeRequest),
    ASN1_LFP_SEND_BUF_SIZE(ADCSAttitudeAccuracyRequest),
    ASN1_LFP_SEND_BUF_SIZE(ADCSGetModeRequest),
    ASN1_LFP_SEND_BUF_SIZE(ADCSSetModeRequest),
    ASN1_LFP_SEND_BUF_SIZE(ADCSPowerEstimateRequest),
    ASN1_LFP_SEND_BUF_SIZE(ADCSMagneticFieldRequest),
    ASN1_LFP_SEND_BUF_SIZE(ADCSSunMeasurementRequest)
  ),
  MAX_FROM_LIST(
    ASN1_LFP_SEND_BUF_SIZE(ADCSTemperatureRequest),
    ASN1_LFP_SEND_BUF_SIZE(ADCSErrorRequest),
    ASN1_LFP_SEND_BUF_SIZE(ADCSTorqueCommandRequest),
    ASN1_LFP_SEND_BUF_SIZE(ADCSSetTLERequest),
    ASN1_LFP_SEND_BUF_SIZE(ADCSHousekeepingRequest)
  ))];

static uint8_t adcs_forward_buf[
    ASN1_LFP_SEND_BUF_SIZE(ADCSHousekeepingResponse)];

#if DT_NODE_HAS_STATUS(DT_ALIAS(transmitter), okay)
static const struct device *const adcs_uart =
    DEVICE_DT_GET(DT_ALIAS(transmitter));
#else
#error "ADCS UART alias 'transmitter' is not defined"
#endif

K_MUTEX_DEFINE(adcs_uart_tx_lock);
K_MUTEX_DEFINE(adcs_request_lock);
K_SEM_DEFINE(adcs_response_received, 0, 1);

 /* NOTE: Shared with command_thread, atomic access avoids a separate mutex for this response match. */  

static atomic_t expected_adcs_response;

static bool adcs_request_begin(uint8_t response_id)
{
  if (k_mutex_lock(&adcs_request_lock, K_FOREVER) != 0) {
    LOG_WRN("Failed to lock ADCS request transaction");
    return false;
  }

  while (k_sem_take(&adcs_response_received, K_NO_WAIT) == 0) {
  }

  atomic_set(&expected_adcs_response, (adcsSystemId << 8) | response_id);

  if (k_mutex_lock(&adcs_uart_tx_lock, K_FOREVER) != 0) {
    LOG_WRN("Failed to lock ADCS UART transmit buffer");
    atomic_set(&expected_adcs_response, 0);
    k_mutex_unlock(&adcs_request_lock);
    return false;
  }

  return true;
}

static void adcs_request_finish(
    uint32_t request_size,
    const char *req_name,
    const char *resp_name)
{
  if (request_size == 0) {
    LOG_WRN("Failed to serialize %s: asn1=%d lfp=%d", req_name,
            ASN1_LFP_ERROR_CODE.asn1, ASN1_LFP_ERROR_CODE.lfp);
    k_mutex_unlock(&adcs_uart_tx_lock);
    goto cleanup;
  }

  const int request_written =
      uart_transport_write(adcs_uart, lfp_send_buf, request_size);
  k_mutex_unlock(&adcs_uart_tx_lock);

  if (request_written != (int)request_size) {
    LOG_WRN("Failed to send %s: wrote=%d expected=%u", req_name,
            request_written, request_size);
    goto cleanup;
  }

  LOG_INF("Sent %s: %u bytes", req_name, request_size);

  if (k_sem_take(&adcs_response_received, ADCS_RESPONSE_TIMEOUT) != 0) {
    LOG_WRN("Timed out waiting for %s", resp_name);
  }

cleanup:
  atomic_set(&expected_adcs_response, 0);
  k_mutex_unlock(&adcs_request_lock);
}

void request_adcs_system_status(void)
{
  if (!adcs_request_begin(lfpIdADCSSystemStatusResponse)) {
    return;
  }
  const ADCSSystemStatusRequest request = {.placeholder = 0};
  const uint32_t size = ASN1_LFP_SERIALIZE(
      cdhSystemId, adcsSystemId, ADCSSystemStatusRequest,
      lfp_send_buf, sizeof(lfp_send_buf), request);
  adcs_request_finish(size, "ADCSSystemStatusRequest",
                      "ADCSSystemStatusResponse");
}

void request_adcs_position(void)
{
  if (!adcs_request_begin(lfpIdADCSPositionResponse)) {
    return;
  }
  const ADCSPositionRequest request = {.placeholder = 0};
  const uint32_t size = ASN1_LFP_SERIALIZE(
      cdhSystemId, adcsSystemId, ADCSPositionRequest,
      lfp_send_buf, sizeof(lfp_send_buf), request);
  adcs_request_finish(size, "ADCSPositionRequest",
                      "ADCSPositionResponse");
}

void request_adcs_velocity(void)
{
  if (!adcs_request_begin(lfpIdADCSVelocityResponse)) {
    return;
  }
  const ADCSVelocityRequest request = {.placeholder = 0};
  const uint32_t size = ASN1_LFP_SERIALIZE(
      cdhSystemId, adcsSystemId, ADCSVelocityRequest,
      lfp_send_buf, sizeof(lfp_send_buf), request);
  adcs_request_finish(size, "ADCSVelocityRequest",
                      "ADCSVelocityResponse");
}

void request_adcs_attitude(void)
{
  if (!adcs_request_begin(lfpIdADCSAttitudeResponse)) {
    return;
  }
  const ADCSAttitudeRequest request = {.placeholder = 0};
  const uint32_t size = ASN1_LFP_SERIALIZE(
      cdhSystemId, adcsSystemId, ADCSAttitudeRequest,
      lfp_send_buf, sizeof(lfp_send_buf), request);
  adcs_request_finish(size, "ADCSAttitudeRequest",
                      "ADCSAttitudeResponse");
}

void request_adcs_attitude_accuracy(void)
{
  if (!adcs_request_begin(lfpIdADCSAttitudeAccuracyResponse)) {
    return;
  }
  const ADCSAttitudeAccuracyRequest request = {.placeholder = 0};
  const uint32_t size = ASN1_LFP_SERIALIZE(
      cdhSystemId, adcsSystemId, ADCSAttitudeAccuracyRequest,
      lfp_send_buf, sizeof(lfp_send_buf), request);
  adcs_request_finish(size, "ADCSAttitudeAccuracyRequest",
                      "ADCSAttitudeAccuracyResponse");
}

void request_adcs_get_mode(void)
{
  if (!adcs_request_begin(lfpIdADCSGetModeResponse)) {
    return;
  }
  const ADCSGetModeRequest request = {.placeholder = 0};
  const uint32_t size = ASN1_LFP_SERIALIZE(
      cdhSystemId, adcsSystemId, ADCSGetModeRequest,
      lfp_send_buf, sizeof(lfp_send_buf), request);
  adcs_request_finish(size, "ADCSGetModeRequest",
                      "ADCSGetModeResponse");
}

void request_adcs_power_estimate(void)
{
  if (!adcs_request_begin(lfpIdADCSPowerEstimateResponse)) {
    return;
  }
  const ADCSPowerEstimateRequest request = {.placeholder = 0};
  const uint32_t size = ASN1_LFP_SERIALIZE(
      cdhSystemId, adcsSystemId, ADCSPowerEstimateRequest,
      lfp_send_buf, sizeof(lfp_send_buf), request);
  adcs_request_finish(size, "ADCSPowerEstimateRequest",
                      "ADCSPowerEstimateResponse");
}

void request_adcs_magnetic_field(void)
{
  if (!adcs_request_begin(lfpIdADCSMagneticFieldResponse)) {
    return;
  }
  const ADCSMagneticFieldRequest request = {.placeholder = 0};
  const uint32_t size = ASN1_LFP_SERIALIZE(
      cdhSystemId, adcsSystemId, ADCSMagneticFieldRequest,
      lfp_send_buf, sizeof(lfp_send_buf), request);
  adcs_request_finish(size, "ADCSMagneticFieldRequest",
                      "ADCSMagneticFieldResponse");
}

void request_adcs_sun_measurement(void)
{
  if (!adcs_request_begin(lfpIdADCSSunMeasurementResponse)) {
    return;
  }
  const ADCSSunMeasurementRequest request = {.placeholder = 0};
  const uint32_t size = ASN1_LFP_SERIALIZE(
      cdhSystemId, adcsSystemId, ADCSSunMeasurementRequest,
      lfp_send_buf, sizeof(lfp_send_buf), request);
  adcs_request_finish(size, "ADCSSunMeasurementRequest",
                      "ADCSSunMeasurementResponse");
}

void request_adcs_temperature(void)
{
  if (!adcs_request_begin(lfpIdADCSTemperatureResponse)) {
    return;
  }
  const ADCSTemperatureRequest request = {.placeholder = 0};
  const uint32_t size = ASN1_LFP_SERIALIZE(
      cdhSystemId, adcsSystemId, ADCSTemperatureRequest,
      lfp_send_buf, sizeof(lfp_send_buf), request);
  adcs_request_finish(size, "ADCSTemperatureRequest",
                      "ADCSTemperatureResponse");
}

void request_adcs_torque_command(void)
{
  if (!adcs_request_begin(lfpIdADCSTorqueCommandResponse)) {
    return;
  }
  const ADCSTorqueCommandRequest request = {.placeholder = 0};
  const uint32_t size = ASN1_LFP_SERIALIZE(
      cdhSystemId, adcsSystemId, ADCSTorqueCommandRequest,
      lfp_send_buf, sizeof(lfp_send_buf), request);
  adcs_request_finish(size, "ADCSTorqueCommandRequest",
                      "ADCSTorqueCommandResponse");
}

void request_adcs_housekeeping(void)
{
  if (!adcs_request_begin(lfpIdADCSHousekeepingResponse)) {
    return;
  }
  const ADCSHousekeepingRequest request = {.placeholder = 0};
  const uint32_t size = ASN1_LFP_SERIALIZE(
      cdhSystemId, adcsSystemId, ADCSHousekeepingRequest,
      lfp_send_buf, sizeof(lfp_send_buf), request);
  adcs_request_finish(size, "ADCSHousekeepingRequest",
                      "ADCSHousekeepingResponse");
}

void request_adcs_set_mode(ADCSMode mode)
{
  if (!adcs_request_begin(lfpIdADCSSetModeResponse)) {
    return;
  }
  const ADCSSetModeRequest request = {.mode = mode};
  const uint32_t size = ASN1_LFP_SERIALIZE(
      cdhSystemId, adcsSystemId, ADCSSetModeRequest,
      lfp_send_buf, sizeof(lfp_send_buf), request);
  adcs_request_finish(size, "ADCSSetModeRequest",
                      "ADCSSetModeResponse");
}

void request_adcs_error(bool clear_errors)
{
  if (!adcs_request_begin(lfpIdADCSErrorResponse)) {
    return;
  }
  const ADCSErrorRequest request = {.clearErrors = clear_errors};
  const uint32_t size = ASN1_LFP_SERIALIZE(
      cdhSystemId, adcsSystemId, ADCSErrorRequest,
      lfp_send_buf, sizeof(lfp_send_buf), request);
  adcs_request_finish(size, "ADCSErrorRequest",
                      "ADCSErrorResponse");
}

void request_adcs_set_tle(const char *line1, const char *line2)
{
  if (line1 == NULL || line2 == NULL ||
      strlen(line1) != 69 || strlen(line2) != 69) {
    LOG_WRN("ADCS TLE lines must each contain exactly 69 characters");
    return;
  }

  if (!adcs_request_begin(lfpIdADCSSetTLEResponse)) {
    return;
  }
  ADCSSetTLERequest request = {0};
  memcpy(request.line1, line1, 69);
  memcpy(request.line2, line2, 69);
  request.line1[69] = '\0';
  request.line2[69] = '\0';

  const uint32_t size = ASN1_LFP_SERIALIZE(
      cdhSystemId, adcsSystemId, ADCSSetTLERequest,
      lfp_send_buf, sizeof(lfp_send_buf), request);
  adcs_request_finish(size, "ADCSSetTLERequest",
                      "ADCSSetTLEResponse");
}

static void adcs_uart_test_thread(
    const void *p1,
    const void *p2,
    const void *p3)
{
  ARG_UNUSED(p1);
  ARG_UNUSED(p2);
  ARG_UNUSED(p3);
  k_sleep(K_MSEC(2000));

  while (1) {
    request_adcs_system_status();
    k_sleep(K_MSEC(250));
    request_adcs_position();
    k_sleep(K_MSEC(250));
    request_adcs_velocity();
    k_sleep(K_MSEC(250));
    request_adcs_attitude();
    k_sleep(K_MSEC(250));
    request_adcs_attitude_accuracy();
    k_sleep(K_MSEC(250));
    request_adcs_get_mode();
    k_sleep(K_MSEC(250));
    request_adcs_power_estimate();
    k_sleep(K_MSEC(250));
    request_adcs_magnetic_field();
    k_sleep(K_MSEC(250));
    request_adcs_sun_measurement();
    k_sleep(K_MSEC(250));
    request_adcs_temperature();
    k_sleep(K_MSEC(250));
    request_adcs_error(false);
    k_sleep(K_MSEC(250));
    request_adcs_torque_command();

// #ifdef MOCK_ADCS
//     k_sleep(K_MSEC(250));
//     request_adcs_set_mode((ADCSMode)0);
//     k_sleep(K_MSEC(250));
//     char tle_line_1[70] = {0};
//     char tle_line_2[70] = {0};
//     memset(tle_line_1, '0', sizeof(tle_line_1) - 1);
//     memset(tle_line_2, '0', sizeof(tle_line_2) - 1);
//     request_adcs_set_tle(tle_line_1, tle_line_2);
//     k_sleep(K_MSEC(250));
// #endif
    request_adcs_housekeeping();

    k_sleep(K_SECONDS(3));
  }
}

K_THREAD_DEFINE(adcs_uart_test_thread_id,
                1024,
                adcs_uart_test_thread,
                NULL,
                NULL,
                NULL,
                3,
                0,
                0);

static void on_error(int error_code, const struct asn1_lfp_decode_data_t *p_data)
{
  LOG_DBG("ADCS ASN.1 parse failure: %d", error_code);
  if (p_data != NULL && p_data->p_header != NULL &&
      atomic_get(&expected_adcs_response) ==
          (atomic_val_t)lfp_composite_id(p_data->p_header)) {
    k_sem_give(&adcs_response_received);
  }
}

static void adcs_system_status_callback(
    ADCSSystemStatusResponse *p_payload,
    struct asn1_lfp_decode_data_t *p_data)
{
  ARG_UNUSED(p_data);
  LOG_DBG(
      "ADCS System Status: version=%u uptime=%u adcs=%u magnetometer=%u "
      "sunSensor=%u gyro=%u magnetorquer=%u",
      p_payload->version,
      p_payload->uptime,
      p_payload->adcsState,
      p_payload->magnetometerState,
      p_payload->sunSensorState,
      p_payload->gyroState,
      p_payload->magnetorquerState);
}

static void adcs_position_callback(
    ADCSPositionResponse *p_payload,
    struct asn1_lfp_decode_data_t *p_data)
{
  ARG_UNUSED(p_data);
  LOG_DBG(
      "ADCS Position: timestamp=%u.%03u valid=%u latitude=%d "
      "longitude=%d altitude=%d",
      p_payload->timestamp.seconds,
      p_payload->timestamp.milliseconds,
      p_payload->valid,
      p_payload->latitude,
      p_payload->longitude,
      p_payload->altitude);
}

static void adcs_velocity_callback(
    ADCSVelocityResponse *p_payload,
    struct asn1_lfp_decode_data_t *p_data)
{
  ARG_UNUSED(p_data);
  LOG_DBG(
      "ADCS Velocity: timestamp=%u.%03u valid=%u vx=%d vy=%d vz=%d",
      p_payload->timestamp.seconds,
      p_payload->timestamp.milliseconds,
      p_payload->valid,
      p_payload->vx,
      p_payload->vy,
      p_payload->vz);
}

static void adcs_attitude_callback(
    ADCSAttitudeResponse *p_payload,
    struct asn1_lfp_decode_data_t *p_data)
{
  ARG_UNUSED(p_data);
  LOG_DBG(
      "ADCS Attitude: timestamp=%u.%03u valid=%u roll=%d pitch=%d yaw=%d",
      p_payload->timestamp.seconds,
      p_payload->timestamp.milliseconds,
      p_payload->valid,
      p_payload->roll,
      p_payload->pitch,
      p_payload->yaw);
}

static void adcs_attitude_accuracy_callback(
    ADCSAttitudeAccuracyResponse *p_payload,
    struct asn1_lfp_decode_data_t *p_data)
{
  ARG_UNUSED(p_data);
  LOG_DBG(
      "ADCS Attitude Accuracy: timestamp=%u.%03u accuracy=%u",
      p_payload->timestamp.seconds,
      p_payload->timestamp.milliseconds,
      p_payload->accuracy);
}

static void adcs_get_mode_callback(
    ADCSGetModeResponse *p_payload,
    struct asn1_lfp_decode_data_t *p_data)
{
  ARG_UNUSED(p_data);
  LOG_DBG(
      "ADCS Mode: currentMode=%u timeInMode=%u",
      p_payload->currentMode,
      p_payload->timeInMode);
}

static void adcs_set_mode_callback(
    ADCSSetModeResponse *p_payload,
    struct asn1_lfp_decode_data_t *p_data)
{
  ARG_UNUSED(p_data);
  LOG_DBG(
      "ADCS Set Mode: result=%u currentMode=%u",
      p_payload->result,
      p_payload->currentMode);
}

static void adcs_power_estimate_callback(
    ADCSPowerEstimateResponse *p_payload,
    struct asn1_lfp_decode_data_t *p_data)
{
  ARG_UNUSED(p_data);
  LOG_DBG(
      "ADCS Power Estimate: timestamp=%u.%03u estimatedPower=%u",
      p_payload->timestamp.seconds,
      p_payload->timestamp.milliseconds,
      p_payload->estimatedPower);
}

static void adcs_magnetic_field_callback(
    ADCSMagneticFieldResponse *p_payload,
    struct asn1_lfp_decode_data_t *p_data)
{
  ARG_UNUSED(p_data);
  LOG_DBG(
      "ADCS Magnetic Field: timestamp=%u.%03u valid=%u bx=%d by=%d bz=%d",
      p_payload->timestamp.seconds,
      p_payload->timestamp.milliseconds,
      p_payload->valid,
      p_payload->bx,
      p_payload->by,
      p_payload->bz);
}

static void adcs_sun_measurement_callback(
    ADCSSunMeasurementResponse *p_payload,
    struct asn1_lfp_decode_data_t *p_data)
{
  ARG_UNUSED(p_data);
  LOG_INF(
      "ADCS Sun Measurement: timestamp=%u.%03u visible=%u "
      "azimuth=%d elevation=%d",
      p_payload->timestamp.seconds,
      p_payload->timestamp.milliseconds,
      p_payload->sunVisible,
      p_payload->azimuth,
      p_payload->elevation);
}

static void adcs_temperature_callback(
    ADCSTemperatureResponse *p_payload,
    struct asn1_lfp_decode_data_t *p_data)
{
  ARG_UNUSED(p_data);
  LOG_DBG(
      "ADCS Temperatures: %d, %d, %d, %d",
      p_payload->temperatures.arr[0],
      p_payload->temperatures.arr[1],
      p_payload->temperatures.arr[2],
      p_payload->temperatures.arr[3]);
}

static void adcs_error_callback(
    ADCSErrorResponse *p_payload,
    struct asn1_lfp_decode_data_t *p_data)
{
  ARG_UNUSED(p_data);
  LOG_DBG(
      "ADCS Errors: lastErrorCode=%u lastErrorTime=%u.%03u errorCount=%u",
      p_payload->lastErrorCode,
      p_payload->lastErrorTime.seconds,
      p_payload->lastErrorTime.milliseconds,
      p_payload->errorCount);
}

static void adcs_torque_command_callback(
    ADCSTorqueCommandResponse *p_payload,
    struct asn1_lfp_decode_data_t *p_data)
{
  ARG_UNUSED(p_data);
  LOG_DBG(
      "ADCS Torque: timestamp=%u.%03u torque=(%d,%d,%d) "
      "mtqDuty=(%d,%d,%d)",
      p_payload->timestamp.seconds,
      p_payload->timestamp.milliseconds,
      p_payload->torqueX,
      p_payload->torqueY,
      p_payload->torqueZ,
      p_payload->mtqDuty.arr[0],
      p_payload->mtqDuty.arr[1],
      p_payload->mtqDuty.arr[2]);
}

static void adcs_set_tle_callback(
    ADCSSetTLEResponse *p_payload,
    struct asn1_lfp_decode_data_t *p_data)
{
  ARG_UNUSED(p_data);
  LOG_DBG("ADCS Set TLE: %s", p_payload->result);
}

static void adcs_housekeeping_callback(
    ADCSHousekeepingResponse *p_payload,
    struct asn1_lfp_decode_data_t *p_data)
{
  ARG_UNUSED(p_data);
  adcs_system_status_callback(&p_payload->systemStatus, p_data);
  adcs_position_callback(&p_payload->position, p_data);
  adcs_velocity_callback(&p_payload->velocity, p_data);
  adcs_attitude_callback(&p_payload->attitude, p_data);
  adcs_attitude_accuracy_callback(&p_payload->attitudeAccuracy, p_data);
  adcs_get_mode_callback(&p_payload->mode, p_data);
  adcs_power_estimate_callback(&p_payload->powerEstimate, p_data);
  adcs_magnetic_field_callback(&p_payload->magneticField, p_data);
  adcs_sun_measurement_callback(&p_payload->sunMeasurement, p_data);
  adcs_temperature_callback(&p_payload->temperature, p_data);
  adcs_error_callback(&p_payload->error, p_data);
  adcs_torque_command_callback(&p_payload->torqueCommand, p_data);
}

#ifdef MOCK_ADCS
static void cdh_adcs_mock_respond_to_lfp_request(const lfp_header_t *header)
{
  static uint8_t response_buf[
      ASN1_LFP_SEND_BUF_SIZE(ADCSHousekeepingResponse)];
  uint32_t size = 0;

  const uint16_t composite_id = lfp_composite_id(header);
  if (composite_id ==
      ((adcsSystemId << 8) | lfpIdADCSSystemStatusRequest)) {
    const ADCSSystemStatusResponse response = {0};
    size = ASN1_LFP_SERIALIZE(cdhSystemId, adcsSystemId,
                              ADCSSystemStatusResponse, response_buf,
                              sizeof(response_buf), response);
  } else if (composite_id ==
             ((adcsSystemId << 8) | lfpIdADCSPositionRequest)) {
    const ADCSPositionResponse response = {0};
    size = ASN1_LFP_SERIALIZE(cdhSystemId, adcsSystemId,
                              ADCSPositionResponse, response_buf,
                              sizeof(response_buf), response);
  } else if (composite_id ==
             ((adcsSystemId << 8) | lfpIdADCSVelocityRequest)) {
    const ADCSVelocityResponse response = {0};
    size = ASN1_LFP_SERIALIZE(cdhSystemId, adcsSystemId,
                              ADCSVelocityResponse, response_buf,
                              sizeof(response_buf), response);
  } else if (composite_id ==
             ((adcsSystemId << 8) | lfpIdADCSAttitudeRequest)) {
    const ADCSAttitudeResponse response = {0};
    size = ASN1_LFP_SERIALIZE(cdhSystemId, adcsSystemId,
                              ADCSAttitudeResponse, response_buf,
                              sizeof(response_buf), response);
  } else if (composite_id ==
             ((adcsSystemId << 8) | lfpIdADCSAttitudeAccuracyRequest)) {
    const ADCSAttitudeAccuracyResponse response = {0};
    size = ASN1_LFP_SERIALIZE(cdhSystemId, adcsSystemId,
                              ADCSAttitudeAccuracyResponse, response_buf,
                              sizeof(response_buf), response);
  } else if (composite_id ==
             ((adcsSystemId << 8) | lfpIdADCSGetModeRequest)) {
    const ADCSGetModeResponse response = {0};
    size = ASN1_LFP_SERIALIZE(cdhSystemId, adcsSystemId,
                              ADCSGetModeResponse, response_buf,
                              sizeof(response_buf), response);
  } else if (composite_id ==
             ((adcsSystemId << 8) | lfpIdADCSSetModeRequest)) {
    const ADCSSetModeResponse response = {0};
    size = ASN1_LFP_SERIALIZE(cdhSystemId, adcsSystemId,
                              ADCSSetModeResponse, response_buf,
                              sizeof(response_buf), response);
  } else if (composite_id ==
             ((adcsSystemId << 8) | lfpIdADCSPowerEstimateRequest)) {
    const ADCSPowerEstimateResponse response = {0};
    size = ASN1_LFP_SERIALIZE(cdhSystemId, adcsSystemId,
                              ADCSPowerEstimateResponse, response_buf,
                              sizeof(response_buf), response);
  } else if (composite_id ==
             ((adcsSystemId << 8) | lfpIdADCSMagneticFieldRequest)) {
    const ADCSMagneticFieldResponse response = {0};
    size = ASN1_LFP_SERIALIZE(cdhSystemId, adcsSystemId,
                              ADCSMagneticFieldResponse, response_buf,
                              sizeof(response_buf), response);
  } else if (composite_id ==
             ((adcsSystemId << 8) | lfpIdADCSSunMeasurementRequest)) {
    const ADCSSunMeasurementResponse response = {
      .timestamp = {.seconds = 1, .milliseconds = 250},
      .sunVisible = TRUE,
      .azimuth = 1234,
      .elevation = 4567,
    };
    size = ASN1_LFP_SERIALIZE(cdhSystemId, adcsSystemId,
                              ADCSSunMeasurementResponse, response_buf,
                              sizeof(response_buf), response);
  } else if (composite_id ==
             ((adcsSystemId << 8) | lfpIdADCSTemperatureRequest)) {
    const ADCSTemperatureResponse response = {0};
    size = ASN1_LFP_SERIALIZE(cdhSystemId, adcsSystemId,
                              ADCSTemperatureResponse, response_buf,
                              sizeof(response_buf), response);
  } else if (composite_id ==
             ((adcsSystemId << 8) | lfpIdADCSErrorRequest)) {
    const ADCSErrorResponse response = {0};
    size = ASN1_LFP_SERIALIZE(cdhSystemId, adcsSystemId,
                              ADCSErrorResponse, response_buf,
                              sizeof(response_buf), response);
  } else if (composite_id ==
             ((adcsSystemId << 8) | lfpIdADCSTorqueCommandRequest)) {
    const ADCSTorqueCommandResponse response = {0};
    size = ASN1_LFP_SERIALIZE(cdhSystemId, adcsSystemId,
                              ADCSTorqueCommandResponse, response_buf,
                              sizeof(response_buf), response);
  } else if (composite_id ==
             ((adcsSystemId << 8) | lfpIdADCSSetTLERequest)) {
    ADCSSetTLEResponse response = {0};
    memset(response.result, '0', sizeof(response.result) - 1);
    response.result[sizeof(response.result) - 1] = '\0';
    size = ASN1_LFP_SERIALIZE(cdhSystemId, adcsSystemId,
                              ADCSSetTLEResponse, response_buf,
                              sizeof(response_buf), response);
  } else if (composite_id ==
             ((adcsSystemId << 8) | lfpIdADCSHousekeepingRequest)) {
    const ADCSHousekeepingResponse response = {0};
    size = ASN1_LFP_SERIALIZE(cdhSystemId, adcsSystemId,
                              ADCSHousekeepingResponse, response_buf,
                              sizeof(response_buf), response);
  } else {
    return;
  }

  if (size == 0) {
    LOG_WRN("Failed to serialize mock ADCS response: asn1=%d lfp=%d",
            ASN1_LFP_ERROR_CODE.asn1, ASN1_LFP_ERROR_CODE.lfp);
    return;
  }

  const int written = uart_transport_write(adcs_uart, response_buf, size);
  if (written != (int)size) {
    LOG_WRN("Failed to send mock ADCS response: wrote=%d expected=%u",
            written, size);
  }
}
#endif

static void cdh_adcs_forward_response(
    const asn1_lfp_decode_data_t *data,
    const lfp_header_t *header)
{
  const int forward_length = cdh_comms_fwd_lfp_msg(
      data,
      adcs_forward_buf,
      sizeof(adcs_forward_buf));
  if (forward_length < 0) {
    LOG_WRN("Failed to forward ADCS response: %d", forward_length);
  } else {
    const int enqueue_result = cdh_telemetry_enqueue(
        adcs_forward_buf,
        (size_t)forward_length);
    if (enqueue_result != 0) {
      LOG_WRN("Failed to queue ADCS response telemetry: %d", enqueue_result);
    }
  }

  if (atomic_get(&expected_adcs_response) ==
      (atomic_val_t)lfp_composite_id(header)) {
    k_sem_give(&adcs_response_received);
  }
}

bool cdh_adcs_handle_lfp_message(
    const lfp_header_t *header,
    const uint8_t *body,
    uint16_t body_length)
{
#ifdef MOCK_ADCS
  cdh_adcs_mock_respond_to_lfp_request(header);
#endif

  asn1_lfp_decode_data_t data = {
    .p_on_error_cb = on_error,
    .p_header = header,
    .p_body = body,
    .body_length = body_length,
  };

  if (ASN1_LFP_HANDLE_MSG(data, adcsSystemId, ADCSSystemStatusResponse,
                          adcs_system_status_callback)) {
    cdh_adcs_forward_response(&data, header);
    return true;
  }
  if (ASN1_LFP_HANDLE_MSG(data, adcsSystemId, ADCSPositionResponse,
                          adcs_position_callback)) {
    cdh_adcs_forward_response(&data, header);
    return true;
  }
  if (ASN1_LFP_HANDLE_MSG(data, adcsSystemId, ADCSVelocityResponse,
                          adcs_velocity_callback)) {
    cdh_adcs_forward_response(&data, header);
    return true;
  }
  if (ASN1_LFP_HANDLE_MSG(data, adcsSystemId, ADCSAttitudeResponse,
                          adcs_attitude_callback)) {
    cdh_adcs_forward_response(&data, header);
    return true;
  }
  if (ASN1_LFP_HANDLE_MSG(data, adcsSystemId, ADCSAttitudeAccuracyResponse,
                          adcs_attitude_accuracy_callback)) {
    cdh_adcs_forward_response(&data, header);
    return true;
  }
  if (ASN1_LFP_HANDLE_MSG(data, adcsSystemId, ADCSGetModeResponse,
                          adcs_get_mode_callback)) {
    cdh_adcs_forward_response(&data, header);
    return true;
  }
  if (ASN1_LFP_HANDLE_MSG(data, adcsSystemId, ADCSSetModeResponse,
                          adcs_set_mode_callback)) {
    cdh_adcs_forward_response(&data, header);
    return true;
  }
  if (ASN1_LFP_HANDLE_MSG(data, adcsSystemId, ADCSPowerEstimateResponse,
                          adcs_power_estimate_callback)) {
    cdh_adcs_forward_response(&data, header);
    return true;
  }
  if (ASN1_LFP_HANDLE_MSG(data, adcsSystemId, ADCSMagneticFieldResponse,
                          adcs_magnetic_field_callback)) {
    cdh_adcs_forward_response(&data, header);
    return true;
  }
  if (ASN1_LFP_HANDLE_MSG(data, adcsSystemId, ADCSSunMeasurementResponse,
                          adcs_sun_measurement_callback)) {
    cdh_adcs_forward_response(&data, header);
    return true;
  }
  if (ASN1_LFP_HANDLE_MSG(data, adcsSystemId, ADCSTemperatureResponse,
                          adcs_temperature_callback)) {
    cdh_adcs_forward_response(&data, header);
    return true;
  }
  if (ASN1_LFP_HANDLE_MSG(data, adcsSystemId, ADCSErrorResponse,
                          adcs_error_callback)) {
    cdh_adcs_forward_response(&data, header);
    return true;
  }
  if (ASN1_LFP_HANDLE_MSG(data, adcsSystemId, ADCSTorqueCommandResponse,
                          adcs_torque_command_callback)) {
    cdh_adcs_forward_response(&data, header);
    return true;
  }
  if (ASN1_LFP_HANDLE_MSG(data, adcsSystemId, ADCSSetTLEResponse,
                          adcs_set_tle_callback)) {
    cdh_adcs_forward_response(&data, header);
    return true;
  }
  if (ASN1_LFP_HANDLE_MSG(data, adcsSystemId, ADCSHousekeepingResponse,
                          adcs_housekeeping_callback)) {
    cdh_adcs_forward_response(&data, header);
    return true;
  }
  return false;
}
