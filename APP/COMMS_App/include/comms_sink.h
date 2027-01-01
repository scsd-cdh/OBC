#pragma once

#include <zephyr/kernel.h>

#include "asn1/comms.h"

/**
 * @brief Start the CDH <-> COMMS LFP UART sink thread.
 * @return 0 on success, negative errno on failure.
 */
int comms_sink_start(void);

/**
 * @brief Forward a CdhCommandRequest to CDH over LFP/UART and wait for its CdhCommandResponse.
 * @param req     The command request to forward to CDH.
 * @param resp    Output buffer for the matching response from CDH.
 * @param timeout Maximum time to wait for CDH to reply.
 * @return 0 on success, -ETIMEDOUT on timeout, or another negative errno on failure.
 */
int comms_sink_send_command(const CdhCommandRequest *req,
                            CdhCommandResponse *resp,
                            k_timeout_t timeout);
