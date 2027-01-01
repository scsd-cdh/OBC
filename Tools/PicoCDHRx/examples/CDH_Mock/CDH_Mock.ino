/*
 * CDH_Mock for Raspberry Pi Pico (RP2040)
 *
 * Pretends to be the CDH board over 3.3 V UART so you can test COMMS_App on a
 * single SAMV71 board.
 *
 * Wiring (SAMV71 COMMS_App cdh-link = uart2 on PD25/PD26, 115200 8N1):
 *   Pico GP0 (UART0 TX) -> SAMV71 PD25 (UART2 RX)
 *   Pico GP1 (UART0 RX) <- SAMV71 PD26 (UART2 TX)
 *   Pico GND            -- SAMV71 GND
 *
 * What it does:
 *   - Automatically decodes incoming CdhCommandRequest LFP frames from COMMS,
 *     updates mock CDH state (mode, Unix clock), and sends back a matching
 *     CdhCommandResponse.
 *   - Accepts single-key commands over USB Serial (115200 baud) to inject
 *     unsolicited CDH -> COMMS traffic and simulate slow/timed-out replies.
 */

#include <PicoCDHRx.h>

#define LFP_TX_PIN 0
#define LFP_RX_PIN 1
#define LFP_BAUD   115200

PicoCDHRx cdh;

static void printHelp() {
    Serial.println();
    Serial.println("=== Pico CDH_Mock commands (USB Serial) ===");
    Serial.println("  m - Send unsolicited CdhModeNotification to COMMS");
    Serial.println("  t - Send sample BMS + PDS telemetry frames to COMMS");
    Serial.println("  d - Toggle artificial reply delay (0 ms <-> 1500 ms) to test COMMS timeout/stale replies");
    Serial.println("  s - Print current mock CDH state & frame counters");
    Serial.println("  r - Toggle raw LFP frame hex dump");
    Serial.println("  x - Run offline LFP/ASN.1 self-test");
    Serial.println("  h - Show this menu");
    Serial.println();
}

static void sendSampleTelemetry() {
    static uint32_t uptime = 1;
    const int32_t temps[8] = {25000, 25500, 26000, 26500,
                              27000, 27500, 28000, 28500};
    cdh.sendBmsTemperatureStatus(temps);
    cdh.sendPdsSystemStatus(1, uptime);
    uptime += 10;
}

void setup() {
    Serial.begin(115200);

    const uint32_t start = millis();
    while (!Serial && (millis() - start) < 3000) {
        delay(10);
    }

    Serial.println();
    Serial.println("Pico CDH_Mock - CDH emulator for testing COMMS_App");
    Serial.println("UART0: GP0=TX -> SAMV71 PD25 (RX), GP1=RX <- SAMV71 PD26 (TX), 115200 8N1");

    Serial1.setTX(LFP_TX_PIN);
    Serial1.setRX(LFP_RX_PIN);
    Serial1.begin(LFP_BAUD);

    cdh.begin(Serial1, Serial);
    cdh.setCdhMockMode(true);
    cdh.setVerbose(true);
    cdh.setFrameLog(false);

    printHelp();
    cdh.printCdhState();
}

void loop() {
    cdh.poll();

    while (Serial.available() > 0) {
        const char ch = (char)Serial.read();
        switch (ch) {
        case 'm':
        case 'M':
            cdh.sendCdhModeNotification();
            break;
        case 't':
        case 'T':
            sendSampleTelemetry();
            break;
        case 'd':
        case 'D':
            cdh.setReplyDelayMs(cdh.replyDelayMs() == 0 ? 1500 : 0);
            Serial.print("Reply delay set to ");
            Serial.print(cdh.replyDelayMs());
            Serial.println(" ms");
            break;
        case 's':
        case 'S':
            cdh.printCdhState();
            break;
        case 'r':
        case 'R':
            cdh.setFrameLog(!cdh.frameLog());
            Serial.print("Raw frame log: ");
            Serial.println(cdh.frameLog() ? "ON" : "OFF");
            break;
        case 'x':
        case 'X':
            cdh.selfTest(Serial);
            break;
        case 'h':
        case 'H':
        case '?':
            printHelp();
            break;
        default:
            break;
        }
    }
}
