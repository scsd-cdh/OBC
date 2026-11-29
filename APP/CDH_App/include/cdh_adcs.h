#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <lfp/header.h>

void request_adcs_sun_measurement(void);
bool cdh_adcs_handle_lfp_message(
    const lfp_header_t *header,
    const uint8_t *body,
    uint16_t body_length);
void cdh_adcs_mock_respond_to_lfp_request(const lfp_header_t *header);
