// ---------------------------------------------------------------------------
// BUCK CONTROLLER MODULE (implementation)
//
// WHAT: Implements the pure-CV control algorithm described in
//       BuckController.h. UPDATED 2026-11-23: no longer has a soft
//       current ceiling -- see below.
//
// HOW:  Each call to buckController_update() takes one load-sensor
//       reading and regulates toward BUCK_TARGET_VOLTAGE_V, using the
//       same coarse-step/fine-step/deadband scheme bench-validated on
//       Buck_Converter_Test.ino -- a bigger step while far from target, a
//       smaller step once close, and a deadband right at target where
//       duty is left alone completely so it actually settles instead of
//       perpetually correcting by at least one step forever.
//
//       REMOVED: this used to back off duty firmly whenever load current
//       reached BUCK_CC_CEILING_A, regardless of how far below target
//       voltage still was. That ceiling was sized from rough per-device
//       estimates and ended up binding before load voltage ever reached
//       5.0V. Removed at the user's explicit request once the real loads
//       were confirmed rated for 5V and the higher current that implies
//       -- buckController_checkHardLimits() below is now the only thing
//       that will ever stop this loop from reaching 5.0V, and it faults
//       (full shutdown) rather than gracefully capping.
//
// WHY:  This mirrors ChargeController.cpp's fault-latch philosophy
//       exactly (missing sensor = immediate fault, hard limits checked
//       independently, latched not auto-retrying), but the day-to-day
//       regulation logic is genuinely different from boost's CC-then-CV
//       profile -- see Config.h BLOCK 30 for why: the load bus's current
//       draw is just whatever's plugged in, not something to chase up to
//       a target the way battery charge current is.
// ---------------------------------------------------------------------------

#include <Arduino.h>
#include <stdio.h>   // snprintf() -- for formatting faultReason with the actual reading that tripped it
#include "BuckController.h"
#include "BuckConverter.h"
#include "Sensors.h"
#include "TemperatureSensors.h"
#include "Config.h"

static float dutyPercent = 0.0;      // Commanded duty cycle, remembered between update() calls
static bool  faulted = false;        // Once true, stays true until buckController_init() runs again (e.g. reset)
// UPDATED 2026-11-25 -- see ChargeController.cpp's identical change for
// the full reasoning: a fixed buffer formatted with the actual reading
// and limit at fault time, instead of a fixed category string, so the
// website/display show what to go check, not just that something tripped.
static char faultReason[96] = ""; // Human-readable reason for the latched fault, now WITH the number that tripped it
static unsigned long lastStepTime = 0;   // millis() timestamp of the last actual duty-cycle step -- see BUCK_STEP_INTERVAL_MS in Config.h

void buckController_init() {
  dutyPercent = 0.0;   // Start at 0% -- switch off, same safe default as buck_init()
  faulted     = false; // Clear any previous fault -- this only runs at power-up/reset, so this IS the reset
  faultReason[0] = '\0';    // No fault reason to show until something actually trips
  lastStepTime = millis();   // Reset the pacing clock too, so the ramp always starts fresh from init(), not mid-interval from a previous run

  buck_setDutyCycle(dutyPercent);   // Push that starting value out to the hardware immediately
}

// Picks coarse vs. fine step size, same rule as the bench-validated test
// sketch: fine once the error is inside its "close" threshold, coarse
// otherwise.
static float pickStep(float absError) {
  return (absError < BUCK_FINE_THRESHOLD_V) ? BUCK_STEP_FINE_PERCENT : BUCK_STEP_COARSE_PERCENT;
}

void buckController_update() {
  if (faulted) {
    buck_setDutyCycle(0.0);   // Already faulted -- keep the output off, do nothing else
    return;
  }

  if (!sensors_isLoadSensorConnected()) {
    faulted = true;
    snprintf(faultReason, sizeof(faultReason), "Load sensor not responding");   // Shown on the display's Status tab
    dutyPercent = 0.0;
    buck_setDutyCycle(0.0);
    Serial.println(F("FAULT: load sensor not responding -- buck output disabled."));
    return;
  }

  // Pace actual duty-cycle steps to BUCK_STEP_INTERVAL_MS apart -- see
  // Config.h for why. buck_setDutyCycle() still runs every call so the
  // hardware always has the latest commanded value re-applied, even on
  // calls where no new step happens.
  if (millis() - lastStepTime < BUCK_STEP_INTERVAL_MS) {
    buck_setDutyCycle(dutyPercent);
    return;
  }
  lastStepTime = millis();

  PowerReading load = sensors_readLoad();

  float error = load.busVoltage_V - BUCK_TARGET_VOLTAGE_V;
  if (fabs(error) > BUCK_DEADBAND_V) {
    float step = pickStep(fabs(error));
    if (error < 0.0) {
      dutyPercent += step;   // load voltage below target -- push harder
    } else {
      dutyPercent -= step;   // load voltage above target -- ease back
    }
  }
  // else: within the deadband -- dutyPercent is left exactly as it
  // was, the same "hold steady instead of perpetually correcting"
  // behavior confirmed on the bench.

  if (dutyPercent < 0.0)                 dutyPercent = 0.0;                 // Clamp: never negative
  if (dutyPercent > BUCK_MAX_DUTY_PERCENT) dutyPercent = BUCK_MAX_DUTY_PERCENT; // Clamp: stay under our safety ceiling

  buck_setDutyCycle(dutyPercent);
}

float buckController_getDutyCycle() {
  return dutyPercent;
}

void buckController_resetDuty() {
  dutyPercent = 0.0;          // Does NOT touch faulted/faultReason -- see BuckController.h
  buck_setDutyCycle(0.0);     // Apply immediately, don't wait for the next step interval
}

bool buckController_isFaulted() {
  return faulted;
}

const char* buckController_getFaultReason() {
  return faultReason;
}

// See BuckController.h for the full reasoning, including why this is a
// genuine weakening of the original physical-reset-only guarantee.
void buckController_clearFault() {
  faulted     = false;
  faultReason[0] = '\0';
  dutyPercent = 0.0;
  buck_setDutyCycle(0.0);
}

// ---------------------------------------------------------------------------
// buckController_checkHardLimits() -- see the header for why this is
// independent of buckController_update() and must be called
// unconditionally every loop() pass.
// ---------------------------------------------------------------------------

void buckController_checkHardLimits() {
  if (faulted) {
    return;   // Already faulted -- nothing new to do, avoid spamming Serial every loop() pass
  }

  PowerReading load = sensors_readLoad();   // Read directly -- independent of buckController_update()'s own reading

  // UPDATED 2026-11-24: current is NO LONGER checked here, at the
  // user's explicit request, now that more loads have been added and
  // their combined draw is expected to exceed what BUCK_HARD_LIMIT_MAX_
  // CURRENT_A was previously set to -- there is now no current-based
  // fault on the buck stage at all, soft or hard. Voltage is still
  // checked: an overvoltage on the load bus is a sign of something
  // actually wrong (e.g. a load disconnected mid-operation) independent
  // of how much current is flowing, so that protection stays.
  if (load.busVoltage_V > BUCK_HARD_LIMIT_MAX_VOLTAGE_V) {
    faulted = true;
    snprintf(faultReason, sizeof(faultReason),
             "Hard limit: load voltage %.1fV exceeds %.1fV max",
             load.busVoltage_V, BUCK_HARD_LIMIT_MAX_VOLTAGE_V);
    dutyPercent = 0.0;
    buck_setDutyCycle(0.0);   // Immediately override whatever duty cycle update() just commanded

    Serial.print(F("FAULT: buck hard voltage limit exceeded (V="));
    Serial.print(load.busVoltage_V);
    Serial.println(F("V) -- buck output disabled."));
    return;
  }

  // --- Thermal protection: buck GaN switch overtemperature ---
  //
  // WHAT/WHY: same reasoning as ChargeController.cpp's thermal check --
  //       this is additive, secondary protection on top of the
  //       voltage/current limits above, not a replacement for them. No
  //       fault when temps.valid is false (e.g. before the first ~800ms
  //       conversion cycle, or the probes not wired up yet during a
  //       PWM-only bench test) -- see ChargeController.cpp's own comment
  //       for the full reasoning on why "no data yet" isn't itself a fault.
  TemperatureReading temps = temperatureSensors_getLatest();

  if (temps.valid && temps.buckGanSwitchTemp_C > HARD_LIMIT_MAX_BUCK_GAN_TEMP_C) {
    faulted = true;
    snprintf(faultReason, sizeof(faultReason),
             "Overtemperature: buck GaN switch %.1fC exceeds %.1fC max",
             temps.buckGanSwitchTemp_C, HARD_LIMIT_MAX_BUCK_GAN_TEMP_C);
    dutyPercent = 0.0;
    buck_setDutyCycle(0.0);

    Serial.print(F("FAULT: buck GaN switch overtemperature (T="));
    Serial.print(temps.buckGanSwitchTemp_C);
    Serial.println(F("C) -- buck output disabled."));
  }
}
