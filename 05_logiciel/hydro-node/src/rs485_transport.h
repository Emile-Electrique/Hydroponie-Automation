// rs485_transport.h -- the UART that reaches the PHEC instrument through an
// EXTERNAL UART-to-RS-485 transceiver with 3.3 V logic. GPIO18/GPIO23 are
// ESP32 UART pins, not differential A/B drivers: the transceiver turns them
// into the bus, and firmware cannot replace it.
//
// Ownership: ONLY the PHEC bus worker (phec_service) calls these functions.
// UART2 is used (UART0 stays the USB console); it is remapped to the
// configured pins, never left on its usual GPIO16/17, and GPIO16/17 are not
// touched (pump P4 and the spare MOSFET output).
//
// Direction:
//   auto-direction module  TX/RX only; the module switches by itself.
//   manual DE/RE           one verified output drives DE and active-low /RE.
//                          It is asserted for the transmission only and
//                          released once uart_wait_tx_done() reports the
//                          transmitter idle, i.e. after the final stop bit has
//                          left -- not when bytes merely entered a buffer.
// Hardware RTS/CTS flow control is disabled.
//
// Framing: the instrument's documented default is 8N1. Before every request
// the line must have been silent for one RTU inter-frame interval (3.5
// characters, 1.75 ms above 19200 baud); bytes found waiting are discarded
// and counted, never read as a reply. A reply is accumulated across UART
// chunks until hc::rtuResponseLength() is met or the deadline -- measured from
// the end of the transmission -- passes.

#pragma once

#include <Arduino.h>

#include "hc_phec.h"

namespace rs485 {

struct Settings {
  uint8_t tx_pin;
  uint8_t rx_pin;
  uint8_t de_pin;          // hc::kSensorNoPin for an auto-direction module
  bool de_active_high;
  uint32_t baud;
  uint8_t parity;          // hc::SerialParity
};

struct Counters {
  uint32_t parity_errors;
  uint32_t framing_errors;
  uint32_t overflows;       // FIFO overflow or driver buffer full
  uint32_t frames_sent;
  uint32_t bytes_received;
  uint32_t bytes_discarded; // unsolicited or late bytes drained before a request
};

// Transport-level outcome of one exchange. Frame validation is the caller's
// (hc::rtuValidate), so the same checks run on the host and on the node.
struct Exchange {
  uint8_t rx[hc::kRtuMaxFrame + 8];
  size_t rx_len;
  uint8_t status;           // hc::kRtuPending (candidate complete), kRtuTimeout,
                            // kRtuTruncated, kRtuUartError, kRtuBusError
  uint32_t latency_us;      // end of transmission -> first reply byte
  uint64_t tx_done_us;
};

bool open(const Settings &s);
void close();
bool isOpen();
const Settings &settings();

void transact(const hc::RtuRequest &req, uint32_t timeout_ms, Exchange *out);
// Discards bytes until the line has been silent for one inter-frame interval,
// within max_ms. Returns the number of bytes discarded.
uint32_t drain(uint32_t max_ms);
// Passive capture (the maintenance-only reporting test): bytes received in
// window_ms with no request outstanding. Returns the count copied.
size_t listen(uint8_t *buf, size_t cap, uint32_t window_ms);
Counters counters();

}  // namespace rs485
