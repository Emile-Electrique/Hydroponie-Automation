// hardware_profile.h -- the source-confirmed wiring of the validated firmware,
// plus the operator's clarification of GPIO17.
//
// Taken from the validated src/main.cpp (preserved, credentials redacted, as
// Reference/legacy_validated_firmware/main_validated_redacted.cpp):
//
//   OUTPUT_ACTIVE_HIGH = true          HIGH turns a relay/driver ON
//   dosing pumps P1..P4                GPIO4, GPIO2, GPIO15, GPIO16
//   circulation pump                   GPIO25
//   light relays 1 / 2                 GPIO26 / GPIO27
//   MAX_TIMED_DOSE_SECONDS             300 (hc::kHardMaxPumpRunMs)
//
// Revision 7 (PHEC migration): pH, EC, temperature, TDS and salinity come
// from ONE RS-485 / Modbus RTU instrument through an external UART-to-RS-485
// converter on UART2. Installed 2026-11-17 (operator's wiring): a 3.3-5 V
// module with automatic direction control (MAX485 class), VCC from the ESP32
// 3V3, its TXD terminal on GPIO23 and its RXD terminal on GPIO18, so the ESP32
// transmits on GPIO23 and receives on GPIO18 (hc_config.h,
// kSensorDefaultTxPin/RxPin); no DE//RE output is assigned. The instrument has
// its own 12 V supply and shares the system ground. The TX/RX reading of the
// module's terminal names is confirmed by a valid Modbus reply on the real bus.
// The former analog inputs GPIO34 (pH) and GPIO32 (EC) are no longer
// configured or read: they stay in their reset (input) state, and GPIO32 is
// not offered as a direction pin because the old EC circuitry may still be
// attached to it. See docs/hardware_baseline.md for the bus wiring.
//
// GPIO26 / GPIO27 (board terminals R2 / R3) differ per machine (2026-12-16):
// on hydro-node they switch the two light relays (120 V loads through SSRs);
// on hydro-node2 nothing is wired to them, and the VL53L0X level sensor sits
// on the neighbouring terminals R4 (GPIO21, SDA), DC (GPIO22, SCL) and RST
// (GPIO19, XSHUT). The firmware is the same: each machine's saved
// configuration says whether a relay is wired to each light output
// (schedule.lightN.connected, configuration format 11). An unwired light is
// held OFF and reported as not connected. R1 (GPIO25) is the circulation pump
// SSR on both.
//
// GPIO17 (operator clarification, revision 2.1): an unused MOSFET gate output,
// same polarity as P1..P4, initialized OFF, instance spare-mosfet-0. It is not
// an EC ground/power switch and not a fifth nutrient pump.
//
// NOT present in the validated source and therefore not implemented: any
// pump-to-bottle mapping, measured pump flow rates. See
// docs/hardware_baseline.md.

#pragma once

#include <cstdint>

namespace hw {

constexpr bool kOutputActiveHigh = true;
constexpr uint8_t kPumpPins[4] = {4, 2, 15, 16};
constexpr uint8_t kCirculationPin = 25;
constexpr uint8_t kLight1Pin = 26;
constexpr uint8_t kLight2Pin = 27;
constexpr uint8_t kSparePin = 17;
// Channel order of hc::OutputChannel: pump-1..pump-4, circulation-0, light-1,
// light-2, spare-mosfet-0.
constexpr uint8_t kOutputPins[8] = {4, 2, 15, 16, 25, 26, 27, 17};
// Retired analog inputs: never configured, never read.
constexpr uint8_t kRetiredPhPin = 34;
constexpr uint8_t kRetiredEcPin = 32;

// Drives every output to its inactive level using direct ESP-IDF GPIO calls.
// Safe before Arduino initialization; also runs from a static constructor.
void forceAllOutputsOff();

// Output ownership: ONLY actuator_service calls the two functions below.
void configureOutputs();
// In the simulation build this never drives an output ON.
void writeOutput(uint8_t pin, bool on);

// The RS-485 UART and its direction pin belong to rs485_transport, owned by
// the PHEC bus worker (phec_service). Nothing here touches them.

// Wi-Fi transmit power ceiling, in the driver's 0.25 dBm units (44 = 11 dBm
// requested; the driver reports 9.5 dBm). Hardware finding, 2026-11-17: with
// the RS-485 converter on the ESP32's 3V3 and the board on USB, the station at
// full power (18-20 dBm) kept its association and beacons but its data path
// died 12-118 s after every connection -- no ARP, no ping either way -- while
// at this ceiling a fresh connection passed 90 of 90 probes over three minutes,
// and raising the power again on the same connection brought the failure back.
// The likely cause is the 3.3 V rail sagging under full-power transmit bursts;
// a stiffer supply is the real fix. The console's wifi-txpower adjusts it on
// site (not saved).
constexpr int8_t kWifiMaxTxPowerQdBm = 44;

}  // namespace hw
