/* --COPYRIGHT-- 
 * Copyright (c) 2024, Space Concordia
 * All rights reserved.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO,
 * THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR
 * CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
 * EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
 * PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS;
 * OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR
 * OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE,
 * EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 * 
 * --/COPYRIGHT--*/

//******************************************************************************
//  BMS Firmware
//******************************************************************************

#include "BMS.h"
#include <msp430.h>

#if defined(BMS_BENCH_KEEP_AWAKE) && !defined(BMS_BENCH_TRACE)
#error "BMS_BENCH_KEEP_AWAKE requires BMS_BENCH_TRACE"
#endif

#if defined(BMS_BENCH_TRACE) && !defined(__MSP430FR5989__) && !defined(__MSP430FR6989__)
#error "BMS bench tracing is wired for FR5989 and FR6989"
#endif

int main(void)
{
    bms_init();
    while (1) {
        // Checking work and setting CPUOFF are atomic with respect to ISRs.
        // CDH I2C ISRs handle messages and return directly to LPM0; the
        // sampling ISR clears CPUOFF on exit when main has acquisition work.
        __disable_interrupt();
        if (!bms_isr_triggered()) {
#ifdef BMS_BENCH_TRACE
            P1OUT |= BIT4;  // Idle interval in either bench build.
#endif
#ifdef BMS_BENCH_KEEP_AWAKE
            __enable_interrupt();
            while (!bms_isr_triggered()) {
                // Wait for the same scheduled work without setting CPUOFF.
            }
#else
            __bis_SR_register(LPM0_bits | GIE);
#endif
#ifdef BMS_BENCH_TRACE
            P1OUT &= ~BIT4;
#endif
        } else {
            __enable_interrupt();
        }
        bms_collectdata();
    }
}
