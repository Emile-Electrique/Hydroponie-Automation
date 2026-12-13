#include "rs485_transport.h"

#include <driver/gpio.h>
#include <driver/uart.h>
#include <esp_timer.h>

#include <cstring>

namespace rs485 {
namespace {

const uart_port_t kPort = UART_NUM_2;
const int kRxBuffer = 512;   // the driver needs more than the 128-byte FIFO
const int kEventQueue = 16;

QueueHandle_t g_events = NULL;
bool g_open = false;
Settings g_s = {hc::kSensorDefaultTxPin, hc::kSensorDefaultRxPin, hc::kSensorNoPin, true, 9600, hc::kParityNone};
Counters g_c;
uint64_t g_last_activity_us = 0;  // end of our last transmission or last byte received

inline uint64_t nowUs() { return (uint64_t)esp_timer_get_time(); }

void setTransmit(bool tx) {
  if (g_s.de_pin == hc::kSensorNoPin) return;
  const bool level = tx ? g_s.de_active_high : !g_s.de_active_high;
  gpio_set_level((gpio_num_t)g_s.de_pin, level ? 1 : 0);
}

// UART error events since the last call; true when any byte was compromised.
bool takeErrors() {
  bool err = false;
  uart_event_t ev;
  while (g_events != NULL && xQueueReceive(g_events, &ev, 0) == pdTRUE) {
    switch (ev.type) {
    case UART_PARITY_ERR:
      ++g_c.parity_errors;
      err = true;
      break;
    case UART_FRAME_ERR:
      ++g_c.framing_errors;
      err = true;
      break;
    case UART_FIFO_OVF:
    case UART_BUFFER_FULL:
      ++g_c.overflows;
      err = true;
      uart_flush_input(kPort);
      break;
    default:
      break;
    }
  }
  return err;
}

size_t readAvailable(uint8_t *dst, size_t cap) {
  size_t avail = 0;
  if (uart_get_buffered_data_len(kPort, &avail) != ESP_OK || avail == 0 || cap == 0) return 0;
  if (avail > cap) avail = cap;
  const int r = uart_read_bytes(kPort, dst, avail, 0);
  if (r <= 0) return 0;
  g_c.bytes_received += (uint32_t)r;
  g_last_activity_us = nowUs();
  return (size_t)r;
}

}  // namespace

bool open(const Settings &s) {
  close();
  g_s = s;
  uart_config_t cfg;
  memset(&cfg, 0, sizeof(cfg));
  cfg.baud_rate = (int)s.baud;
  cfg.data_bits = UART_DATA_8_BITS;
  cfg.parity = s.parity == hc::kParityOdd    ? UART_PARITY_ODD
               : s.parity == hc::kParityEven ? UART_PARITY_EVEN
                                             : UART_PARITY_DISABLE;
  cfg.stop_bits = UART_STOP_BITS_1;
  cfg.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
  cfg.rx_flow_ctrl_thresh = 0;
  cfg.source_clk = UART_SCLK_APB;
  if (s.de_pin != hc::kSensorNoPin) {
    // Receive level first, then the driver: the bus is never driven by
    // accident while the pin changes function.
    gpio_reset_pin((gpio_num_t)s.de_pin);
    gpio_set_level((gpio_num_t)s.de_pin, s.de_active_high ? 0 : 1);
    gpio_set_direction((gpio_num_t)s.de_pin, GPIO_MODE_OUTPUT);
    gpio_set_level((gpio_num_t)s.de_pin, s.de_active_high ? 0 : 1);
  }
  if (uart_driver_install(kPort, kRxBuffer, 0, kEventQueue, &g_events, 0) != ESP_OK) {
    g_events = NULL;
    return false;
  }
  if (uart_param_config(kPort, &cfg) != ESP_OK ||
      uart_set_pin(kPort, s.tx_pin, s.rx_pin, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK ||
      uart_set_mode(kPort, UART_MODE_UART) != ESP_OK) {
    uart_driver_delete(kPort);
    g_events = NULL;
    return false;
  }
  // TX feeds one logic input on the converter a few centimetres away: the
  // ~10 mA drive is ample at these baud rates, and it bounds the current if
  // the module's TXD/RXD terminals turn out to be the other way round (two
  // outputs facing each other) until a valid reply has verified the wiring.
  gpio_set_drive_capability((gpio_num_t)s.tx_pin, GPIO_DRIVE_CAP_1);
  // Received bytes are handed over after 4 idle character times: sooner than
  // the driver default, and still longer than the 3.5-character RTU silence.
  uart_set_rx_timeout(kPort, 4);
  // A disconnected receiver idles at mark instead of floating into noise.
  gpio_pullup_en((gpio_num_t)s.rx_pin);
  uart_flush_input(kPort);
  g_last_activity_us = nowUs();
  g_open = true;
  return true;
}

void close() {
  if (!g_open) return;
  setTransmit(false);
  uart_driver_delete(kPort);
  g_events = NULL;
  g_open = false;
}

bool isOpen() { return g_open; }
const Settings &settings() { return g_s; }

void transact(const hc::RtuRequest &req, uint32_t timeout_ms, Exchange *out) {
  memset(out, 0, sizeof(*out));
  out->status = hc::kRtuBusError;
  if (!g_open) return;
  const uint32_t gap_us = hc::rtuInterFrameUs(g_s.baud, g_s.parity);
  // Bus silence before the request. Whatever is waiting -- a late reply, an
  // unsolicited report, noise -- is discarded and counted, never parsed.
  drain(100);
  while (nowUs() - g_last_activity_us < gap_us) {
    const uint32_t left = gap_us - (uint32_t)(nowUs() - g_last_activity_us);
    if (left > 1500) {
      vTaskDelay(1);
    } else {
      delayMicroseconds(left);
    }
  }
  takeErrors();
  uart_flush_input(kPort);

  setTransmit(true);
  const int wrote = uart_write_bytes(kPort, (const char *)req.frame, hc::kRtuRequestBytes);
  // Released after the final stop bit: the transmitter is idle, not merely
  // emptied into a FIFO.
  const esp_err_t done = uart_wait_tx_done(kPort, pdMS_TO_TICKS(100));
  setTransmit(false);
  const uint64_t tx_done = nowUs();
  out->tx_done_us = tx_done;
  g_last_activity_us = tx_done;
  if (wrote != hc::kRtuRequestBytes || done != ESP_OK) return;
  ++g_c.frames_sent;
  // A transceiver that echoes our own frame back never produces a "reply".
  uart_flush_input(kPort);
  takeErrors();

  const uint64_t deadline = tx_done + (uint64_t)timeout_ms * 1000ull;
  const uint32_t char_us = hc::rtuCharUs(g_s.baud, g_s.parity);
  bool uart_error = false;
  size_t n = 0;
  for (;;) {
    if (takeErrors()) uart_error = true;
    const size_t got = readAvailable(out->rx + n, sizeof(out->rx) - n);
    if (got > 0) {
      if (n == 0) out->latency_us = (uint32_t)(nowUs() - tx_done);
      n += got;
    }
    const size_t need = hc::rtuResponseLength(req, out->rx, n);
    if (need != 0 && n >= need) {
      // Complete: give trailing bytes a moment to show themselves, so a frame
      // followed by more data is refused instead of half-read.
      const uint64_t settle_until = nowUs() + gap_us + 6ull * char_us;
      while (nowUs() < settle_until && n < sizeof(out->rx)) {
        vTaskDelay(1);
        if (takeErrors()) uart_error = true;
        n += readAvailable(out->rx + n, sizeof(out->rx) - n);
      }
      break;
    }
    if (n >= sizeof(out->rx) || nowUs() >= deadline) break;
    vTaskDelay(1);
  }
  out->rx_len = n;
  if (uart_error) {
    out->status = hc::kRtuUartError;
  } else if (n == 0) {
    out->status = hc::kRtuTimeout;
  } else {
    const size_t need = hc::rtuResponseLength(req, out->rx, n);
    out->status = (need != 0 && n >= need) ? (uint8_t)hc::kRtuPending : (uint8_t)hc::kRtuTruncated;
  }
}

uint32_t drain(uint32_t max_ms) {
  if (!g_open) return 0;
  const uint32_t gap_us = hc::rtuInterFrameUs(g_s.baud, g_s.parity);
  const uint64_t until = nowUs() + (uint64_t)max_ms * 1000ull;
  uint32_t discarded = 0;
  uint8_t junk[32];
  for (;;) {
    takeErrors();
    const size_t got = readAvailable(junk, sizeof(junk));
    discarded += (uint32_t)got;
    g_c.bytes_discarded += (uint32_t)got;
    const uint64_t now = nowUs();
    if (got == 0 && now - g_last_activity_us >= gap_us) break;
    if (now >= until) break;
    vTaskDelay(1);
  }
  return discarded;
}

size_t listen(uint8_t *buf, size_t cap, uint32_t window_ms) {
  if (!g_open) return 0;
  const uint64_t until = nowUs() + (uint64_t)window_ms * 1000ull;
  size_t n = 0;
  while (nowUs() < until && n < cap) {
    takeErrors();
    n += readAvailable(buf + n, cap - n);
    vTaskDelay(2);
  }
  return n;
}

Counters counters() { return g_c; }

}  // namespace rs485
