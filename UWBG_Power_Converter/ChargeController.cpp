// ---------------------------------------------------------------------------
// CHARGE CONTROLLER MODULE (implementation)
//
// WHAT: Implements the CC/CV step-control algorithm described in
//       ChargeController.h.
//
// HOW:  Each call to chargeController_update() takes ONE battery reading
//       and moves the commanded duty cycle by one small step
//       (CHARGE_DUTY_STEP_PERCENT) in whichever direction moves us toward
//       the targets:
//         - If battery voltage has reached the 14.4V CV cap: step duty
//           cycle DOWN, regardless of current. Voltage is the constraint
//           now (CV phase) -- letting duty cycle keep rising would push
//           voltage past the cap.
//         - Else if battery current is still below the 1.0A CC target:
//           step duty cycle UP. We're in CC phase, still trying to reach
//           full charge current, and voltage has headroom below 14.4V.
//         - Else (current at/above target, voltage still below cap): step
//           duty cycle DOWN slightly to hold current near the 1.0A target
//           instead of overshooting it.
//       The result is clamped to [0, CHARGE_MAX_DUTY_PERCENT] before being
//       sent to boost_setDutyCycle() (which applies its own [0,100] clamp
//       as a second safety net).
//
// WHY:  This is a simple incremental ("integral-only") controller rather
//       than a full PID -- it has no proportional or derivative term, so it
//       responds slowly and smoothly rather than reacting hard to sudden
//       sensor changes. That's a deliberate simplification for a first
//       working version: it's easy to reason about and tune (one step-size
//       constant), and slow, cautious response is safer to test with real
//       hardware than a more aggressive controller we haven't validated
//       yet. It can be replaced with a proper PID controller later without
//       changing anything outside this file.
// ---------------------------------------------------------------------------

#include <Arduino.h>
#include <stdio.h>   // snprintf() -- for formatting faultReason with the actual reading that tripped it
#include "ChargeController.h"
#include "BoostConverter.h"
#include "Relays.h"
#include "Sensors.h"
#include "TemperatureSensors.h"
#include "Config.h"

static float dutyPercent = 0.0;          // Commanded duty cycle, remembered between update() calls
static bool  faulted = false;            // Once true, stays true until chargeController_init() runs again (e.g. reset)
static unsigned long timeAtMaxDuty = 0;  // millis() timestamp when we FIRST got pinned at the ceiling below target; 0 = not currently pinned
// UPDATED 2026-11-25, per the user's request that the website show "what
// caused it to fail" so engineers don't have to go hunting -- this used
// to point at a fixed string literal per fault (e.g. "Overtemperature
// (boost GaN switch)"), which named the CATEGORY but never the actual
// reading or the limit it crossed. Now a fixed buffer formatted with
// snprintf() at the moment of the fault, so the reason itself carries
// the same numbers the Serial fault print always has -- the display and
// website were just never given them.
static char faultReason[96] = "";   // Human-readable reason for the latched fault, now WITH the number that tripped it
static bool  remoteStopped = false;      // True while an operator has deliberately paused charging remotely -- see BLOCK 32 in the header

void chargeController_init() {
  dutyPercent  = 0.0;   // Start at 0% -- switch off, same safe default as boost_init()
  faulted      = false; // Clear any previous fault -- this only runs at power-up/reset, so this IS the reset
  faultReason[0] = '\0';    // No fault reason to show until something actually trips
  timeAtMaxDuty = 0;    // Not pinned at the ceiling yet
  remoteStopped = false; // Start running, not paused -- same "safe, known starting state" reasoning as everything else here

  boost_setDutyCycle(dutyPercent);   // Push that starting value out to the hardware immediately
}

// ---------------------------------------------------------------------------
// BLOCK 10: fault detection inside chargeController_update()
//
// WHAT: Two checks added ahead of the normal CC/CV stepping logic:
//         1. Is the battery sensor even responding on I2C right now? If
//            not, we have no real feedback at all -- fault immediately.
//         2. Has duty cycle been sitting at CHARGE_MAX_DUTY_PERCENT for
//            longer than CHARGE_FAULT_TIMEOUT_MS while current still
//            hasn't reached the CC target? That pattern -- pinned at max,
//            current never rising -- is what an open circuit or
//            disconnected battery looks like from the control loop's
//            point of view, since normal charging current rises well
//            before duty cycle maxes out.
//
// HOW:  Once faulted is true, every subsequent call just forces 0% duty and
//       returns immediately -- it does NOT retry or self-clear. The only
//       way out is chargeController_init() running again, which happens on
//       power-up or a manual reset. timeAtMaxDuty works like a mini version
//       of the millis()-based timers in the main .ino: it records WHEN we
//       first got stuck, then a later call checks how long that's been true.
//
// WHY:  A control loop that can't tell "no feedback" apart from "everything
//       reads zero" will happily keep raising duty cycle into an unloaded
//       boost converter, which is exactly the overvoltage hazard flagged
//       back when this control loop was first written. Latching (not
//       auto-retrying) means a real fault can't repeatedly re-trigger the
//       same hazard while nobody's watching.
// ---------------------------------------------------------------------------

void chargeController_update() {
  if (faulted) {
    boost_setDutyCycle(0.0);   // Already faulted -- keep the output off, do nothing else
    relays_setState(RELAY_BOOST_OUTPUT, false);   // Physically disconnect too -- 0% duty alone doesn't hold input/output apart, see Config.h BLOCK 25
    return;
  }

  if (remoteStopped) {
    boost_setDutyCycle(0.0);   // Deliberately paused, not faulted -- no fault flag, no fault reason, fully resumable
    relays_setState(RELAY_BOOST_OUTPUT, false);   // Same disconnect as the fault path -- "paused" still means input/output would equalize without it
    return;
  }

  if (!sensors_isBatterySensorConnected()) {
    faulted = true;
    snprintf(faultReason, sizeof(faultReason), "Battery sensor not responding");   // Shown on the display's Status tab
    dutyPercent = 0.0;
    boost_setDutyCycle(0.0);
    Serial.println(F("FAULT: battery sensor not responding -- output disabled."));
    return;
  }

  PowerReading battery = sensors_readBattery();   // One fresh snapshot of battery voltage/current

  if (battery.busVoltage_V >= CHARGE_TARGET_VOLTAGE_V) {
    // CV phase: at/above the voltage cap -- back off to avoid overvoltage
    dutyPercent -= CHARGE_DUTY_STEP_PERCENT;
  } else if (battery.current_A < CHARGE_TARGET_CURRENT_A) {
    // CC phase: below target current, and voltage still has headroom -- push harder
    dutyPercent += CHARGE_DUTY_STEP_PERCENT;
  } else {
    // At/above target current already, but voltage still under the cap -- ease back slightly
    dutyPercent -= CHARGE_DUTY_STEP_PERCENT;
  }

  if (dutyPercent < 0.0)                   dutyPercent = 0.0;                   // Clamp: never negative
  if (dutyPercent > CHARGE_MAX_DUTY_PERCENT) dutyPercent = CHARGE_MAX_DUTY_PERCENT; // Clamp: stay under our safety ceiling

  bool pinnedBelowTarget = (dutyPercent >= CHARGE_MAX_DUTY_PERCENT) && (battery.current_A < CHARGE_TARGET_CURRENT_A);

  if (pinnedBelowTarget) {
    if (timeAtMaxDuty == 0) {
      timeAtMaxDuty = millis();   // First time we've seen this -- start the clock
    } else if (millis() - timeAtMaxDuty >= CHARGE_FAULT_TIMEOUT_MS) {
      faulted = true;
      snprintf(faultReason, sizeof(faultReason),
               "Possible open circuit: duty pinned at %.0f%% for %lums without reaching %.2fA target",
               dutyPercent, millis() - timeAtMaxDuty, CHARGE_TARGET_CURRENT_A);   // Shown on the display's Status tab
      dutyPercent = 0.0;
      boost_setDutyCycle(0.0);
      relays_setState(RELAY_BOOST_OUTPUT, false);   // Disconnect -- same reasoning as the other fault paths above
      Serial.println(F("FAULT: duty cycle pinned at ceiling without reaching CC target -- possible open circuit. Output disabled."));
      return;
    }
  } else {
    timeAtMaxDuty = 0;   // Not pinned right now -- reset the clock so a later brief pin starts fresh
  }

  boost_setDutyCycle(dutyPercent);   // Apply the updated duty cycle to the gate drive
  relays_setState(RELAY_BOOST_OUTPUT, true);   // Charging is actively running -- safe to stay connected
}

float chargeController_getDutyCycle() {
  return dutyPercent;   // Report the current commanded value, for debug printing
}

bool chargeController_isFaulted() {
  return faulted;   // Report whether the controller has latched into its fault state
}

const char* chargeController_getFaultReason() {
  return faultReason;   // Empty string ("") if no fault, a short reason string once faulted
}

// ---------------------------------------------------------------------------
// BLOCK 16: chargeController_checkHardLimits()
//
// WHAT: Independent absolute-limit check -- runs regardless of
//       MANUAL_PWM_TEST_MODE, and regardless of what chargeController_update()
//       or testMode_update() just did this loop() pass.
//
// HOW:  If already faulted, there's nothing new to check -- skip out
//       immediately rather than re-reading the sensor and re-printing a
//       message every single loop() pass. Otherwise, read the battery
//       sensor directly and compare against the hard limits from Config.h;
//       if either is exceeded, latch the SAME faulted flag
//       chargeController_update() uses, so chargeController_isFaulted()
//       reports true and the existing Serial fault display (in the main
//       .ino) picks it up automatically -- no separate fault-reporting path
//       needed.
//
// WHY:  See ChargeController.h -- this exists specifically because manual
//       test mode has no other protection. Checking the sensor here even
//       skips sensors_isBatterySensorConnected() -- if the sensor isn't
//       responding, sensors_readBattery() will return near-zero values that
//       won't exceed these upper limits anyway, so no special case is
//       needed here (the sensor-missing case is already handled by
//       chargeController_update()'s own check, in automatic mode).
// ---------------------------------------------------------------------------

void chargeController_checkHardLimits() {
  if (faulted) {
    return;   // Already faulted -- nothing new to do, avoid spamming Serial every loop() pass
  }

  PowerReading battery = sensors_readBattery();   // Read directly -- independent of chargeController_update()'s own reading

  if (battery.busVoltage_V > HARD_LIMIT_MAX_VOLTAGE_V || battery.current_A > HARD_LIMIT_MAX_CURRENT_A) {
    faulted = true;
    // Names whichever one actually tripped, with both readings for
    // context -- a voltage-only message when current also happened to
    // be elevated would send an engineer looking in the wrong place.
    if (battery.busVoltage_V > HARD_LIMIT_MAX_VOLTAGE_V) {
      snprintf(faultReason, sizeof(faultReason),
               "Hard limit: battery voltage %.1fV exceeds %.1fV max (I=%.2fA)",
               battery.busVoltage_V, HARD_LIMIT_MAX_VOLTAGE_V, battery.current_A);
    } else {
      snprintf(faultReason, sizeof(faultReason),
               "Hard limit: battery current %.2fA exceeds %.2fA max (V=%.1fV)",
               battery.current_A, HARD_LIMIT_MAX_CURRENT_A, battery.busVoltage_V);
    }
    dutyPercent = 0.0;
    boost_setDutyCycle(0.0);   // Immediately override whatever duty cycle either mode just commanded
    relays_setState(RELAY_BOOST_OUTPUT, false);   // Disconnect -- same reasoning as the other fault paths above

    Serial.print(F("FAULT: hard safety limit exceeded (V="));
    Serial.print(battery.busVoltage_V);
    Serial.print(F("V, I="));
    Serial.print(battery.current_A);
    Serial.println(F("A) -- output disabled."));
    return;
  }

  // --- Thermal protection (Block 22-24): boost GaN switch overtemperature ---
  //
  // WHAT: Checks the latest cached temperature reading (never blocks -- see
  //       TemperatureSensors.h) against the limits in Config.h.
  //
  // WHY NO FAULT WHEN "invalid": unlike the battery sensor, these probes are
  //       a SECONDARY protective layer, not something the control algorithm
  //       depends on to function. At power-up, before the first ~800ms
  //       conversion cycle completes, latestReading.valid is false -- and
  //       that's also what you'd see if the probes simply aren't wired up
  //       yet (e.g. during a bench PWM-only test with no temperature
  //       hardware connected at all). Treating "no temperature data yet"
  //       as an immediate fault would make bench testing without the probes
  //       impossible, for a layer of protection that's additive on top of
  //       the voltage/current limits above, not a replacement for them.
  //       The trade-off: if the probes are never wired up, there's silently
  //       no thermal protection -- this is a deliberate choice, not an
  //       oversight, and worth knowing about.
  TemperatureReading temps = temperatureSensors_getLatest();

  if (temps.valid && temps.boostGanSwitchTemp_C > HARD_LIMIT_MAX_GAN_TEMP_C) {
    faulted = true;
    snprintf(faultReason, sizeof(faultReason),
             "Overtemperature: boost GaN switch %.1fC exceeds %.1fC max",
             temps.boostGanSwitchTemp_C, HARD_LIMIT_MAX_GAN_TEMP_C);   // Shown on the display's Status tab
    dutyPercent = 0.0;
    boost_setDutyCycle(0.0);
    relays_setState(RELAY_BOOST_OUTPUT, false);   // Disconnect -- same reasoning as the other fault paths above

    Serial.print(F("FAULT: boost GaN switch overtemperature (T="));
    Serial.print(temps.boostGanSwitchTemp_C);
    Serial.println(F("C) -- output disabled."));
  }
}

// ---------------------------------------------------------------------------
// BLOCK 32 (implementation): remote stop/resume -- see the header for why
// this is a separate flag from the fault latch above.
// ---------------------------------------------------------------------------

void chargeController_remoteStop() {
  remoteStopped = true;
  dutyPercent = 0.0;          // Zero the tracked value too, not just the hardware -- same reasoning as the fault paths above, so a later print or a resume doesn't start from a stale pre-stop duty
  boost_setDutyCycle(0.0);    // Apply immediately -- don't wait for the next chargeController_update() tick
  relays_setState(RELAY_BOOST_OUTPUT, false);   // Disconnect immediately too -- same reasoning as the fault paths, don't wait for the next update() tick either
  Serial.println(F("Charging remotely STOPPED -- duty forced to 0%. Call chargeController_remoteResume() (or the dashboard's Resume button) to continue."));
}

void chargeController_remoteResume() {
  remoteStopped = false;   // The next chargeController_update() call simply proceeds normally from dutyPercent == 0.0, as if nothing had happened
  Serial.println(F("Charging remotely RESUMED."));
}

bool chargeController_isRemoteStopped() {
  return remoteStopped;
}

// ---------------------------------------------------------------------------
// BLOCK 35 (implementation): remote fault clear -- see the header for the
// full reasoning, including why this is a genuine weakening of the
// original physical-reset-only guarantee, not just a new feature.
// ---------------------------------------------------------------------------
void chargeController_clearFault() {
  faulted       = false;
  faultReason[0] = '\0';
  timeAtMaxDuty = 0;
  dutyPercent   = 0.0;
  boost_setDutyCycle(0.0);
  remoteStopped = true;   // Force stopped, even if it already was -- clearing a fault must never itself resume charging
  relays_setState(RELAY_BOOST_OUTPUT, false);   // Stays open until an explicit Resume -- same as remoteStop()'s own disconnect
  Serial.println(F("Fault CLEARED remotely. Charging is still STOPPED -- call chargeController_remoteResume() (or the dashboard's Resume button) to actually resume."));
}
