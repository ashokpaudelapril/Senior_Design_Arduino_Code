// =====================================================================
// Buck_Converter_Giga_Test
//
// WHAT: Real-hardware test of the buck converter on the actual Giga R1
//       WiFi, in TWO modes:
//         MANUAL -- type a raw duty cycle (0-80), open-loop. Tests only
//                   the mechanism: does the PWM pin and the driver
//                   enable pin actually work.
//         AUTO   -- runs the REAL BuckController.cpp closed-loop
//                   CV-with-ceiling algorithm, unmodified. Tests the
//                   actual control logic that will ship, not a
//                   reimplementation of it. Needs the 4 load sensors
//                   responding through the mux (see Sensors.cpp) and
//                   CONNECTLOADS closed to draw real current -- without
//                   either, BuckController will immediately latch a
//                   "load sensor not responding" fault or just regulate
//                   against an unloaded (0A) bus, same as it would in
//                   the real firmware.
//
//       This sketch is NOT a reimplementation -- it's the real
//       BuckConverter.cpp/BuckController.cpp/Sensors.cpp files, copied
//       into this folder so the sketch stays self-contained like every
//       other Test_Code sketch. If you change those modules in the main
//       project, re-copy them here before testing again, or this will
//       silently test stale logic.
//
// WHAT'S ACTUALLY TOUCHED: D1 (PWM), D13 (driver enable, inside the real
//       buck_init()), D2 (1-Wire temperature probes), D20/D21 (I2C, all
//       8 sensors via the mux), D25 (battery connect relay), and
//       D12/D22/D23/D24 (the 4 load relays). No display, no WiFi, no
//       boost PWM.
//
// D25 / RELAY_BOOST_OUTPUT -- WHY THIS TEST TOUCHES IT: confirmed
//       topology -- the boost output and buck input share one node, and
//       D25 is the only thing between that node and the battery. With
//       boost doing nothing right now, the buck has ZERO input until
//       D25 is closed. CONNECTBATTERY/DISCONNECTBATTERY commands below
//       drive it directly. checkBatteryHardLimits() (see BLOCK 0a) runs
//       every loop() pass automatically and opens D25 on its own if
//       battery voltage/current or boost GaN switch temperature exceed
//       Config.h's hard limits -- the same protection ChargeController.cpp
//       normally provides, minus its CC/CV control loop (boost_init()/
//       boost PWM are NOT part of this buck-focused test, so there's no
//       duty cycle to control on that side -- only the independent
//       safety net). Starts OPEN at boot, same safe-default philosophy
//       as relays_init() in the main firmware.
//
// D12/D22/D23/D24 -- THE 4 LOAD RELAYS (see BLOCK 0b): all 4 load
//       sensors sit in parallel on the shared load bus, so this test
//       treats them as one aggregate bank via CONNECTLOADS/
//       DISCONNECTLOADS rather than switching them individually. Only 3
//       are physically wired to a relay channel right now (D24 has no
//       channel until a 2nd relay module arrives) -- see
//       00-Pin-Map-Reference.md. Starts OPEN at boot.
//
//       temperatureSensors_init()/update() ARE called here (so
//       buckController_checkHardLimits()'s real thermal check on the
//       buck GaN switch actually has live data, not just "no data yet"),
//       which means both probes on that bus get read, not just the
//       buck one -- there's no way to read one DS18B20 on a shared bus
//       without the library scanning all of them. The boost GaN reading
//       is harmless noise for this test, printed only if you want to
//       watch it. There is no inductor probe in this design.
//
// SAFETY:
//   - Duty stays at 0% until you type START, in either mode.
//   - STOP forces duty to 0% immediately and requires START again.
//   - buckController_checkHardLimits() runs every loop() pass,
//     UNCONDITIONALLY, in BOTH modes -- exactly like the real firmware
//     runs it regardless of MANUAL_PWM_TEST_MODE. This means even
//     MANUAL mode gets real hard voltage/current protection from the
//     load sensor, if it's wired. Once that latches, nothing in this
//     sketch can clear it -- reset the board.
//   - Switching between MANUAL and AUTO is only allowed while stopped,
//     and always resets the commanded duty toward 0% (never continues
//     from whatever the other mode was doing) -- the transition only
//     ever moves duty DOWN, never up, so it's safe even though it's
//     not a smooth handoff.
//
// WHAT TO VERIFY BEFORE EVEN CONNECTING THE BATTERY:
//   1. D1 carries a real ~100kHz PWM signal on a scope once you type a
//      nonzero duty cycle after START in MANUAL mode -- the PA9/AF1/
//      TIM1_CH2 mapping is still not independently confirmed against
//      the datasheet. Do this with NO battery connected first.
//   2. D13 reads HIGH as soon as the sketch boots.
//   3. Only after both of those check out, and only in MANUAL mode
//      first, type CONNECTBATTERY and confirm real output voltage/
//      current look sane at a hand-picked duty cycle before ever
//      trusting AUTO mode's closed loop on real hardware.
// =====================================================================

#include <Arduino.h>
#include "Config.h"
#include "Sensors.h"
#include "BuckConverter.h"
#include "BuckController.h"
#include "TemperatureSensors.h"

enum TestMode { MODE_MANUAL, MODE_AUTO };

static TestMode mode = MODE_MANUAL;
static bool started = false;
static float lastManualDuty = 0.0;   // BuckConverter.h has no getter -- tracked here just for the status printout

// ---------------------------------------------------------------------
// BLOCK 0: battery connect relay (D25 / RELAY_BOOST_OUTPUT, module
// channel IN4 -- confirmed with the user, see 00-Pin-Map-Reference.md)
// -- driven directly here rather than by copying in the full Relays.cpp
// module, since this test only ever needs this one relay. Mirrors
// relays_setState()'s own RELAY_ACTIVE_LOW translation exactly.
//
// D25/IN4 was bench-confirmed physically working as of 2026-11-23
// (clicked fine from a UNO and, after fixing the D25-to-IN4 wiring/
// ground path, from the Giga too -- see Relay_Giga_Test.ino).
// ---------------------------------------------------------------------
static bool batteryRelayClosed = false;   // Tracked here for the status printout -- digitalRead() would need un-inverting per RELAY_ACTIVE_LOW anyway

static void setBatteryRelay(bool closed) {
  bool pinShouldBeHigh = RELAY_ACTIVE_LOW ? !closed : closed;
  digitalWrite(RELAY_BOOST_OUTPUT_PIN, pinShouldBeHigh ? HIGH : LOW);
  batteryRelayClosed = closed;
}

// ---------------------------------------------------------------------
// BLOCK 0b: the 4 load relays -- driven together, same minimal-pin
// approach as the battery relay above (no full Relays.cpp copy). All 4
// load sensors sit in parallel on the shared load bus, so for a buck
// bench test it makes more sense to treat them as one aggregate load
// bank (all on, or all off) than to individually switch 4 small demo
// loads one at a time.
//
// Module channels (confirmed with the user, see 00-Pin-Map-Reference.md):
//   D12 (RELAY_LOAD_DATACENTER_PIN) -> IN5
//   D22 (RELAY_LOAD_EV_PIN)         -> IN6
//   D23 (RELAY_LOAD_LED_LAMP_PIN)   -> IN7
//
// D24 (RELAY_LOAD_OTHER_PIN) currently has no physical relay channel
// wired to it -- only 3 of the 4 load relays are on the one 8-channel
// module right now, see 00-Pin-Map-Reference.md. Toggling it here is
// harmless (just drives an unconnected GPIO) but won't actually close
// a 4th relay until a 2nd module is added.
// ---------------------------------------------------------------------
static bool loadRelaysClosed = false;

static void setLoadRelays(bool closed) {
  bool pinShouldBeHigh = RELAY_ACTIVE_LOW ? !closed : closed;
  uint8_t level = pinShouldBeHigh ? HIGH : LOW;
  digitalWrite(RELAY_LOAD_DATACENTER_PIN, level);
  digitalWrite(RELAY_LOAD_EV_PIN, level);
  digitalWrite(RELAY_LOAD_LED_LAMP_PIN, level);
  digitalWrite(RELAY_LOAD_OTHER_PIN, level);   // No physical channel yet -- see comment above
  loadRelaysClosed = closed;
}

// ---------------------------------------------------------------------
// BLOCK 0a: automatic battery-side hard-limit protection.
//
// WHAT: Mirrors ChargeController.cpp's chargeController_checkHardLimits()
//       -- the voltage/current limits and the boost GaN switch
//       overtemperature check -- but NOT its CC/CV duty-cycle control,
//       since boost_init()/boost PWM aren't part of this buck-focused
//       test. This is just the independent safety-net half of that
//       module, applied to the same battery connection this sketch's
//       CONNECTBATTERY command can close.
//
// WHY HERE, NOT A FULL ChargeController COPY: a fault should open D25
//       regardless of whether the full charge algorithm is running --
//       same "runs unconditionally, every pass, independent of mode"
//       reasoning Config.h BLOCK 23 already documents. Copying in all
//       of ChargeController.cpp (and boost_init()'s D11 PWM) would pull
//       the boost converter into what's supposed to be an isolated buck
//       test -- this instead takes only the protection, not the control
//       loop, for the one relay this sketch actually touches.
//
// LATCHING: once tripped, stays tripped (battFaulted) until the board
//       is reset -- CONNECTBATTERY is refused while latched, same
//       "must be deliberately reset, not auto-retried" philosophy as
//       every fault latch elsewhere in this project.
// ---------------------------------------------------------------------
static bool battFaulted = false;
static const char* battFaultReason = "";

static void checkBatteryHardLimits() {
  if (battFaulted) return;   // Already latched -- nothing new to check

  PowerReading battery = sensors_readBattery();

  if (battery.busVoltage_V > HARD_LIMIT_MAX_VOLTAGE_V || battery.current_A > HARD_LIMIT_MAX_CURRENT_A) {
    battFaulted = true;
    battFaultReason = "Battery hard voltage/current limit exceeded";
    setBatteryRelay(false);
    Serial.print(F("BATT FAULT: hard limit exceeded (V="));
    Serial.print(battery.busVoltage_V);
    Serial.print(F("V, I="));
    Serial.print(battery.current_A);
    Serial.println(F("A) -- D25 opened."));
    return;
  }

  TemperatureReading temps = temperatureSensors_getLatest();
  if (temps.valid && temps.boostGanSwitchTemp_C > HARD_LIMIT_MAX_GAN_TEMP_C) {
    battFaulted = true;
    battFaultReason = "Overtemperature (boost GaN switch)";
    setBatteryRelay(false);
    Serial.println(F("BATT FAULT: boost GaN switch overtemperature -- D25 opened."));
  }
}

// ---------------------------------------------------------------------
// BLOCK 1: START/STOP/MANUAL/AUTO command handling.
// ---------------------------------------------------------------------
static void handleSerialCommand() {
  if (Serial.available() <= 0) return;

  String input = Serial.readStringUntil('\n');
  input.trim();
  if (input.length() == 0) return;

  if (input.equalsIgnoreCase("start")) {
    if (buckController_isFaulted()) {
      Serial.println(F("Cannot start -- a hard-limit fault is latched. Reset the board to clear it."));
      return;
    }
    started = true;
    Serial.print(F(">>> START received in "));
    Serial.print(mode == MODE_MANUAL ? F("MANUAL") : F("AUTO"));
    Serial.println(F(" mode. <<<"));
    // START only arms duty-cycle control -- it does NOT close D25 by itself.
    // CONNECTBATTERY is a separate, required command, in either order relative to START.
    // Without it, the buck has zero real input power and any voltage you see on
    // Load/Battery(in) is just floating-node noise, not real power delivery.
    if (!batteryRelayClosed) {
      Serial.println(F(">>> NOTE: D25 is still OPEN -- type CONNECTBATTERY separately if you want the buck to have real input power. Running START alone does not close it. <<<"));
    }
    return;
  }

  if (input.equalsIgnoreCase("stop")) {
    started = false;
    buck_setDutyCycle(0.0);
    lastManualDuty = 0.0;
    Serial.println(F(">>> STOP received. Duty forced to 0%. Type START again to resume. <<<"));
    return;
  }

  if (input.equalsIgnoreCase("manual")) {
    if (started) {
      Serial.println(F("Type STOP before switching modes."));
      return;
    }
    mode = MODE_MANUAL;
    lastManualDuty = 0.0;
    Serial.println(F(">>> Switched to MANUAL mode (open-loop, type a duty cycle after START). <<<"));
    return;
  }

  if (input.equalsIgnoreCase("connectbattery")) {
    if (battFaulted) {
      Serial.println(F("Cannot connect -- battery hard-limit fault is latched. Reset the board to clear it."));
      return;
    }
    setBatteryRelay(true);
    Serial.println(F(">>> D25 CLOSED -- battery now connected to the boost-output/buck-input node. Automatic hard-limit protection is active (voltage/current/boost GaN temp). <<<"));
    return;
  }

  if (input.equalsIgnoreCase("disconnectbattery")) {
    setBatteryRelay(false);
    Serial.println(F(">>> D25 OPEN -- battery disconnected. <<<"));
    return;
  }

  if (input.equalsIgnoreCase("connectloads")) {
    setLoadRelays(true);
    Serial.println(F(">>> Load relays CLOSED -- all 4 load branches now draw current (only 3 physically wired, see header comment). <<<"));
    return;
  }

  if (input.equalsIgnoreCase("disconnectloads")) {
    setLoadRelays(false);
    Serial.println(F(">>> Load relays OPEN. <<<"));
    return;
  }

  if (input.equalsIgnoreCase("auto")) {
    if (started) {
      Serial.println(F("Type STOP before switching modes."));
      return;
    }
    mode = MODE_AUTO;
    buckController_init();   // Reset the real controller's internal duty/fault state to a known starting point
    Serial.println(F(">>> Switched to AUTO mode (real BuckController closed loop, type START to run it). <<<"));
    return;
  }

  if (!started) {
    Serial.println(F("Not started yet. Type START first (or MANUAL/AUTO to pick a mode)."));
    return;
  }

  if (mode != MODE_MANUAL) {
    Serial.println(F("Duty cycle typing only works in MANUAL mode. AUTO mode regulates on its own."));
    return;
  }

  float duty = input.toFloat();
  buck_setDutyCycle(duty);     // buck_setDutyCycle() itself clamps to [0,100] -- BUCK_MAX_DUTY_PERCENT is enforced inside BuckController, not here, so watch the printed value
  lastManualDuty = duty;
  Serial.print(F("Duty set to: "));
  Serial.print(duty, 2);
  Serial.println(F(" %"));
}

// ---------------------------------------------------------------------
// BLOCK 2: periodic status printout -- load sensor reading, commanded
// duty, fault state. Same ~1s cadence as the main project's Serial
// debug prints.
// ---------------------------------------------------------------------
static unsigned long lastPrintTime = 0;

static void printStatus() {
  unsigned long now = millis();
  if (now - lastPrintTime < 1000) return;
  lastPrintTime = now;

  Serial.print(F("[" ));
  Serial.print(mode == MODE_MANUAL ? F("MANUAL") : F("AUTO"));
  Serial.print(started ? F(", RUNNING") : F(", STOPPED"));
  Serial.print(batteryRelayClosed ? F(", BATT CLOSED") : F(", BATT OPEN"));
  Serial.print(loadRelaysClosed ? F(", LOADS CLOSED") : F(", LOADS OPEN"));
  Serial.print(battFaulted ? F(", BATT FAULT] ") : F("] "));

  if (!sensors_isLoadSensorConnected()) {
    Serial.print(F("Load sensor: NOT RESPONDING  "));
  } else {
    PowerReading load = sensors_readLoad();
    Serial.print(F("Load: "));
    Serial.print(load.busVoltage_V, 2);
    Serial.print(F("V, "));
    Serial.print(load.current_A, 2);
    Serial.print(F("A  "));
  }

  if (sensors_isBatterySensorConnected()) {
    PowerReading battery = sensors_readBattery();   // Buck's input -- the same battery boost charges, not read by BuckController itself, just shown here for monitoring
    Serial.print(F("Battery(in): "));
    Serial.print(battery.busVoltage_V, 2);
    Serial.print(F("V, "));
    Serial.print(battery.current_A, 2);
    Serial.print(F("A  "));
  }

  TemperatureReading temps = temperatureSensors_getLatest();
  if (temps.valid) {
    Serial.print(F("BuckGaN: "));
    Serial.print(temps.buckGanSwitchTemp_C, 1);
    Serial.print(F("C  "));
  }

  // WHAT: show 0% whenever actually stopped, instead of querying
  //       lastManualDuty/buckController_getDutyCycle() directly.
  // WHY:  loop() forces buck_setDutyCycle(0.0) every pass while
  //       !started, so the real PWM output genuinely is 0% -- but
  //       neither lastManualDuty nor BuckController's own internal
  //       dutyPercent get reset by STOP itself (only switching modes,
  //       or buckController_init(), resets the latter). Without this,
  //       the status line keeps printing the stale pre-STOP value even
  //       though the hardware is correctly at 0%.
  float displayDuty = started ? (mode == MODE_MANUAL ? lastManualDuty : buckController_getDutyCycle()) : 0.0;
  Serial.print(F("Duty: "));
  Serial.print(displayDuty, 1);
  Serial.print(F("%  "));

  if (buckController_isFaulted()) {
    Serial.print(F("FAULT: "));
    Serial.println(buckController_getFaultReason());
  } else {
    Serial.println(F("OK"));
  }
}

void setup() {
  Serial.begin(9600);
  while (!Serial) {
    // Wait for Serial Monitor -- same reasoning as every other test sketch in this project
  }

  Serial.println(F("--- Buck_Converter_Giga_Test start ---"));
  Serial.println(F("Pins touched: D1 (PWM), D13 (driver enable), D2 (temp probes), D20/D21 (I2C, all sensors via mux), D25/D12/D22/D23/D24 (relays)."));
  Serial.println(F("The battery is connected to the buck's input through D25 -- see CONNECTBATTERY below."));
  // WHAT: print the actual compiled BUCK_STEP_INTERVAL_MS at boot.
  // WHY:  arduino-cli only verifies a build compiles -- it never flashes
  //       the board. This line is the one unambiguous way to check from
  //       the Serial Monitor whether an Upload after a Config.h change
  //       actually took, instead of guessing from how fast duty moves.
  Serial.print(F("Compiled BUCK_STEP_INTERVAL_MS = "));
  Serial.print(BUCK_STEP_INTERVAL_MS);
  Serial.println(F(" ms/step -- if duty jumps faster than this allows, the board is running a STALE build. Re-upload."));
  Serial.println();

  pinMode(RELAY_BOOST_OUTPUT_PIN, OUTPUT);
  setBatteryRelay(false);       // Safe default: open at boot, same as relays_init() forces every relay OFF in the main firmware
  Serial.println(F("D25 (battery connect relay) forced OPEN at boot."));

  pinMode(RELAY_LOAD_DATACENTER_PIN, OUTPUT);
  pinMode(RELAY_LOAD_EV_PIN, OUTPUT);
  pinMode(RELAY_LOAD_LED_LAMP_PIN, OUTPUT);
  pinMode(RELAY_LOAD_OTHER_PIN, OUTPUT);
  setLoadRelays(false);         // Safe default: open at boot
  Serial.println(F("Load relays (D12/D22/D23/D24) forced OPEN at boot."));

  sensors_init();              // Inits all 8 INA226s through the mux
  temperatureSensors_init();   // Brings up D2/1-Wire -- without this, buckController_checkHardLimits()'s thermal check silently sees "no data" and skips
  buck_init();                 // Real module: sets D13 HIGH, configures D1/TIM1 PWM at 0% duty
  buckController_init();

  Serial.println();
  Serial.println(F("Starting in MANUAL mode. Commands:"));
  Serial.println(F("  CONNECTBATTERY    -- close D25, give the buck stage real input power (automatic hard-limit protection active)"));
  Serial.println(F("  DISCONNECTBATTERY -- open D25"));
  Serial.println(F("  CONNECTLOADS      -- close the load relays (D12/D22/D23/D24), draw real current on the output"));
  Serial.println(F("  DISCONNECTLOADS   -- open the load relays"));
  Serial.println(F("  START             -- arm duty-cycle control in the current mode"));
  Serial.println(F("  STOP              -- force 0% duty, must START again to resume"));
  Serial.println(F("  MANUAL            -- switch to open-loop manual duty typing (only while stopped)"));
  Serial.println(F("  AUTO              -- switch to the real closed-loop BuckController (only while stopped)"));
  Serial.println(F("  <number>          -- in MANUAL mode after START, sets duty cycle directly"));
}

void loop() {
  temperatureSensors_update();        // Non-blocking state machine -- must be called every pass for the thermal checks below to ever have real data
  buckController_checkHardLimits();   // Unconditional, every pass, both modes -- see header comment
  checkBatteryHardLimits();           // Unconditional, every pass -- protects D25/the battery connection regardless of mode or START state

  handleSerialCommand();

  if (!started) {
    buck_setDutyCycle(0.0);   // Hold at 0% whenever not started, regardless of mode
  } else if (mode == MODE_AUTO) {
    buckController_update();   // The real closed-loop algorithm -- reads the load sensor and decides duty cycle itself
  }
  // MODE_MANUAL while started: duty is only changed by handleSerialCommand() above when a number is typed -- nothing to do here

  printStatus();
}
