#include "hardware_profile.h"

#include <Arduino.h>
#include <driver/gpio.h>
#include <esp_rom_gpio.h>

namespace hw {
namespace {

// All eight outputs, GPIO17 (unused MOSFET gate) included.
const uint8_t kAllOutputs[] = {kOutputPins[0], kOutputPins[1], kOutputPins[2], kOutputPins[3],
                               kOutputPins[4], kOutputPins[5], kOutputPins[6], kOutputPins[7]};

inline uint32_t levelFor(bool on) { return (on == kOutputActiveHigh) ? 1u : 0u; }

}  // namespace

void forceAllOutputsOff() {
  for (uint8_t pin : kAllOutputs) {
    const gpio_num_t g = (gpio_num_t)pin;
    // Select the GPIO function (GPIO15 defaults to MTDO), latch the inactive
    // level into the output register, then enable the driver. No pull-up is
    // enabled here (gpio_reset_pin() would enable one).
    esp_rom_gpio_pad_select_gpio(pin);
    gpio_set_level(g, levelFor(false));
    gpio_set_direction(g, GPIO_MODE_OUTPUT);
    gpio_set_level(g, levelFor(false));
  }
}

void configureOutputs() {
  for (uint8_t pin : kAllOutputs) {
    digitalWrite(pin, levelFor(false) ? HIGH : LOW);
    pinMode(pin, OUTPUT);
    digitalWrite(pin, levelFor(false) ? HIGH : LOW);
  }
}

void writeOutput(uint8_t pin, bool on) {
#ifdef HYDRO_SIMULATION
  // Simulation: outputs stay at their inactive level whatever is requested.
  on = false;
#endif
  gpio_set_level((gpio_num_t)pin, levelFor(on));
}

// Runs during C++ static initialization, before setup() and before any
// service exists: the earliest point this application can command outputs.
// The ROM bootloader and second-stage bootloader run earlier; during that
// window the pins are in their reset state (docs/hardware_baseline.md).
struct EarlyOutputsOff {
  EarlyOutputsOff() { forceAllOutputsOff(); }
};
EarlyOutputsOff g_early_outputs_off __attribute__((init_priority(101)));

}  // namespace hw
