/*
 * Storage_Test for Raspberry Pi Pico (RP2040)
 *
 * Pretends to be the CDH board over 3.3 V UART and periodically sends
 * CdhLogTelemetry frames wrapping PDSSystemStatusResponse so COMMS_App stores
 * them into LittleFS.
 *
 * Wiring (SAMV71 COMMS_App cdh-link = uart2 on PD25/PD26, 115200 8N1):
 *   Pico GP0 (UART0 TX) -> SAMV71 PD25 (UART2 RX)
 *   Pico GP1 (UART0 RX) <- SAMV71 PD26 (UART2 TX)
 *   Pico GND            -- SAMV71 GND
 *
 * What it does:
 *   - Sends a CdhLogTelemetry (pdsSystem) frame every PERIOD_MS (default 1 s)
 *     with a monotonically incrementing uptime counter so stored records can
 *     be tracked in sequence.
 *   - Runs in CDH mock mode so incoming CdhCommandRequest frames from
 *     COMMS_App (getMode, setMode, setTime, nop, etc.) are answered normally
 *     and setTime updates the Unix timestamp stamped on log telemetry frames.
 *   - Accepts single-key commands over USB Serial (115200 baud) to pause/resume
 *     periodic sending or fire a burst of frames to test ring-buffer wrap.
 */

#include <PicoCDHRx.h>

#define LFP_TX_PIN   0
#define LFP_RX_PIN   1
#define LFP_BAUD     115200
#define PERIOD_MS    1000
#define PDS_VERSION  1
#define BURST_COUNT  50

PicoCDHRx cdh;
static bool periodicEnabled = true;
static uint32_t pdsUptime = 1;
static uint32_t sentLogs = 0;

static void printHelp() {
    Serial.println();
    Serial.println("=== Pico Storage_Test commands (USB Serial) ===");
    Serial.println("  p - Pause / resume periodic CdhLogTelemetry (pdsSystem)");
    Serial.println("  n - Send one CdhLogTelemetry (pdsSystem) frame now");
    Serial.println("  b - Send a burst of 50 frames (20 ms spacing) to test wrap");
    Serial.println("  s - Print current mock CDH state & sent log count");
    Serial.println("  r - Toggle raw LFP frame hex dump");
    Serial.println("  h - Show this menu");
    Serial.println();
}

static void sendOnePdsLog() {
    if (cdh.sendCdhLogPdsSystemStatus(PDS_VERSION, pdsUptime)) {
        sentLogs++;
        pdsUptime++;
    }
}

void setup() {
    Serial.begin(115200);

    const uint32_t start = millis();
    while (!Serial && (millis() - start) < 3000) {
        delay(10);
    }

    Serial.println();
    Serial.println("Pico Storage_Test - Periodic CdhLogTelemetry (PDSSystemStatus) sender");
    Serial.println("UART0: GP0=TX -> SAMV71 PD25 (RX), GP1=RX <- SAMV71 PD26 (TX), 115200 8N1");
    Serial.print("Sending CdhLogTelemetry (pdsSystem) every ");
    Serial.print(PERIOD_MS);
    Serial.println(" ms");

    Serial1.setTX(LFP_TX_PIN);
    Serial1.setRX(LFP_RX_PIN);
    Serial1.begin(LFP_BAUD);

    cdh.begin(Serial1, Serial);
    cdh.setCdhMockMode(true);
    cdh.setVerbose(true);
    cdh.setFrameLog(false);

    printHelp();
}

void loop() {
    cdh.poll();

    static uint32_t nextLogMs = 0;
    if (periodicEnabled && (int32_t)(millis() - nextLogMs) >= 0) {
        nextLogMs = millis() + PERIOD_MS;
        sendOnePdsLog();
    }

    while (Serial.available() > 0) {
        const char ch = (char)Serial.read();
        switch (ch) {
        case 'p':
        case 'P':
            periodicEnabled = !periodicEnabled;
            Serial.print("Periodic CdhLogTelemetry: ");
            Serial.println(periodicEnabled ? "ON" : "PAUSED");
            break;
        case 'n':
        case 'N':
            sendOnePdsLog();
            break;
        case 'b':
        case 'B':
            Serial.print("Sending burst of ");
            Serial.print(BURST_COUNT);
            Serial.println(" CdhLogTelemetry (pdsSystem) frames...");
            for (int i = 0; i < BURST_COUNT; ++i) {
                cdh.poll();
                sendOnePdsLog();
                delay(20);
            }
            Serial.println("Burst complete.");
            break;
        case 's':
        case 'S':
            cdh.printCdhState();
            Serial.print("[STORAGE TEST] periodic=");
            Serial.print(periodicEnabled ? "ON" : "PAUSED");
            Serial.print(" sentLogs=");
            Serial.print(sentLogs);
            Serial.print(" nextUptime=");
            Serial.println(pdsUptime);
            break;
        case 'r':
        case 'R':
            cdh.setFrameLog(!cdh.frameLog());
            Serial.print("Raw frame log: ");
            Serial.println(cdh.frameLog() ? "ON" : "OFF");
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
