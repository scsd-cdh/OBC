/*
 * PicoCspClient.ino
 *
 * Minimal, zero-dependency Arduino IDE test client for talking CSP v1 over
 * KISS/UART to COMMS_App on SAMV71 (UART4 @ 115200 8N1).
 *
 * Matches modules/lib/libcsp (csp_conf.version = 1, csp_if_kiss.c, csp_crc32.c).
 *
 * Wiring (3.3 V UART only):
 *   Pico GP0 (Serial1 TX) -> SAMV71 PD19 (UART4_RXD, J505 Pin 3 / RX1)
 *   Pico GP1 (Serial1 RX) -> SAMV71 PD18 (UART4_TXD, J505 Pin 4 / TX1)
 *   Pico GND              -> SAMV71 GND
 *
 * Arduino IDE setup (Earle Philhower arduino-pico core):
 *   Board: Raspberry Pi Pico (or Pico 2)
 *   Open Serial Monitor @ 115200 baud.
 *
 * Serial Monitor single-key commands:
 *   p - Send CSP ping (dport=1) to SERVER_ADDRESS (1)
 *   h - Send "Hello world N" to SERVER_PORT (10)
 *   u - Request CSP uptime (dport=6)
 *   b - Request CSP free buffers (dport=5)
 *   a - Toggle auto-ping every 2 s (default: ON)
 *   d - Cycle inter-byte TX delay: 0 us -> 250 us -> 500 us
 *       (Helps diagnose SAMV71 polling UART RX overrun drops)
 *   r - Toggle raw UART RX byte dump (default: ON)
 *   ? - Print help / stats
 */

#include <Arduino.h>
#include <stdint.h>
#include <string.h>

/* ---------------- Configuration ---------------- */

static constexpr uint8_t  PIN_UART_TX      = 0;       // GP0 -> SAMV71 PD18 (UART4_RXD)
static constexpr uint8_t  PIN_UART_RX      = 1;       // GP1 -> SAMV71 PD19 (UART4_TXD)
static constexpr uint32_t UART_BAUD        = 115200;

static constexpr uint8_t  CLIENT_ADDRESS   = 10;      // Pico CSP node address (0..31)
static constexpr uint8_t  SERVER_ADDRESS   = 1;       // Matches COMMS_App main.h
static constexpr uint8_t  CLIENT_PORT      = 16;      // Arbitrary source port
static constexpr uint8_t  SERVER_PORT      = 10;      // Matches COMMS_App main.h

static constexpr uint8_t  CSP_PORT_PING     = 1;
static constexpr uint8_t  CSP_PORT_BUF_FREE = 5;
static constexpr uint8_t  CSP_PORT_UPTIME   = 6;
static constexpr uint8_t  CSP_PRIO_NORM     = 2;

static constexpr uint32_t AUTO_PING_MS      = 2000;
static constexpr size_t   MAX_FRAME_BYTES   = 264;    // 4B hdr + 256B data + 4B CRC

/* KISS control bytes (must match csp_if_kiss.c) */
static constexpr uint8_t KISS_FEND     = 0xC0;
static constexpr uint8_t KISS_FESC     = 0xDB;
static constexpr uint8_t KISS_TFEND    = 0xDC;
static constexpr uint8_t KISS_TFESC    = 0xDD;
static constexpr uint8_t KISS_TNC_DATA = 0x00;

/* ---------------- Runtime state ---------------- */

static bool     g_auto_ping     = true;
static bool     g_dump_raw_rx   = true;
static uint16_t g_tx_byte_delay = 0;      // microseconds between TX bytes
static uint32_t g_last_ping_ms  = 0;
static uint32_t g_ping_sent_ms  = 0;
static bool     g_ping_pending  = false;
static uint8_t  g_hello_seq     = 0;

static uint32_t g_tx_frames     = 0;
static uint32_t g_rx_ok         = 0;
static uint32_t g_rx_bad_crc    = 0;
static uint32_t g_rx_short      = 0;
static uint32_t g_rx_raw_bytes  = 0;

/* ---------------- CRC-32C (Castagnoli, matches libcsp/src/csp_crc32.c) ---------------- */

static uint32_t csp_crc32c(const uint8_t *data, size_t len) {
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < len; i++) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; bit++) {
      if (crc & 1u) {
        crc = (crc >> 1) ^ 0x82F63B78u;
      } else {
        crc >>= 1;
      }
    }
  }
  return crc ^ 0xFFFFFFFFu;
}

static void write_be32(uint8_t *dst, uint32_t val) {
  dst[0] = (uint8_t)(val >> 24);
  dst[1] = (uint8_t)(val >> 16);
  dst[2] = (uint8_t)(val >> 8);
  dst[3] = (uint8_t)(val);
}

static uint32_t read_be32(const uint8_t *src) {
  return ((uint32_t)src[0] << 24) |
         ((uint32_t)src[1] << 16) |
         ((uint32_t)src[2] << 8)  |
         ((uint32_t)src[3]);
}

/* ---------------- CSP v1 header pack / unpack ---------------- */

static uint32_t pack_csp_v1_header(uint8_t pri, uint8_t src, uint8_t dst,
                                   uint8_t dport, uint8_t sport, uint8_t flags) {
  return (((uint32_t)(pri   & 0x03u)) << 30) |
         (((uint32_t)(src   & 0x1Fu)) << 25) |
         (((uint32_t)(dst   & 0x1Fu)) << 20) |
         (((uint32_t)(dport & 0x3Fu)) << 14) |
         (((uint32_t)(sport & 0x3Fu)) << 8)  |
         (((uint32_t)(flags & 0xFFu)) << 0);
}

/* ---------------- Hex dump helper ---------------- */

static void print_hex(const uint8_t *buf, size_t len) {
  for (size_t i = 0; i < len; i++) {
    if (buf[i] < 0x10) {
      Serial.print('0');
    }
    Serial.print(buf[i], HEX);
    if (i + 1 < len) {
      Serial.print(' ');
    }
  }
}

/* ---------------- KISS TX ---------------- */

static void uart_tx_byte(uint8_t b) {
  Serial1.write(b);
  if (g_tx_byte_delay > 0) {
    Serial1.flush();
    delayMicroseconds(g_tx_byte_delay);
  }
}

static void kiss_send_escaped(uint8_t b) {
  if (b == KISS_FEND) {
    uart_tx_byte(KISS_FESC);
    uart_tx_byte(KISS_TFEND);
  } else if (b == KISS_FESC) {
    uart_tx_byte(KISS_FESC);
    uart_tx_byte(KISS_TFESC);
  } else {
    uart_tx_byte(b);
  }
}

static void csp_send_packet(uint8_t dst, uint8_t dport,
                            const uint8_t *payload, size_t payload_len) {
  if (payload_len > 252) {
    Serial.println("[TX] Payload too large");
    return;
  }

  uint8_t frame[MAX_FRAME_BYTES];
  uint32_t hdr_raw = pack_csp_v1_header(CSP_PRIO_NORM, CLIENT_ADDRESS, dst,
                                        dport, CLIENT_PORT, 0);

  write_be32(frame, hdr_raw);
  if (payload_len > 0 && payload != nullptr) {
    memcpy(frame + 4, payload, payload_len);
  }

  /* Match libcsp csp_if_kiss.c: append big-endian CRC-32C over payload */
  uint32_t crc = csp_crc32c(frame + 4, payload_len);
  write_be32(frame + 4 + payload_len, crc);

  size_t frame_len = 4 + payload_len + 4;

  uart_tx_byte(KISS_FEND);
  uart_tx_byte(KISS_TNC_DATA);
  for (size_t i = 0; i < frame_len; i++) {
    kiss_send_escaped(frame[i]);
  }
  uart_tx_byte(KISS_FEND);
  Serial1.flush();

  g_tx_frames++;

  Serial.print("[TX #");
  Serial.print(g_tx_frames);
  Serial.print("] src=");
  Serial.print(CLIENT_ADDRESS);
  Serial.print(" dst=");
  Serial.print(dst);
  Serial.print(" dport=");
  Serial.print(dport);
  Serial.print(" len=");
  Serial.print(payload_len);
  Serial.print(" (delay=");
  Serial.print(g_tx_byte_delay);
  Serial.print("us) data=[");
  print_hex(payload, payload_len);
  Serial.println("]");
}

/* ---------------- KISS RX state machine ---------------- */

static constexpr uint8_t KISS_IDLE     = 0;
static constexpr uint8_t KISS_WAIT_CMD = 1;
static constexpr uint8_t KISS_DATA     = 2;
static constexpr uint8_t KISS_ESC      = 3;

static uint8_t g_rx_state = KISS_IDLE;
static uint8_t g_rx_buf[MAX_FRAME_BYTES];
static size_t  g_rx_len = 0;

static void handle_kiss_frame(const uint8_t *frame, size_t len) {
  if (len < 8) {
    g_rx_short++;
    Serial.print("[RX] Short frame (len=");
    Serial.print(len);
    Serial.print("): ");
    print_hex(frame, len);
    Serial.println();
    return;
  }

  uint32_t raw   = read_be32(frame);
  uint8_t  src   = (uint8_t)((raw >> 25) & 0x1Fu);
  uint8_t  dst   = (uint8_t)((raw >> 20) & 0x1Fu);
  uint8_t  dport = (uint8_t)((raw >> 14) & 0x3Fu);
  uint8_t  sport = (uint8_t)((raw >> 8)  & 0x3Fu);
  uint8_t  flags = (uint8_t)((raw >> 0)  & 0xFFu);

  size_t payload_len = len - 8;
  const uint8_t *payload = frame + 4;
  uint32_t rx_crc = read_be32(frame + len - 4);

  /* Accept CRC-32C over payload OR over (header + payload), matching libcsp */
  uint32_t crc_data_only = csp_crc32c(payload, payload_len);
  uint32_t crc_with_hdr  = csp_crc32c(frame, 4 + payload_len);
  bool crc_ok = (rx_crc == crc_data_only) || (rx_crc == crc_with_hdr);

  if (!crc_ok) {
    g_rx_bad_crc++;
    Serial.print("[RX] BAD CRC! got=0x");
    Serial.print(rx_crc, HEX);
    Serial.print(" exp_data=0x");
    Serial.print(crc_data_only, HEX);
    Serial.print(" exp_hdr=0x");
    Serial.print(crc_with_hdr, HEX);
    Serial.print(" frame=[");
    print_hex(frame, len);
    Serial.println("]");
    return;
  }

  g_rx_ok++;
  Serial.print("[RX OK #");
  Serial.print(g_rx_ok);
  Serial.print("] src=");
  Serial.print(src);
  Serial.print(" dst=");
  Serial.print(dst);
  Serial.print(" sport=");
  Serial.print(sport);
  Serial.print(" dport=");
  Serial.print(dport);
  Serial.print(" flags=0x");
  Serial.print(flags, HEX);
  Serial.print(" len=");
  Serial.print(payload_len);

  if (sport == CSP_PORT_PING && g_ping_pending) {
    uint32_t rtt = millis() - g_ping_sent_ms;
    g_ping_pending = false;
    Serial.print(" PONG rtt=");
    Serial.print(rtt);
    Serial.print("ms");
  } else if (sport == CSP_PORT_UPTIME && payload_len == 4) {
    Serial.print(" UPTIME=");
    Serial.print(read_be32(payload));
    Serial.print("s");
  } else if (sport == CSP_PORT_BUF_FREE && payload_len == 4) {
    Serial.print(" BUF_FREE=");
    Serial.print(read_be32(payload));
  }

  Serial.print(" data=[");
  print_hex(payload, payload_len);
  Serial.println("]");
}

static void poll_uart_rx() {
  bool printed_raw = false;

  while (Serial1.available() > 0) {
    uint8_t b = (uint8_t)Serial1.read();
    g_rx_raw_bytes++;

    if (g_dump_raw_rx) {
      if (!printed_raw) {
        Serial.print("[RAW RX] ");
        printed_raw = true;
      }
      if (b < 0x10) {
        Serial.print('0');
      }
      Serial.print(b, HEX);
      Serial.print(' ');
    }

    switch (g_rx_state) {
      case KISS_IDLE:
        if (b == KISS_FEND) {
          g_rx_len = 0;
          g_rx_state = KISS_WAIT_CMD;
        }
        break;

      case KISS_WAIT_CMD:
        if (b == KISS_FEND) {
          /* Back-to-back FEND, stay ready for command byte */
          g_rx_len = 0;
        } else {
          /* Skip TNC command byte (0x00) */
          g_rx_state = KISS_DATA;
        }
        break;

      case KISS_DATA:
        if (b == KISS_FEND) {
          if (printed_raw) {
            Serial.println();
            printed_raw = false;
          }
          if (g_rx_len > 0) {
            handle_kiss_frame(g_rx_buf, g_rx_len);
          }
          g_rx_len = 0;
          g_rx_state = KISS_IDLE;
        } else if (b == KISS_FESC) {
          g_rx_state = KISS_ESC;
        } else if (g_rx_len < MAX_FRAME_BYTES) {
          g_rx_buf[g_rx_len++] = b;
        } else {
          Serial.println("\n[RX] Frame overflow, resetting");
          g_rx_len = 0;
          g_rx_state = KISS_IDLE;
        }
        break;

      case KISS_ESC:
        if (b == KISS_TFEND && g_rx_len < MAX_FRAME_BYTES) {
          g_rx_buf[g_rx_len++] = KISS_FEND;
        } else if (b == KISS_TFESC && g_rx_len < MAX_FRAME_BYTES) {
          g_rx_buf[g_rx_len++] = KISS_FESC;
        }
        g_rx_state = KISS_DATA;
        break;
    }
  }

  if (printed_raw) {
    Serial.println();
  }
}

/* ---------------- Test commands ---------------- */

static void send_ping() {
  static const uint8_t kPingPayload[8] = {0, 1, 2, 3, 4, 5, 6, 7};
  g_ping_sent_ms = millis();
  g_ping_pending = true;
  csp_send_packet(SERVER_ADDRESS, CSP_PORT_PING, kPingPayload, sizeof(kPingPayload));
}

static void send_hello() {
  char msg[24];
  int n = snprintf(msg, sizeof(msg), "Hello world %u", (unsigned)g_hello_seq++);
  if (n > 0) {
    csp_send_packet(SERVER_ADDRESS, SERVER_PORT, (const uint8_t *)msg, (size_t)n + 1);
  }
}

static void send_uptime() {
  csp_send_packet(SERVER_ADDRESS, CSP_PORT_UPTIME, nullptr, 0);
}

static void send_buf_free() {
  csp_send_packet(SERVER_ADDRESS, CSP_PORT_BUF_FREE, nullptr, 0);
}

static void print_help() {
  Serial.println();
  Serial.println("=== Pico CSP v1 / KISS Client ===");
  Serial.print("UART0 (GP0 TX / GP1 RX) @ ");
  Serial.print(UART_BAUD);
  Serial.print(" baud | local=");
  Serial.print(CLIENT_ADDRESS);
  Serial.print(" server=");
  Serial.print(SERVER_ADDRESS);
  Serial.print(" port=");
  Serial.println(SERVER_PORT);
  Serial.println("Commands: [p]ing  [h]ello  [u]ptime  [b]uf_free  [a]uto-ping  [d]elay  [r]aw-rx  [?]stats");
  Serial.print("Stats: tx=");
  Serial.print(g_tx_frames);
  Serial.print(" rx_ok=");
  Serial.print(g_rx_ok);
  Serial.print(" bad_crc=");
  Serial.print(g_rx_bad_crc);
  Serial.print(" short=");
  Serial.print(g_rx_short);
  Serial.print(" raw_bytes=");
  Serial.print(g_rx_raw_bytes);
  Serial.print(" tx_delay=");
  Serial.print(g_tx_byte_delay);
  Serial.println("us");
  Serial.println();
}

static void poll_console() {
  while (Serial.available() > 0) {
    char c = (char)Serial.read();
    switch (c) {
      case 'p':
      case 'P':
        send_ping();
        break;
      case 'h':
      case 'H':
        send_hello();
        break;
      case 'u':
      case 'U':
        send_uptime();
        break;
      case 'b':
      case 'B':
        send_buf_free();
        break;
      case 'a':
      case 'A':
        g_auto_ping = !g_auto_ping;
        Serial.print("Auto-ping: ");
        Serial.println(g_auto_ping ? "ON" : "OFF");
        break;
      case 'd':
      case 'D':
        if (g_tx_byte_delay == 0) {
          g_tx_byte_delay = 250;
        } else if (g_tx_byte_delay == 250) {
          g_tx_byte_delay = 500;
        } else {
          g_tx_byte_delay = 0;
        }
        Serial.print("TX inter-byte delay: ");
        Serial.print(g_tx_byte_delay);
        Serial.println(" us");
        break;
      case 'r':
      case 'R':
        g_dump_raw_rx = !g_dump_raw_rx;
        Serial.print("Raw RX dump: ");
        Serial.println(g_dump_raw_rx ? "ON" : "OFF");
        break;
      case '?':
        print_help();
        break;
      default:
        break;
    }
  }
}

/* ---------------- Arduino entry points ---------------- */

void setup() {
  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && (millis() - t0 < 2000)) {
    delay(10);
  }

  Serial1.setTX(PIN_UART_TX);
  Serial1.setRX(PIN_UART_RX);
  Serial1.setFIFOSize(256);
  Serial1.begin(UART_BAUD);

  print_help();
  g_last_ping_ms = millis();
}

void loop() {
  poll_uart_rx();
  poll_console();

  if (g_ping_pending && (millis() - g_ping_sent_ms > 1000)) {
    g_ping_pending = false;
    Serial.println("[PING] Timeout (no reply within 1000 ms)");
  }

  if (g_auto_ping && (millis() - g_last_ping_ms >= AUTO_PING_MS)) {
    g_last_ping_ms = millis();
    send_ping();
  }
}
