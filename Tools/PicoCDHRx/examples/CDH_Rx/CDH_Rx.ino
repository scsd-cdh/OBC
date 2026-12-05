/*
 * CDH_Rx for Raspberry Pi Pico
 *
 * Arduino port of application/Tools/CDH_Rx/src/main.c.
 *
 * Listens on Serial1 (UART0: GP0 TX, GP1 RX) for LFP/ASN.1 telemetry from
 * the CDH_App board and sends a COMMS dummy request every 3 seconds, exactly
 * like the Zephyr tool.
 *
 * Wiring to a 3.3 V UART peer:
 *   Pico GP0 (TX) -> peer RX
 *   Pico GP1 (RX) <- peer TX
 *   Pico GND      -- peer GND
 *
 * Decoded output goes to the USB serial port (Serial), not Serial1.
 */

#include <PicoCDHRx.h>

#define LFP_TX_PIN 0
#define LFP_RX_PIN 1
#define LFP_BAUD 115200

/* Set to 1 to also print each frame's header and raw body (not just the
 * decoded ASN.1 fields).  The separate LFP_Monitor example does this
 * without transmitting. */
#define SHOW_RAW_FRAMES 1

PicoCDHRx rx;

void setup() {
    Serial.begin(115200);

    /* Give the USB serial monitor a moment to attach, but do not block forever. */
    const uint32_t start = millis();
    while (!Serial && (millis() - start) < 3000) {
        delay(10);
    }

    Serial.println();
    Serial.println("Pico CDH_Rx - LFP/ASN.1 telemetry receiver");
    Serial.println("UART0: GP0=TX GP1=RX, 115200 8N1");
    Serial.println("Sending a COMMS dummy request every 3 s");
    Serial.println();

    Serial1.setTX(LFP_TX_PIN);
    Serial1.setRX(LFP_RX_PIN);
    Serial1.begin(LFP_BAUD);

    rx.begin(Serial1, Serial);
    rx.setVerbose(true);
    rx.setFrameLog(SHOW_RAW_FRAMES);
}

void loop() {
    rx.poll();

    /* The Zephyr tool transmits immediately, then every 3 s. */
    static uint32_t nextRequest = 0;
    if ((int32_t)(millis() - nextRequest) >= 0) {
        rx.sendDummyRequest();
        nextRequest = millis() + 3000;
    }

    /* Once every 10 s, print a short health line. */
    static uint32_t nextStats = 10000;
    if ((int32_t)(millis() - nextStats) >= 0) {
        nextStats = millis() + 10000;
        Serial.print("[STAT] frames=");
        Serial.print(rx.framesDecoded());
        Serial.print(" errors=");
        Serial.print(rx.errors());
        Serial.print(" bytes=");
        Serial.println(rx.bytesReceived());
    }
}
