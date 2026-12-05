# PicoCDHRx

Arduino library for the **Raspberry Pi Pico (RP2040)** that replaces the
Zephyr `application/Tools/CDH_Rx` test tool when the second SAMV71 board is not
available.

It uses the same **Lightweight Framing Protocol (LFP)** and the same generated
**ASN.1/uPER** message definitions as `CDH_App`, so it understands real
telemetry from the flight software. It can also generate the BMS/PDS response
messages for testing a receiver without a CDH_App board.

## What it does

- Receives LFP frames over a 3.3 V UART (115200 8N1 by default).
- Decodes and prints `BMSSystemStatusResponse`, `BMSPowerStatusResponse`,
  `BMSTemperatureStatusResponse`, `PDSSystemStatusResponse`,
  `PDSHealthCheckResponse`, and `PDSConverterMonitorResponse`.
- Sends the same `COMMSDummyRequest` as `CDH_Rx/src/main.c` every 3 seconds
  (COMMS initiator → CDH target).
- Prints LFP stream errors, the last UART bytes, and an ASN.1 error line.
- Includes a no-hardware `selfTest()` that encodes every message, parses it
  through the real LFP stream decoder, verifies ASN.1 decoding, and checks that
  a corrupted CRC is rejected.
- Exposes send helpers for all six telemetry responses for traffic generation.

## Hardware / wiring

| Pico | Peer (SAMV71 UART2 or another Pico) |
| ---- | ----------------------------------- |
| GP0 (UART0 TX) | Peer RX |
| GP1 (UART0 RX) | Peer TX |
| GND | GND |

Use **3.3 V UART levels only**. The SAMV71 Xplained board and the Pico are both
3.3 V, but do not connect an RS-232 transceiver directly.

On a Pico, `Serial1` is UART0 (GP0/GP1) and `Serial2` is UART1 (GP4/GP5). The
examples use `Serial1`; change the pins or use `Serial2` if your wiring differs.

## Install

### Arduino IDE

This is a normal Arduino library (`library.properties` + `src/` + `examples/`).
PlatformIO is **not** required; it was only used to compile-check the examples.

#### 1. Install the arduino-pico core

The examples use the Earle Philhower core's `Serial1.setTX()` / `setRX()` API,
so use that core rather than the Arduino Mbed OS RP2040 core.

1. **File → Preferences → Additional boards manager URLs**, add:
   `https://github.com/earlephilhower/arduino-pico/releases/download/global/package_rp2040_index.json`
2. **Tools → Board → Boards Manager**, search for `pico`, and install
   **Raspberry Pi Pico/RP2040/RP2350 by Earle Philhower**.
3. Select **Tools → Board → Raspberry Pi Pico** (or Pico 2).

#### 2a. Import by symlink/copy (recommended on this machine)

```bash
mkdir -p ~/Arduino/libraries
ln -s /home/brendan/dev/zephyr_obc/application/Tools/PicoCDHRx \
      ~/Arduino/libraries/PicoCDHRx

# Verify the library is at the level Arduino expects:
ls ~/Arduino/libraries/PicoCDHRx/library.properties
```

If your IDE uses a different sketchbook folder, check
**File → Preferences → Sketchbook location** and put the library under
`<sketchbook>/libraries/PicoCDHRx` instead.

Restart the Arduino IDE. The examples appear under
**File → Examples → PicoCDHRx**.

#### 2b. Import with “Add .ZIP Library”

Create a zip whose root contains the `PicoCDHRx` folder:

```bash
cd /home/brendan/dev/zephyr_obc/application/Tools
zip -r /tmp/PicoCDHRx.zip PicoCDHRx
```

Then in the IDE choose
**Sketch → Include Library → Add .ZIP Library…** and select
`/tmp/PicoCDHRx.zip`. Restart the IDE if the examples do not appear.

Avoid double nesting such as
`~/Arduino/libraries/PicoCDHRx/PicoCDHRx/library.properties`.

#### 3. Open and upload an example

**File → Examples → PicoCDHRx → Loopback_Test** is the best first test: it
needs no wiring. Select the Pico port under **Tools → Port**, then upload.
Open **Tools → Serial Monitor** at 115200 baud.

The other examples are **CDH_Rx** (the receiver) and **Telemetry_Generator**.
`Serial` is the USB console; `Serial1` is the UART link.

### PlatformIO (optional)

```ini
[env:pico]
platform = raspberrypi
board = rpipico
framework = arduino
lib_extra_dirs = /home/brendan/dev/zephyr_obc/application/Tools
lib_deps = PicoCDHRx
```

## Examples

| Example | Purpose |
| ------- | ------- |
| `CDH_Rx` | The direct port of `Tools/CDH_Rx/src/main.c`: receive telemetry, print it, send the dummy request every 3 s. |
| `Loopback_Test` | Single-Pico self-test; no wiring needed. Optionally jumper GP0→GP1 and set `PICO_UART_LOOPBACK` to 1 to also test the actual UART. |
| `Telemetry_Generator` | Emits BMS/PDS telemetry every 2 s. Use a second Pico running `CDH_Rx` to test the receive path end to end. |
| `LFP_Monitor` | Passive monitor: prints every valid frame's header, raw body, and decoded ASN.1 fields. Does not transmit. |

`Serial` (USB CDC) is the console. `Serial1` is the LFP link. Open the serial
monitor at 115200 baud; the decoded telemetry is printed there.

To see every incoming frame, including raw body bytes, use `LFP_Monitor`, or call
`rx.setFrameLog(true)` in any sketch. The `CDH_Rx` example exposes this as
`SHOW_RAW_FRAMES` at the top of the file.

## Minimal sketch

```cpp
#include <PicoCDHRx.h>

PicoCDHRx rx;

void setup() {
    Serial.begin(115200);
    Serial1.setTX(0);
    Serial1.setRX(1);
    Serial1.begin(115200);
    rx.begin(Serial1, Serial);   // LFP link, console
}

void loop() {
    rx.poll();
}
```

## Differences from the Zephyr tool

- Output uses `Print`/`snprintf`, not Zephyr `LOG_*`. ADC values are printed as
  integer millivolts (`raw * 3300 / 4096`) instead of floating point, so no
  float `printf` support is required.
- The UART error dump keeps the last 64 bytes instead of a separate 128-byte ISR
  history.
- The LFP body buffer is 512 bytes; the largest response used here is far
  smaller.
- `selfTest()` is new and exists specifically to make the port testable without
  the rest of the hardware.

The dummy request direction is intentionally identical to `main.c`:

```text
initiator = COMMS (4), target = CDH (1), endpoint = COMMSDummyRequest (0)
```

This emulates the COMMS board sending an uplink request to CDH. To send from
CDH to COMMS instead, change the first two arguments in `Impl::encodeDummy()`
in `src/PicoCDHRx.cpp`.

## Regenerating the ASN.1 bindings

The generated files under `src/asn1/` are checked in so the library builds
offline. They were generated with the pinned `asn1scc 4.6.0.17` from
`application/APP/_asn1/`. If the schemas change, run:

```bash
./tools/regenerate_asn1.sh
```

The script uses `$ASN1SCC`, the asn1scc already in
`application/Tools/CDH_Rx/build/_asn1scc_tool/`, `asn1scc` on `PATH`, or a local
download of the pinned Linux release. `src/asn1/asn1_lfp.h` is hand-written
(vendored from `application/MIDDLEWARE/ASN1SCC/`) and is not overwritten.

The local copy of `asn1_lfp.h` has two small C++ compatibility casts
(`lfp_direction_t` and `unsigned char *`) so it can be used from the Arduino
`.cpp` facade. The wire format is unchanged.

## Layout

```text
PicoCDHRx/
├── examples/
│   ├── CDH_Rx/
│   ├── LFP_Monitor/
│   ├── Loopback_Test/
│   └── Telemetry_Generator/
├── src/
│   ├── PicoCDHRx.h        Arduino-facing C++ API
│   ├── PicoCDHRx.cpp      decode/print/encode/self-test
│   ├── lfp.h              vendored LFP headers
│   ├── lfp/               vendored LFP implementation
│   └── asn1/              generated ASN.1 + asn1_lfp.h
└── tools/regenerate_asn1.sh
```

The LFP implementation is copied unchanged from
`application/MIDDLEWARE/LFP`; the generated ASN.1 is copied from the same
schemas used by `Tools/CDH_Rx`.
