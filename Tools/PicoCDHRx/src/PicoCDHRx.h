/*
 * PicoCDHRx - Arduino library for the CDH receiver / COMMS-side LFP test link.
 *
 * This is a Raspberry Pi Pico (RP2040) Arduino port of
 * application/Tools/CDH_Rx/src/main.c.  It speaks the same Lightweight
 * Framing Protocol (LFP) and ASN.1/uPER messages as the Zephyr images.
 *
 * The link is a plain 3.3 V UART (default 115200 8N1).  On a Pico,
 * Serial1 is UART0 on GP0 (TX) / GP1 (RX).
 */
#pragma once

#include <Arduino.h>

/** One battery cell as carried in a BMS power status response. */
struct PicoBmsCell {
    bool overvoltage;
    bool undervoltage;
    uint16_t voltage;
};

/** One battery pack as carried in a BMS power status response. */
struct PicoBmsPack {
    PicoBmsCell cellA;
    PicoBmsCell cellB;
    uint16_t currentDraw;
    uint16_t currentCharge;
    uint16_t voltage;
    bool overcurrent;
};

/** Payload for a BMSPowerStatusResponse. */
struct PicoBmsPowerStatus {
    PicoBmsPack batteryPack1;
    PicoBmsPack batteryPack2;
};

/** Payload for a PDSConverterMonitorResponse. */
struct PicoPdsConverterMonitor {
    uint16_t int5vVs;
    uint16_t reg5vVs;
    uint16_t converterA5vVs;
    uint16_t converterB5vVs;
    uint16_t temperatureSense;
};

class PicoCDHRx {
public:
    PicoCDHRx();
    ~PicoCDHRx();

    PicoCDHRx(const PicoCDHRx &) = delete;
    PicoCDHRx &operator=(const PicoCDHRx &) = delete;

    /**
     * Attach the LFP UART and the print stream used for decoded telemetry.
     * The caller owns and configures both (for example Serial1.begin(115200)).
     * Returns false if either pointer is null.
     */
    bool begin(Stream &link, Print &out);
    void end();

    /** Drain bytes currently available on the link, feed the LFP parser, and flush delayed replies. */
    void poll();

    /** Feed bytes directly.  Useful for unit tests and internal loopback. */
    void feed(const uint8_t *data, size_t len);
    void feedByte(uint8_t byte);

    /*
     * Transmit helpers.  These match the CDH_App / BMS / PDS ASN.1 setup:
     * requests are sent by the initiator, responses by the target system.
     */

    /** Send the same COMMSDummyRequest that CDH_Rx/src/main.c sends. */
    bool sendDummyRequest(uint32_t placeholder = 0xDEADBEEF);

    bool sendBmsPowerStatus(const PicoBmsPowerStatus &status);
    bool sendBmsTemperatureStatus(const int32_t thermistors[8]);
    bool sendPdsSystemStatus(uint8_t version, uint32_t uptime);
    bool sendPdsHealthCheck(const uint8_t hash[16]);
    bool sendPdsConverterMonitor(const PicoPdsConverterMonitor &monitor);

    /*
     * Mock CDH responder mode (for pretending to be CDH when connected to
     * a SAMV71 running COMMS_App over UART2).
     */

    /**
     * When enabled, incoming CdhCommandRequest frames automatically update
     * mock CDH state and transmit a matching CdhCommandResponse over the link.
     * Default: disabled.
     */
    void setCdhMockMode(bool enabled);
    bool cdhMockMode() const;

    /**
     * Optional non-blocking artificial delay (ms) before transmitting each
     * CdhCommandResponse in mock CDH mode. Useful for testing COMMS timeouts
     * and stale-reply filtering (e.g. 1500 ms vs COMMS 1000 ms timeout).
     */
    void setReplyDelayMs(uint32_t delayMs);
    uint32_t replyDelayMs() const;

    /** Send an unsolicited CdhModeNotification (CDH -> COMMS) with current mock state. */
    bool sendCdhModeNotification();

    /**
     * Send an unsolicited CdhLogTelemetry (CDH -> COMMS) wrapping a
     * PDSSystemStatusResponse so COMMS_App stores it in LittleFS.
     * If @p timestamp is 0, uses the mock Unix clock (if set via setTime) or 0.
     */
    bool sendCdhLogPdsSystemStatus(uint8_t version, uint32_t uptime,
                                   uint32_t timestamp = 0);

    /** Print current mock CDH state (mode, uptime, Unix clock, counters) to @p out. */
    void printCdhState();

    /** Enable/disable header and transmit logging (default: enabled). */
    void setVerbose(bool enabled);
    bool verbose() const;

    /**
     * Print every valid incoming LFP frame: sequence number, timestamp,
     * header fields and raw body.  Decoded ASN.1 fields are still printed.
     * This is independent of setVerbose(); use it for a passive monitor.
     */
    void setFrameLog(bool enabled);
    bool frameLog() const;

    uint32_t framesDecoded() const;
    uint32_t errors() const;
    uint32_t bytesReceived() const;
    uint32_t lastFrameMillis() const;

    /**
     * Encode every supported message, push it through the real LFP stream
     * parser and verify that ASN.1 decoding succeeds.  No UART or external
     * hardware is required.  Results are written to @p out.
     */
    bool selfTest(Print &out);

private:
    void *impl_;
};
