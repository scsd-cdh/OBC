#include "PDS.h"

#include "ADC_Read.h"
#include "ASN1SCC/asn1_lfp.h"
#include "asn1/_systems.h"
#include "asn1/pds.h"
#include "i2c.h"
#include "lfp_i2c.h"
#include "msp_utils.h"

#include <msp430.h>
#include <stddef.h>

#if defined(__MSP430FR5969__)
#include "rtc_b.h"
#define PDS_RTC(name) RTC_B_ ## name
#else
#include "rtc_c.h"
#define PDS_RTC(name) RTC_C_ ## name
#endif

#define PDS_FW_VERSION 1

static const PDSHealthCheckResponse s_health_check = {
    .hash = {
        .arr[0] = 0xD,
        .arr[1] = 0xE,
        .arr[2] = 0xA,
        .arr[3] = 0xD,
        .arr[4] = 0xB,
        .arr[5] = 0xE,
        .arr[6] = 0xE,
        .arr[7] = 0xF,
        .arr[8] = 0x0,
        .arr[9] = 0x0,
        .arr[10] = 0x0,
        .arr[11] = 0x0,
        .arr[12] = 0x0,
        .arr[13] = 0x0,
        .arr[14] = 0x0,
        .arr[15] = 0x0
    }
};

// RTC read-ready events schedule one-second scans; RT1PS supplies retry slots.
static volatile bool s_isr_triggered = false;
static volatile bool s_converter_pending = false;
static volatile bool s_flags_pending = false;
static volatile bool s_heartbeat_received = false;

// Acquisition owns s_reading_buffer; CDH serializes only s_comm_buffer.
static volatile PDSConverterMonitorResponse s_reading_buffer;
static volatile PDSConverterMonitorResponse s_comm_buffer;

static lfp_stream_ctx_t s_lfp_ctx;
static uint8_t s_rx_body_buffer[ASN1_LFP_RECV_BUF_SIZE(PDSHealthCheckResponse)];
static volatile uint8_t s_systemstatus_tx_buf[ASN1_LFP_SEND_BUF_SIZE(PDSSystemStatusResponse)];
static volatile uint8_t s_healthcheck_tx_buf[ASN1_LFP_SEND_BUF_SIZE(PDSHealthCheckResponse)];
static volatile uint8_t s_converter_tx_buf[ASN1_LFP_SEND_BUF_SIZE(PDSConverterMonitorResponse)];
static volatile uint8_t s_reboot_tx_buf[ASN1_LFP_SEND_BUF_SIZE(PDSRebootResponse)];
static uint32_t s_uptime = 0;

static const uint8_t s_flag_ports[] = {
    CONV_FLAG1_X_PLUS_PORT, CONV_FLAG2_X_PLUS_PORT,
    CONV_FLAG1_X_MINUS_PORT, CONV_FLAG2_X_MINUS_PORT,
    CONV_FLAG1_Y_PLUS_PORT, CONV_FLAG2_Y_PLUS_PORT,
    CONV_FLAG1_Y_MINUS_PORT, CONV_FLAG2_Y_MINUS_PORT
};
static const uint8_t s_flag_pins[] = {
    CONV_FLAG1_X_PLUS_PIN, CONV_FLAG2_X_PLUS_PIN,
    CONV_FLAG1_X_MINUS_PIN, CONV_FLAG2_X_MINUS_PIN,
    CONV_FLAG1_Y_PLUS_PIN, CONV_FLAG2_Y_PLUS_PIN,
    CONV_FLAG1_Y_MINUS_PIN, CONV_FLAG2_Y_MINUS_PIN
};

static void pds_reboot(void)
{
    uint16_t gie = __get_SR_register() & GIE;
    __disable_interrupt();
    GPIO_setOutputLowOnPin(CONV_RUN_A_PORT, CONV_RUN_A_PIN);
    GPIO_setOutputLowOnPin(CONV_RUN_B_PORT, CONV_RUN_B_PIN);
    if (gie) {
        __enable_interrupt();
    }
}

static void pds_fault(void)
{
    pds_reboot();
}

// Each collection builds a complete local result and publishes only on success.
static bool collect_converter_status(void)
{
    PDSConverterMonitorResponse converter;

    // Do not reconfigure a previous conversion if it is still stuck busy.
    if (ADC_waitForConversion() != ADC_STATUS_OK) {
        return false;
    }

    ADC12_B_startConversion(ADC12_B_BASE,
                            ADC12_B_START_AT_ADC12MEM0,
                            ADC12_B_SEQOFCHANNELS);

    if (ADC_waitForConversion() != ADC_STATUS_OK) {
        return false;
    }

    converter.int5vVs =
        ADC12_B_getResults(ADC12_B_BASE, ADC12_B_MEMORY_0);
    converter.reg5vVs =
        ADC12_B_getResults(ADC12_B_BASE, ADC12_B_MEMORY_1);
    converter.converterA5vVs =
        ADC12_B_getResults(ADC12_B_BASE, ADC12_B_MEMORY_2);
    converter.converterB5vVs =
        ADC12_B_getResults(ADC12_B_BASE, ADC12_B_MEMORY_3);
    converter.temperatureSense =
        ADC12_B_getResults(ADC12_B_BASE, ADC12_B_MEMORY_4);

    uint16_t gie = __get_SR_register() & GIE;
    __disable_interrupt();
    s_reading_buffer = converter;
    if (gie) {
        __enable_interrupt();
    }
    return true;
}

static void check_converter_flags(void)
{
    for (size_t i = 0; i < sizeof(s_flag_ports); ++i) {
        if (GPIO_getInputPinValue(s_flag_ports[i], s_flag_pins[i]) == GPIO_INPUT_PIN_HIGH) {
            pds_fault();
            return;
        }
    }
}

static void gpio_init(void)
{
    // I2C pins
    P1SEL0 |= BIT6 | BIT7;
    P1SEL1 &= ~(BIT6 | BIT7);

    // Preload converter run outputs HIGH before enabling output direction so
    // releasing LOCKLPM5 does not glitch converters low.
    GPIO_setOutputHighOnPin(CONV_RUN_A_PORT, CONV_RUN_A_PIN);
    GPIO_setOutputHighOnPin(CONV_RUN_B_PORT, CONV_RUN_B_PIN);
    GPIO_setAsOutputPin(CONV_RUN_A_PORT, CONV_RUN_A_PIN);
    GPIO_setAsOutputPin(CONV_RUN_B_PORT, CONV_RUN_B_PIN);

    // Converter fault flag inputs
    GPIO_setAsInputPin(CONV_FLAG1_X_PLUS_PORT, CONV_FLAG1_X_PLUS_PIN);
    GPIO_setAsInputPin(CONV_FLAG2_X_PLUS_PORT, CONV_FLAG2_X_PLUS_PIN);
    GPIO_setAsInputPin(CONV_FLAG1_X_MINUS_PORT, CONV_FLAG1_X_MINUS_PIN);
    GPIO_setAsInputPin(CONV_FLAG2_X_MINUS_PORT, CONV_FLAG2_X_MINUS_PIN);
    GPIO_setAsInputPin(CONV_FLAG1_Y_PLUS_PORT, CONV_FLAG1_Y_PLUS_PIN);
    GPIO_setAsInputPin(CONV_FLAG2_Y_PLUS_PORT, CONV_FLAG2_Y_PLUS_PIN);
    GPIO_setAsInputPin(CONV_FLAG1_Y_MINUS_PORT, CONV_FLAG1_Y_MINUS_PIN);
    GPIO_setAsInputPin(CONV_FLAG2_Y_MINUS_PORT, CONV_FLAG2_Y_MINUS_PIN);

#if defined(__MSP430FR5989__)
    const uint8_t p9_analog_pins = BIT3 | BIT4 | BIT5 | BIT6 | BIT7;
    P9DIR &= ~p9_analog_pins;
    P9REN &= ~p9_analog_pins;
    P9SEL0 |= p9_analog_pins;
    P9SEL1 |= p9_analog_pins;
#elif defined(__MSP430FR6989__) /* dev kit specific for our test bench */
    const uint8_t p8_analog_pins = BIT4 | BIT5 | BIT6;
    const uint8_t p9_analog_pins = BIT2 | BIT3;
    P8DIR &= ~p8_analog_pins;
    P8REN &= ~p8_analog_pins;
    P8SEL0 |= p8_analog_pins;
    P8SEL1 |= p8_analog_pins;
    P9DIR &= ~p9_analog_pins;
    P9REN &= ~p9_analog_pins;
    P9SEL0 |= p9_analog_pins;
    P9SEL1 |= p9_analog_pins;
#endif

    // 32.768 kHz crystal: PJ.4/LFXIN and PJ.5/LFXOUT.
    PJSEL1 &= ~(BIT4 | BIT5);
    PJSEL0 |= BIT4 | BIT5;
    PJREN &= ~(BIT4 | BIT5);

    // Activate port settings after analog, digital, I2C, and crystal pins are configured.
    PM5CTL0 &= ~LOCKLPM5;
}

static void adc_init(void)
{
    ADC_initMultiple();
    ADC12_B_disableConversions(ADC12_B_BASE, 1);
    ADC_PinSelect(INT_5V_VS, ADC12_B_MEMORY_0);
    ADC_PinSelect(REG_5V_VS, ADC12_B_MEMORY_1);
    ADC_PinSelect(A_5V_VS, ADC12_B_MEMORY_2);
    ADC_PinSelect(B_5V_VS, ADC12_B_MEMORY_3);

    ADC12_B_configureMemoryParam end_of_sequence = {
        .memoryBufferControlIndex = ADC12_B_MEMORY_4,
        .inputSourceSelect = TEMP_SENSE,
        .refVoltageSourceSelect = ADC12_B_VREFPOS_AVCC_VREFNEG_VSS,
        .endOfSequence = ADC12_B_ENDOFSEQUENCE,
        .windowComparatorSelect = ADC12_B_WINDOW_COMPARATOR_DISABLE,
        .differentialModeSelect = ADC12_B_DIFFERENTIAL_MODE_DISABLE
    };
    ADC12_B_configureMemory(ADC12_B_BASE, &end_of_sequence);
    ADC12CTL1 |= ADC12CONSEQ_1;
}

static void hardware_init(void)
{
    WDTCTL = WDTPW | WDTHOLD;
    gpio_init();
    clock_init_16mhz();
    adc_init();
}

// Calendar mode uses the 32.768 kHz crystal directly. RT1PS sees 128 Hz;
// its /16 interrupt provides 125 ms retry slots without consuming Timer_A0.
// Apply after the shared rtc_init(), before main enables global interrupts.
static bool pds_rtc_config(void)
{
    const uint8_t interrupts = PDS_RTC(CLOCK_READ_READY_INTERRUPT) |
        PDS_RTC(TIME_EVENT_INTERRUPT) | PDS_RTC(CLOCK_ALARM_INTERRUPT) |
        PDS_RTC(PRESCALE_TIMER0_INTERRUPT) | PDS_RTC(PRESCALE_TIMER1_INTERRUPT) |
        PDS_RTC(OSCILLATOR_FAULT_INTERRUPT);
    PDS_RTC(holdClock)(PDS_RTC(BASE));
    PDS_RTC(disableInterrupt)(PDS_RTC(BASE), interrupts);

    CSCTL0_H = CSKEY_H;
    CSCTL4 &= ~(LFXTOFF | LFXTBYPASS);
    CSCTL4 |= LFXTDRIVE_3;
    bool ready = false;
    // At 16 MHz, each delay is 100 us: finite startup budget of about 1 s.
    for (uint16_t attempt = 0; attempt < 10000u; attempt++) {
        CSCTL5 &= ~LFXTOFFG;
        SFRIFG1 &= ~OFIFG;
        __delay_cycles(1600);
        if (!(CSCTL5 & LFXTOFFG)) {
            ready = true;
            break;
        }
    }
    CSCTL0_H = 0;
    if (!ready) {
        return false;
    }

#if !defined(__MSP430FR5969__)
    RTCCTL0_H = RTCKEY_H;
    RTCCTL13 |= RTCMODE;
    RTCCTL0_H = 0;
#endif
    // Valid calendar seed; acquisition needs intervals, not wall-clock time.
    Calendar calendar = {
        .Seconds = 0,
        .Minutes = 0,
        .Hours = 0,
        .DayOfWeek = 6,
        .DayOfMonth = 1,
        .Month = 1,
        .Year = 2000
    };
    PDS_RTC(initCalendar)(PDS_RTC(BASE), &calendar, PDS_RTC(FORMAT_BINARY));
    PDS_RTC(setCalendarEvent)(PDS_RTC(BASE), PDS_RTC(CALENDAREVENT_MINUTECHANGE));

    PDS_RTC(configureCalendarAlarmParam) alarm = {
        .minutesAlarm = 2,
        .hoursAlarm = PDS_RTC(ALARMCONDITION_OFF),
        .dayOfWeekAlarm = PDS_RTC(ALARMCONDITION_OFF),
        .dayOfMonthAlarm = PDS_RTC(ALARMCONDITION_OFF)
    };
    PDS_RTC(configureCalendarAlarm)(PDS_RTC(BASE), &alarm);

    PDS_RTC(setPrescaleValue)(PDS_RTC(BASE), PDS_RTC(PRESCALE_0), 0);
    PDS_RTC(setPrescaleValue)(PDS_RTC(BASE), PDS_RTC(PRESCALE_1), 0);
    PDS_RTC(definePrescaleEvent)(PDS_RTC(BASE), PDS_RTC(PRESCALE_1),
                                 PDS_RTC(PSEVENTDIVIDER_16));
    PDS_RTC(clearInterrupt)(PDS_RTC(BASE), interrupts);
    PDS_RTC(enableInterrupt)(PDS_RTC(BASE),
                             PDS_RTC(CLOCK_READ_READY_INTERRUPT) |
                             PDS_RTC(TIME_EVENT_INTERRUPT) |
                             PDS_RTC(CLOCK_ALARM_INTERRUPT));
    PDS_RTC(startClock)(PDS_RTC(BASE));
    return true;
}

// Called with interrupts disabled after publishing a pass. Keep the retry
// interrupt off while healthy so idle wakeups occur only once per second.
static void retry_interrupt_update(void)
{
    if (s_converter_pending) {
        PDS_RTC(clearInterrupt)(PDS_RTC(BASE), PDS_RTC(PRESCALE_TIMER1_INTERRUPT));
        PDS_RTC(enableInterrupt)(PDS_RTC(BASE), PDS_RTC(PRESCALE_TIMER1_INTERRUPT));
    } else {
        PDS_RTC(disableInterrupt)(PDS_RTC(BASE), PDS_RTC(PRESCALE_TIMER1_INTERRUPT));
    }
}

static bool on_header(const lfp_header_t *header, void *ctx)
{
    (void)header;
    (void)ctx;
    lfp_i2c_transition(I2C_SLAVE_STATE_REQUEST);
    return true;
}

static void on_decode_error(int error, const asn1_lfp_decode_data_t *data)
{
    (void)error;
    (void)data;
}

static void on_stream_error(lfp_code_t reason, void *ctx)
{
    (void)reason;
    (void)ctx;
}

static inline void send_system_status(const PDSSystemStatusRequest *request,
                                      const asn1_lfp_decode_data_t *data)
{
    (void)request;
    lfp_i2c_transition(I2C_SLAVE_STATE_PROCESSING);
    const PDSSystemStatusResponse response = {
        .version = PDS_FW_VERSION,
        .uptime = s_uptime++
    };
    uint16_t size = ASN1_LFP_SERIALIZE(
        data->p_header->initiator, pdsSystemId,
        PDSSystemStatusResponse,
        (unsigned char *)s_systemstatus_tx_buf,
        sizeof(s_systemstatus_tx_buf),
        response
    );
    lfp_i2c_set_txbuf(s_systemstatus_tx_buf, size);
}

static inline void send_health_check(const PDSHealthCheckRequest *request,
                                     const asn1_lfp_decode_data_t *data)
{
    (void)request;
    lfp_i2c_transition(I2C_SLAVE_STATE_PROCESSING);
    s_heartbeat_received = true;
    uint16_t size = ASN1_LFP_SERIALIZE(
        data->p_header->initiator, pdsSystemId,
        PDSHealthCheckResponse,
        (unsigned char *)s_healthcheck_tx_buf,
        sizeof(s_healthcheck_tx_buf),
        s_health_check
    );
    lfp_i2c_set_txbuf(s_healthcheck_tx_buf, size);
}

static inline void send_converter_status(const PDSConverterMonitorRequest *request,
                                         const asn1_lfp_decode_data_t *data)
{
    (void)request;
    lfp_i2c_transition(I2C_SLAVE_STATE_PROCESSING);
    s_comm_buffer = s_reading_buffer;
    uint16_t size = ASN1_LFP_SERIALIZE(
        data->p_header->initiator, pdsSystemId,
        PDSConverterMonitorResponse,
        (unsigned char *)s_converter_tx_buf,
        sizeof(s_converter_tx_buf),
        s_comm_buffer
    );
    lfp_i2c_set_txbuf(s_converter_tx_buf, size);
}

static inline void send_reboot(const PDSRebootRequest *request,
                               const asn1_lfp_decode_data_t *data)
{
    (void)request;
    lfp_i2c_transition(I2C_SLAVE_STATE_PROCESSING);
    pds_reboot();
    const PDSRebootResponse response = { .placeholder = 0 };
    uint16_t size = ASN1_LFP_SERIALIZE(
        data->p_header->initiator, pdsSystemId,
        PDSRebootResponse,
        (unsigned char *)s_reboot_tx_buf,
        sizeof(s_reboot_tx_buf),
        response
    );
    lfp_i2c_set_txbuf(s_reboot_tx_buf, size);
}

static void on_message(const lfp_header_t *header, const uint8_t *body,
                       uint16_t body_length, void *ctx)
{
    // If a new valid request arrives while responding to an earlier one,
    // discard the stale response and handle the new request.
    if (lfp_i2c_state() == I2C_SLAVE_STATE_RESPONSE) {
        lfp_i2c_transition(I2C_SLAVE_STATE_REQUEST);
    }
    const asn1_lfp_decode_data_t data = {
        .p_header = header,
        .p_body = body,
        .body_length = body_length,
        .p_ctx = ctx,
        .p_on_error_cb = on_decode_error
    };
    if (ASN1_LFP_HANDLE_MSG(data, pdsSystemId, PDSSystemStatusRequest, send_system_status)) return;
    if (ASN1_LFP_HANDLE_MSG(data, pdsSystemId, PDSHealthCheckRequest, send_health_check)) return;
    if (ASN1_LFP_HANDLE_MSG(data, pdsSystemId, PDSConverterMonitorRequest, send_converter_status)) return;
    (void)ASN1_LFP_HANDLE_MSG(data, pdsSystemId, PDSRebootRequest, send_reboot);
}

static void comm_init(void)
{
    lfp_i2c_init(&s_lfp_ctx, I2C_MODULE_UCB0, SLAVE_ADDR);
    lfp_stream_init(&s_lfp_ctx, s_rx_body_buffer, sizeof(s_rx_body_buffer),
                    on_header, on_message, on_stream_error, NULL);
}

void pds_init(void)
{
    hardware_init();
    comm_init();

    rtc_init();
    (void)pds_rtc_config();
}

bool pds_isr_triggered(void)
{
    return s_isr_triggered;
}

// Claim scheduled work atomically, then attempt each pending task once.
// Pending flags are cleared before reading so a new RTC event during a scan
// remains pending. A failed ADC scan is retried in full on the next 125 ms slot.
void pds_collectdata(void)
{
    uint16_t gie = __get_SR_register() & GIE;

    __disable_interrupt();
    if (!s_isr_triggered) {
        if (gie) {
            __enable_interrupt();
        }
        return;
    }

    bool converter_due = s_converter_pending;
    bool flags_due = s_flags_pending;
    s_isr_triggered = false;
    s_converter_pending = false;
    s_flags_pending = false;
    if (gie) {
        __enable_interrupt();
    }

    bool converter_failed = converter_due && !collect_converter_status();

    if (flags_due) {
        check_converter_flags();
    }

    __disable_interrupt();
    if (converter_failed) {
        s_converter_pending = true;
    }
    retry_interrupt_update();
    if (gie) {
        __enable_interrupt();
    }
}

#if defined(__TI_COMPILER_VERSION__) || defined(__IAR_SYSTEMS_ICC__)
#pragma vector=RTC_VECTOR
__interrupt
#elif defined(__GNUC__)
__attribute__((interrupt(RTC_VECTOR)))
#endif
void RTC_ISR(void)
{
    switch (__even_in_range(RTCIV, 16)) {
    case RTCIV_NONE:
        break;
    case RTCIV_RTCRDYIFG:
        s_converter_pending = true;
        s_flags_pending = true;
        s_isr_triggered = true;
        break;
    case RTCIV_RTCTEVIFG:
        if (s_heartbeat_received) {
            s_heartbeat_received = false;
        } else {
            pds_reboot();
        }
        break;
    case RTCIV_RTCAIFG:
        pds_reboot();
        break;
    case RTCIV_RT1PSIFG:
        if (s_converter_pending) {
            s_isr_triggered = true;
        }
        break;
    default:
        break;
    }

    if (pds_isr_triggered()) {
        __bic_SR_register_on_exit(LPM0_bits);
    }
}
