/*
 * Telemetry_Generator for PicoCDHRx
 *
 * Emits the BMS and PDS response messages that CDH_App normally forwards over
 * UART2.  Use it as a stand-in peer when the real CDH_App / peripheral boards
 * are not available:
 *
 *   Pico #1 (this sketch) GP0 TX -> Pico #2 GP1 RX
 *   Pico #1 GND            -- Pico #2 GND
 *   Pico #2 runs examples/CDH_Rx
 *
 * This is a receive-path test generator, not a full BMS/PDS replacement: it
 * sends telemetry periodically instead of answering individual requests.
 */

#include <PicoCDHRx.h>

#define LFP_TX_PIN 0
#define LFP_RX_PIN 1
#define LFP_BAUD 115200
#define PERIOD_MS 2000

PicoCDHRx tx;

static PicoBmsPowerStatus makePowerStatus() {
    PicoBmsPowerStatus status;

    status.batteryPack1.cellA.overvoltage = false;
    status.batteryPack1.cellA.undervoltage = false;
    status.batteryPack1.cellA.voltage = 0x1000; /* 3.300 V */
    status.batteryPack1.cellB.overvoltage = false;
    status.batteryPack1.cellB.undervoltage = false;
    status.batteryPack1.cellB.voltage = 0x0FFF;
    status.batteryPack1.currentDraw = 0x0200;
    status.batteryPack1.currentCharge = 0x0100;
    status.batteryPack1.voltage = 0x3000; /* 9.900 V */
    status.batteryPack1.overcurrent = false;

    status.batteryPack2.cellA.overvoltage = false;
    status.batteryPack2.cellA.undervoltage = false;
    status.batteryPack2.cellA.voltage = 0x0FF0;
    status.batteryPack2.cellB.overvoltage = true;
    status.batteryPack2.cellB.undervoltage = false;
    status.batteryPack2.cellB.voltage = 0x0FE0;
    status.batteryPack2.currentDraw = 0x0210;
    status.batteryPack2.currentCharge = 0x0110;
    status.batteryPack2.voltage = 0x2FF0; /* 9.898 V */
    status.batteryPack2.overcurrent = false;

    return status;
}

static void sendAll(uint32_t uptime) {
    const int32_t temperatures[8] = {25000, 26000, 27000, 28000,
                                     29000, 30000, 31000, 32000};

    uint8_t hash[16];
    for (uint8_t i = 0; i < sizeof(hash); ++i) {
        hash[i] = (uint8_t)(0xA0 + i + (uptime & 0x0F));
    }

    PicoPdsConverterMonitor converter;
    converter.int5vVs = 0x0F00;
    converter.reg5vVs = 0x1000;
    converter.converterA5vVs = 0x1100;
    converter.converterB5vVs = 0x1200;
    converter.temperatureSense = 0x0800;

    tx.sendBmsPowerStatus(makePowerStatus());
    tx.sendBmsTemperatureStatus(temperatures);
    tx.sendPdsSystemStatus(2, uptime);
    tx.sendPdsHealthCheck(hash);
    tx.sendPdsConverterMonitor(converter);
}

void setup() {
    Serial.begin(115200);

    const uint32_t start = millis();
    while (!Serial && (millis() - start) < 3000) {
        delay(10);
    }

    Serial.println();
    Serial.println("Pico CDH_Rx telemetry generator");
    Serial.println("UART0: GP0=TX GP1=RX, 115200 8N1");
    Serial.println("Sending BMS/PDS responses every 2 s");
    Serial.println();

    Serial1.setTX(LFP_TX_PIN);
    Serial1.setRX(LFP_RX_PIN);
    Serial1.begin(LFP_BAUD);

    tx.begin(Serial1, Serial);
    tx.setVerbose(true);
}

void loop() {
    static uint32_t next = 0;
    if ((int32_t)(millis() - next) >= 0) {
        next = millis() + PERIOD_MS;
        sendAll(millis() / 1000);
    }

    /* No receive path in this sketch. */
    delay(5);
}
