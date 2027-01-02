#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <asn1/adcs.h>
#include <lfp/header.h>

void request_adcs_sun_measurement(void);
void request_adcs_system_status(void);
void request_adcs_position(void);
void request_adcs_velocity(void);
void request_adcs_attitude(void);
void request_adcs_attitude_accuracy(void);
void request_adcs_get_mode(void);
void request_adcs_set_mode(ADCSMode mode);
void request_adcs_power_estimate(void);
void request_adcs_magnetic_field(void);
void request_adcs_temperature(void);
void request_adcs_error(bool clear_errors);
void request_adcs_torque_command(void);
void request_adcs_set_tle(const char *line1, const char *line2);
void request_adcs_housekeeping(void);
bool cdh_adcs_handle_lfp_message(
    const lfp_header_t *header,
    const uint8_t *body,
    uint16_t body_length);
