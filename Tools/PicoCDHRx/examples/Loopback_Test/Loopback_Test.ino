/*
 * Loopback_Test for PicoCDHRx
 *
 * Runs with a single Pico and no external hardware.  Every supported message
 * is encoded, pushed through the real LFP stream parser, and ASN.1-decoded.
 * The test also checks that a frame with a corrupted CRC is rejected.
 *
 * Optional UART loopback: set PICO_UART_LOOPBACK to 1 and put a jumper
 * between GP0 (TX) and GP1 (RX).  That additionally verifies the UART pins
 * and baud rate by sending a frame out of Serial1 and receiving it back.
 */

#include <PicoCDHRx.h>

#define PICO_UART_LOOPBACK 0

PicoCDHRx rx;

void setup() {
    Serial.begin(115200);

    const uint32_t start = millis();
    while (!Serial && (millis() - start) < 3000) {
        delay(10);
    }

    Serial.println();
    Serial.println("Pico CDH_Rx loopback / self-test");
    Serial.println("No external hardware is required for the ASN.1 test.");
    Serial.println();

    delay(100);

    const bool ok = rx.selfTest(Serial);

#if PICO_UART_LOOPBACK
    Serial.println("UART loopback: GP0 (TX) must be jumpered to GP1 (RX)");
    Serial1.setTX(0);
    Serial1.setRX(1);
    Serial1.begin(115200);
    rx.begin(Serial1, Serial);
    rx.setVerbose(false);

    const uint32_t before = rx.framesDecoded();
    rx.sendBmsSystemStatus(1, 0xCAFE);

    const uint32_t waitStart = millis();
    while ((millis() - waitStart) < 1000 && rx.framesDecoded() == before) {
        rx.poll();
        delay(1);
    }

    Serial.print("UART loopback frames: ");
    Serial.println(rx.framesDecoded() - before);
#endif

    Serial.println();
    Serial.println(ok ? "SELF-TEST PASSED" : "SELF-TEST FAILED");
}

void loop() {
    /* Nothing to do; the test runs once in setup(). */
    delay(1000);
}
