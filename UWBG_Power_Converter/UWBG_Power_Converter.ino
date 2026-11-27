// ---------------------------------------------------------------------------
// UWBG_Power_Converter.ino -- main sketch file
//
// WHAT: The top-level file Arduino IDE compiles first. Its job is just to
//       call into the modules (Sensors, BoostConverter, ChargeController,
//       TestMode, Efficiency, Display) from setup()/loop() -- it shouldn't
//       contain sensor/control logic itself.
//
// HOW:  #include "Sensors.h" pulls in that module's public functions.
//       Because Sensors.cpp is in the same sketch folder, the Arduino IDE
//       compiles and links it automatically -- no extra setup needed.
//
// WHY:  Keeping this file thin makes the overall program flow readable at a
//       glance: open this one file to see *what* the system does at
//       startup and every loop, then open the relevant module to see *how*.
// ---------------------------------------------------------------------------

#include <string.h>             // strlen() -- used by printPadded() in the status report below
#include "Config.h"             // Shared pin/calibration constants
#include "Sensors.h"            // Sensor module (INA226 readings)
#include "BoostConverter.h"     // Boost converter gate-drive module
#include "ChargeController.h"   // CC/CV control logic module
#include "BuckConverter.h"      // Buck converter gate-drive module (D1/TIM1 -- see BuckConverter.cpp for bench-verification status)
#include "BuckController.h"     // CV-with-a-ceiling control logic module for the buck stage
#include "TestMode.h"           // Manual duty-cycle override for bench testing
#include "Display.h"            // Display + touch module
#include "Efficiency.h"         // Power-in vs. power-out efficiency calculation
#include "TemperatureSensors.h" // Boost GaN / buck GaN DS18B20 probes
#include "Relays.h"             // Solar/wind/load relay switching
#include "LoadControl.h"        // Operator intent + automatic power-available check for the relays above
#include "RelayCommands.h"      // Typed Serial control over the 8 operator relays, for bench bring-up
#include "WebDashboard.h"       // Status/control page + JSON API served over the Giga's own WiFi -- trend history/charts now live in the laptop app instead (see LaptopDashboard/)

void setup() {
  Serial.begin(9600);       // Start Serial at 9600 baud for debug output over USB
  sensors_init();           // Bring up I2C and calibrate the solar + battery + wind + common bus + load INA226 sensors
  boost_init();             // Gate drive starts at 0% duty -- switch off
  chargeController_init();  // Reset the CC/CV controller's duty cycle state to 0%
  chargeController_remoteStop();   // SAFEGUARD: start every boot deliberately paused, not auto-charging -- D25 only
                                    // closes once charging is actively running, so this means D25 stays open
                                    // until the operator explicitly hits Resume (web dashboard) or types RESUME
                                    // CHARGING (Serial) -- it should never surprise anyone by closing on its own
                                    // the instant there's enough solar/wind, which is what prompted this.
  buck_init();               // Buck gate drive starts at 0% duty -- switch off (see BuckConverter.cpp for bench-verification status)
  buckController_init();    // Reset the buck CV-with-a-ceiling controller's duty cycle state to 0%
  display_init();           // Bring up the ST7796U display + FT6336U touch controller
  temperatureSensors_init(); // Bring up the 1-Wire bus for the boost GaN and buck GaN probes
  relays_init();             // Set up the 9 relay pins as outputs, all starting OFF
  loadControl_init();        // Operator intent for all 8 directly-controlled relays starts at OFF too -- RELAY_BOOST_OUTPUT is managed by ChargeController, not LoadControl
  webDashboard_init();        // Join WiFi and start the login-protected status/relay-control page (skips itself cleanly if WiFi fails)

  if (MANUAL_PWM_TEST_MODE) {   // Print usage instructions only when the test mode is actually active
    Serial.println(F("MANUAL PWM TEST MODE: type a duty cycle 0-100 and press Enter."));
  }

  Serial.println(F("Type HELP for relay commands (LIST / <NAME> ON / <NAME> OFF / ALL ON / ALL OFF)."));
}

// ---------------------------------------------------------------------------
// BLOCK 3 (reorganized 2026-11-24): one organized status report in loop()
//
// WHAT: Every SENSOR_PRINT_INTERVAL_MS, prints one clearly laid-out block
//       covering the live WiFi link state, charging status, every power
//       branch (duty cycle alongside the two stages that have one),
//       efficiency, and both GaN temperatures.
//
// HOW:  printPowerRow() is one small shared helper (a fixed-width padded
//       label, then V/A/W) used for every branch below -- replacing what
//       used to be seven separate, differently-formatted print functions
//       (printSolarReading(), printBatteryReading(), printWindReading(),
//       printExtBatteryReading(), printLoadReading(),
//       printTemperatureReading(), printEfficiency()).
//
// WHY ONE ORGANIZED BLOCK INSTEAD OF SEVEN SEPARATE FUNCTIONS: those used
//       to print one line each, back-to-back, in no particular visual
//       group -- readable one at a time, but scrolling by as an
//       undifferentiated stream made it easy to lose track of where one
//       report ended and the next began, and WiFi link state wasn't
//       printed anywhere at all. This groups every related number under
//       clear section dividers, with one shared row format instead of
//       seven slightly different ones.
// ---------------------------------------------------------------------------

static void printPadded(const char* label, int width) {
  Serial.print(label);
  int pad = width - (int)strlen(label);
  for (int i = 0; i < pad; i++) Serial.print(' ');
}

static void printPowerRow(const char* label, const PowerReading& r) {
  printPadded(label, 16);
  Serial.print(r.busVoltage_V, 2);
  Serial.print(F("V  "));
  Serial.print(r.current_A, 2);
  Serial.print(F("A  "));
  Serial.print(r.power_W, 2);
  Serial.println(F("W"));
}

void printStatusReport() {
  Serial.println(F("========================================"));
  Serial.println(F(" UWBG Power Converter -- Status Report"));
  Serial.println(F("========================================"));

  webDashboard_printStatus();   // "WiFi: ..." line -- see WebDashboard.cpp/.h

  Serial.print(F("Charging: "));
  if (chargeController_isFaulted()) {   // Make a latched fault impossible to miss in the Serial Monitor
    Serial.print(F("FAULT -- "));
    Serial.println(chargeController_getFaultReason());
  } else if (chargeController_isRemoteStopped()) {
    Serial.println(F("STOPPED (remote)"));
  } else {
    Serial.println(F("OK"));
  }
  Serial.println(F("----------------------------------------"));

  printPowerRow("Solar:", sensors_readSolar());
  printPowerRow("Wind:", sensors_readWind());
  printPowerRow("Ext Battery:", sensors_readExtBattery());

  printPowerRow("Battery:", sensors_readBattery());
  Serial.print(F("  Boost Duty: "));
  Serial.print(chargeController_getDutyCycle());   // What the control loop is currently commanding
  Serial.println(F(" %"));

  printPowerRow("Load (total):", sensors_readLoad());   // Aggregated across all 4 demo loads -- see Sensors.cpp
  Serial.print(F("  Buck Duty:  "));
  Serial.print(buckController_getDutyCycle());   // What the buck control loop is currently commanding
  Serial.println(F(" %"));

  // Individual per-channel breakdown -- lets a real current draw (or the
  // lack of one) on one specific load branch be told apart from the
  // aggregate above, e.g. to confirm whether a specific channel left
  // open (nothing really plugged in) is why the aggregate current stays
  // near zero even with the relay closed.
  printPowerRow("  Load1 (DC):", sensors_readLoad1());
  printPowerRow("  Load2 (EV):", sensors_readLoad2());
  printPowerRow("  Load3 (LED):", sensors_readLoad3());
  printPowerRow("  Load4(Other):", sensors_readLoad4());   // The 8th sensor -- previously only folded into "Load (total)" above, never shown on its own

  Serial.println(F("----------------------------------------"));

  EfficiencyReading eff = efficiency_calculate();   // One combined snapshot across all three sensors
  Serial.print(F("Efficiency: "));
  Serial.print(eff.efficiencyPercent);
  Serial.print(F("%  (In="));
  Serial.print(eff.inputPower_W);
  Serial.print(F("W, Out="));
  Serial.print(eff.outputPower_W);
  Serial.println(F("W)"));

  TemperatureReading temps = temperatureSensors_getLatest();   // Cached value -- never blocks
  Serial.print(F("Temp: "));
  if (temps.valid) {
    Serial.print(F("Boost GaN="));
    Serial.print(temps.boostGanSwitchTemp_C);
    Serial.print(F("C  Buck GaN="));
    Serial.print(temps.buckGanSwitchTemp_C);
    Serial.println(F("C"));
  } else {
    Serial.println(F("waiting for probes (not ready yet, or not connected)"));
  }

  Serial.println(F("========================================"));
  Serial.println();
}

// ---------------------------------------------------------------------------
// BLOCK 18 (extended in BLOCK 31): updating the live display and web
// dashboard in loop()
//
// WHAT: Gathers the current values from the sensor, control, and efficiency
//       modules, and hands them to both display_update() (the physical
//       touchscreen) and webDashboard_update() (the WiFi status page).
//
// HOW:  Reads each sensor once, along with the duty cycle, efficiency, and
//       fault flag, and packs them into a DisplayData struct. Both
//       "displays" draw from the exact same snapshot -- no duplicate
//       sensor reads, and the touchscreen and web page can never show two
//       different answers from reading sensors at slightly different
//       moments.
//
// WHY:  Keeps both display modules free of calculations and sensor code.
//       This function is the only place that connects sensors/control to
//       any display.
// ---------------------------------------------------------------------------

void updateDisplay() {
  DisplayData data;
  data.solar = sensors_readSolar();
  data.wind = sensors_readWind();
  data.extBattery = sensors_readExtBattery();
  data.battery = sensors_readBattery();
  data.load = sensors_readLoad();
  data.load1 = sensors_readLoad1();
  data.load2 = sensors_readLoad2();
  data.load3 = sensors_readLoad3();
  data.load4 = sensors_readLoad4();
  data.dutyPercent = chargeController_getDutyCycle();
  data.buckDutyPercent = buckController_getDutyCycle();
  data.efficiencyPercent = efficiency_calculate().efficiencyPercent;
  data.temps = temperatureSensors_getLatest();
  data.faulted = chargeController_isFaulted();
  data.faultReason = chargeController_getFaultReason();
  data.remoteStopped = chargeController_isRemoteStopped();
  display_update(data);
  webDashboard_update(data);   // Cache the same snapshot for browser requests
}

// ---------------------------------------------------------------------------
// BLOCK 4: non-blocking timing in loop()
//
// WHAT: Replaces delay(1000) with a millis()-based check, so printing still
//       happens about once a second but WITHOUT freezing the rest of
//       loop() while it waits.
//
// HOW:  millis() returns the number of milliseconds since the board booted.
//       We remember the last time we printed (lastPrintTime) and compare
//       how much time has passed. When enough has passed, we print and
//       update lastPrintTime. Using subtraction (now - lastPrintTime)
//       instead of comparing raw millis() values directly also handles the
//       millis() counter overflowing and wrapping back to 0 (which happens
//       after about 49 days) correctly, because unsigned integer
//       subtraction wraps the same way.
//
// WHY:  delay() blocks the entire program -- nothing else can run while
//       it's waiting. The boost-converter CC/CV control loop (Block 7,
//       below) needs to check sensor readings and adjust PWM duty cycle
//       many times per second to regulate charging current/voltage
//       properly. If we kept delay(1000), that control loop would only get
//       to run once a second, which is far too slow and would make the
//       charger unstable. Switching to millis() means loop() runs
//       continuously, and BOTH the sensor printing AND the control logic
//       can each run at their own appropriate pace within it.
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// BLOCK 7 (branched in Block 9): running the CC/CV control loop in loop()
//
// WHAT: Calls chargeController_update() on its own timer, separate from
//       (and faster than) the once-a-second Serial printing -- but ONLY
//       when MANUAL_PWM_TEST_MODE is false. When it's true, testMode_update()
//       runs instead, so typed Serial input controls duty cycle directly.
//
// HOW:  Same millis()-based pattern as the print timer, just with its own
//       lastControlTime variable and its own interval
//       (CONTROL_LOOP_INTERVAL_MS = 50ms -- 20 times a second).
//
// WHY:  The control loop needs to run much more often than we print debug
//       output -- printing 20 times a second would flood the Serial
//       Monitor and be unreadable, but the charger still needs to react
//       that quickly to stay stable. Two independent timers let each task
//       run at the pace it actually needs. Branching on MANUAL_PWM_TEST_MODE
//       here means the two modes can never both try to command duty cycle
//       at the same time.
// ---------------------------------------------------------------------------

void loop() {
  static unsigned long lastPrintTime = 0;     // Remembers the millis() value at the last print, kept between loop() calls
  static unsigned long lastControlTime = 0;   // Same idea, for the control loop's own timer
  static unsigned long lastBuckControlTime = 0; // Same idea, for the buck converter's own control loop timer
  static unsigned long lastDisplayTime = 0;   // Same idea, for the display refresh timer
  static unsigned long lastTouchTime = 0;     // Same idea, for the touch poll timer
  unsigned long now = millis();               // Current time (ms since board booted), read fresh each pass

  // BLOCK 22-24: advances the temperature probes' non-blocking read cycle. Cheap to call
  // every loop() pass -- most calls just check a millis() timestamp and return immediately;
  // it only does real work roughly once a second. Called BEFORE either hard-limit check
  // below so both see the freshest possible cached temperature.
  temperatureSensors_update();

  if (MANUAL_PWM_TEST_MODE) {
    testMode_update();   // Bench-test mode: duty cycle comes from typed Serial input, checked every loop() pass
  } else if (now - lastControlTime >= CONTROL_LOOP_INTERVAL_MS) {   // Has a full control interval elapsed?
    lastControlTime = now;          // Reset this timer's reference point
    chargeController_update();      // Read battery sensor, adjust duty cycle one step
  }

  // BLOCK 16: hard safety cutoff for the boost/charge side -- regardless of
  // which mode just ran above, overriding its duty decision if voltage/
  // current exceed the absolute limits in Config.h.
  //
  // REORDERED 2026-11-24: this used to run at the very end of loop(), AFTER
  // both the buck reset-vs-update decision below and loadControl_update()
  // had already read chargeController_isFaulted() for this same pass --
  // meaning on the exact pass a hard limit first tripped, both of those
  // still saw last pass's "not faulted yet" answer, and only reacted one
  // full loop() iteration later. Moving this check here, right after
  // chargeController_update(), keeps its original "always has the final
  // say over THIS pass's duty cycle" property (duty is still finalized
  // before being applied) while also making sure every fault-aware
  // decision later in this SAME pass -- the buck reset-vs-update branch,
  // and loadControl_update()'s fault-shutdown check -- sees this pass's
  // real, current fault state instead of a stale one.
  chargeController_checkHardLimits();

  // Buck's control loop runs on its own independent timer, unconditionally
  // -- MANUAL_PWM_TEST_MODE above is scoped specifically to the boost
  // converter's bench testing (TestMode.cpp), not a general switch, so
  // buck keeps regulating normally regardless of boost's test-mode state.
  //
  // SAFEGUARD (added 2026-11-23): held at a clean 0% via
  // buckController_resetDuty() instead of actually regulating, whenever
  // ChargeController is stopped or faulted -- both guarantee D25 is open
  // and boost duty is 0%, meaning there's no real power possible on the
  // shared boost-output/buck-input node. Without this, buck would keep
  // nudging its duty up chasing whatever floating/noise voltage shows up
  // on that disconnected node (confirmed on the bench: crept to 6.3%
  // with nothing actually connected) -- a real risk, since that stale
  // non-zero duty would still be sitting there the instant charging
  // actually resumes and real power arrives, instead of starting from a
  // clean 0% ramp. Reading chargeController_isFaulted() here now happens
  // AFTER chargeController_checkHardLimits() just ran above (same pass),
  // so a freshly-tripped boost-side fault correctly resets buck duty
  // THIS pass, not one pass late.
  if (now - lastBuckControlTime >= CONTROL_LOOP_INTERVAL_MS) {
    lastBuckControlTime = now;
    if (chargeController_isRemoteStopped() || chargeController_isFaulted()) {
      buckController_resetDuty();
    } else {
      buckController_update();
    }
  }

  // Same reordering reasoning as chargeController_checkHardLimits() above --
  // runs right after buck's own update/reset decision so buck's hard
  // limits are checked with this pass's data, and so buckController_
  // isFaulted() is current for loadControl_update() below.
  buckController_checkHardLimits();

  // Typed Serial relay commands (LIST/<NAME> ON/OFF/ALL ON/ALL OFF/RESET
  // FAULT) -- sets operator intent via the same loadControl_setDesired()
  // entry point the touchscreen and web dashboard use, processed BEFORE
  // loadControl_update() below so a command typed this pass takes effect
  // this same pass, not one pass late. NOTE: if MANUAL_PWM_TEST_MODE is
  // ever flipped back to true, this and testMode_update() both read
  // Serial unconditionally every pass and will race for the same typed
  // line -- that combination isn't supported, only one of the two should
  // be relied on at a time.
  relayCommands_update();

  // BLOCK 28: re-evaluates the 6 relays every loop() pass -- cheap (a
  // sensor read already needed elsewhere, a few comparisons, a few
  // digitalWrite() calls), so no dedicated timer is needed here, unlike
  // the control loop or display refresh above. This is what actually
  // turns the solar/wind relays on/off directly, and applies the
  // automatic power-available check to the 4 load relays. Now runs AFTER
  // both hard-limit checks and relayCommands_update() above, so its own
  // fault-shutdown check sees this pass's real fault state, not last
  // pass's.
  loadControl_update();

  if (now - lastTouchTime >= DISPLAY_TOUCH_POLL_INTERVAL_MS) {   // Has a full touch poll interval elapsed?
    lastTouchTime = now;
    display_handleTouch();   // Switch tabs if the user tapped the tab bar
  }

  if (now - lastDisplayTime >= DISPLAY_UPDATE_INTERVAL_MS) {   // Has a full display interval elapsed?
    lastDisplayTime = now;
    updateDisplay();
  }
  display_renderStep();
  webDashboard_service();

  if (now - lastPrintTime >= SENSOR_PRINT_INTERVAL_MS) {   // Has a full print interval elapsed?
    lastPrintTime = now;        // Reset the timer reference point
    printStatusReport();        // One organized block: WiFi, charging status, every power branch, efficiency, temps
  }
}
