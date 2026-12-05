/*
 * LFP_Monitor for PicoCDHRx
 *
 * Passive monitor: prints every valid incoming LFP frame, its raw body, and
 * the decoded ASN.1 fields when the message type is known.  It does not
 * transmit anything.
 *
 * Wiring:
 *   Pico GP1 (RX) <- peer TX
 *   Pico GND      -- peer GND
 *   (GP0/TX is not used by this sketch)
 *
 * Console: USB Serial, 115200 baud.
 */

#include <PicoCDHRx.h>

#define LFP_TX_PIN 0
#define LFP_RX_PIN 1
#define LFP_BAUD 115200

PicoCDHRx monitor;

void setup() {
    Serial.begin(115200);

    const uint32_t start = millis();
    while (!Serial && (millis() - start) < 3000) {
        delay(10);
    }

    Serial.println();
    Serial.println("Pico LFP monitor (passive, no transmit)");
    Serial.println("UART0: GP1=RX, 115200 8N1");
    Serial.println("Each frame prints header + raw body + decoded ASN.1 fields.");
    Serial.println();

    Serial1.setTX(LFP_TX_PIN);
    Serial1.setRX(LFP_RX_PIN);
    Serial1.begin(LFP_BAUD);

    monitor.begin(Serial1, Serial);
    monitor.setVerbose(false);   /* [FRAME] lines are enough; no duplicate header */
    monitor.setFrameLog(true);   /* print every valid frame and raw body */
}

void loop() {
    monitor.poll();

    static uint32_t nextStats = 10000;
    if ((int32_t)(millis() - nextStats) >= 0) {
        nextStats = millis() + 10000;
        Serial.print("[STAT] frames=");
        Serial.print(monitor.framesDecoded());
        Serial.print(" errors=");
        Serial.print(monitor.errors());
        Serial.print(" bytes=");
        Serial.println(monitor.bytesReceived());
    }
}
