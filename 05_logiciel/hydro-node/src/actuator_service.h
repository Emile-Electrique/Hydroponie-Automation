// actuator_service.h -- the ONLY writer of the eight outputs: pumps P1..P4,
// circulation, lights 1/2 and the unused MOSFET output on GPIO17.
//
// Every path (automatic doses, the light schedules and their overrides, the
// operator's circulation selection, stop, TOUT ARRÊTER, OTA maintenance) goes
// through one hc::OutputArbiter held under a critical section, and the pins
// are brought to the arbiter's commanded state before the section ends.
//
// There is no global manual mode any more. Lights follow their own schedule
// and their own temporary override; circulation follows the operator's direct
// ON/OFF selection; the dosing pumps are commanded only by finite doses,
// automatic or operator-requested.
//
// A finite dose has a deadline that does not depend on the network, the
// browser or storage: a one-shot esp_timer switches the pump OFF, with a token
// so an old deadline can never touch a newer output state; service() is a
// backstop. The delay between the deadline and the OFF write is measured.
// Commanded state is not measured flow: feedback is reported as unavailable.
//
// No task of its own: the control task calls service() every loop.

#pragma once

#include <Arduino.h>

#include "hc_config.h"
#include "hc_engine.h"
#include "hc_outputs.h"

namespace actuator {

bool begin();

// Control task, every loop: deadline backstop, output schedules (1 s) and the
// snapshot (250 ms).
void service(uint64_t now_us);
void setSchedule(const hc::ScheduleConfig &s);

// Finite doses (control task). Returns hc::DoseStartResult.
uint8_t startDose(const hc::DoseCommand &cmd);
bool takeFinishedDose(hc::DoseRecord *out);

// Immediate and idempotent, callable from any task; never waits for storage.
void requestStop(uint8_t reason);  // pumps P1..P4 OFF
void allOff();                     // TOUT ARRÊTER: all eight OFF, schedules suspended

// TOUT ARRÊTER suspends the light/circulation outputs until an explicit
// operator output request; a reboot re-evaluates the schedules normally.
void setSchedulesSuspended(bool suspended);
bool schedulesSuspended();
uint32_t generation();
uint8_t owner();
uint8_t commanded();
uint64_t onSinceUs(uint8_t channel);  // 0 when the output is OFF
uint8_t busyPumps();                       // pumps commanded ON
// OTA maintenance: everything OFF, doses and manual commands refused.
void setMaintenance(bool on);
void resetDisplayCounters(int pump);
bool circulationCommanded();

}  // namespace actuator
