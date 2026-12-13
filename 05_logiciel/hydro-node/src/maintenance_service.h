// maintenance_service.h -- runs in the Arduino loop task (lowest priority):
// Wi-Fi station and maintenance access point, mDNS, authenticated OTA,
// rollback confirmation, the bounded serial console, reboots and the system
// snapshot. Nothing here is on the dosing path; control continues whatever
// the network does.

#pragma once

#include <Arduino.h>

#include <cstddef>

namespace maint {

// One visible network, as the Reseau overlay lists them.
struct WifiScanRow {
  char ssid[33];
  int8_t rssi;
  bool supported;  // this firmware can join it with an SSID and a password
  bool open;       // no password at all
};

void begin();
void loop();

void networkConfigChanged();
void otaCredentialChanged();
void requestReboot(uint32_t delay_ms);
bool enableAp();   // request; applied by the loop task
void disableAp();

// Ask for a fresh scan; it runs asynchronously in the loop task and never
// competes with a submitted connection attempt for the radio.
void requestScan();
// The cached list. Returns how many rows were written.
uint8_t scanResults(WifiScanRow *out, uint8_t cap, bool *running, uint32_t *age_ms);
// Try credentials the operator just submitted. They are staged in RAM and only
// replace the saved working network once they actually connect with an IP.
bool submitCredentials(const char *ssid, const char *password);
// CandidateState of the last submitted attempt, with the SSID it concerned.
uint8_t candidateState(char *ssid, size_t cap);
// « Réinitialiser le Wi-Fi »: the saved network and the driver's copy are
// forgotten by the loop task (as the console's wifi-forget). Nothing else.
void requestForgetNetwork();

// While the access point is up, its DNS answers every name with the node's
// address (a captive portal): a phone that joins it opens the application by
// itself. Writes the address phones are sent to ("http://192.168.4.1/") and
// returns true only while that is the case.
bool captivePortalUrl(char *out, size_t cap);

const char *resetReasonName(uint8_t reason);

}  // namespace maint
