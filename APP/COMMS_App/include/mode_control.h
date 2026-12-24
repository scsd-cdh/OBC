#pragma once

#include "obc_mode.h"

/**
 * Request a CDH mode change and wait for its confirmation.
 *
 * @param requested_mode Mode requested from CDH.
 * @param confirmed_mode Receives the CDH's current mode from its response.
 * @return 0 if accepted, -ECANCELED if rejected, or a negative error code.
 */
int comms_request_mode(enum obc_mode requested_mode, enum obc_mode *confirmed_mode);
