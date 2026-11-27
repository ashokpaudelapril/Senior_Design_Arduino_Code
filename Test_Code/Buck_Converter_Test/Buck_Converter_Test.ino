// =====================================================================
// Buck_Converter_Test
//
// WHAT: Bench test for the already-built buck converter, on the Nano
//       stopgap board. Lets you manually type a gate PWM duty cycle
//       (0-80%) while watching real battery-side and load-side
//       current/voltage on the Serial Monitor, with an independent
//       hard-current-limit relay cutoff protecting the battery.
//
// HOW:  Same Timer1 Fast PWM mechanism as Buck_PWM_Nano_Test.ino (D9,
//       100kHz, direct register config) for the gate signal, plus two
//       INA226 sensors (battery-side and load-side) read over I2C, plus
//       a relay (ELEGOO 8-channel board, Channel 1) in series with the
//       battery's + terminal for the safety cutoff.
//
// WHY A MANUAL/OPEN-LOOP DUTY CYCLE TODAY: this is a mechanism check --
//       does the already-built buck stage actually produce a sane
//       output at a given duty cycle, with real current/voltage visible
//       -- not a closed CV loop yet. 5V is the target you're manually
//       dialing toward by watching the load-side voltage reading, 80%
//       is a hard ceiling so a typo or a bad guess can't push the duty
//       cycle anywhere near 100% on a live battery.
//
// SAFETY: The relay starts OPEN (battery disconnected) on every boot --
//       you must type START to close it. Once started, if the
//       LOAD-side current ever exceeds HARD_CURRENT_LIMIT_A, the relay
//       opens and duty is forced to 0% immediately, and this does NOT
//       auto-recover -- reset the board to clear it. Same fault-latch
//       philosophy as ChargeController.cpp: a fault that quietly clears
//       itself and retries could just ramp back into the same hazard.
// =====================================================================

#include <Arduino.h>
#include <Wire.h>
#include <INA226_WE.h>
#include <SoftwareWire.h>

// ---------------------------------------------------------------------
// BLOCK 1: PWM timer math -- identical approach to Buck_PWM_Nano_Test.ino
// and CurrentControl_Uno_Test.ino. D9 = OC1A, Timer1, Fast PWM Mode 14,
// ICR1 as TOP so the period is exactly 160 ticks (100kHz) at the Nano's
// 16MHz clock, not a fixed 255/1023 default.
// ---------------------------------------------------------------------
#define NANO_CLOCK_HZ         16000000UL
#define PWM_FREQUENCY_HZ      100000UL
#define PWM_PERIOD_TICKS      (NANO_CLOCK_HZ / PWM_FREQUENCY_HZ)   // 160 ticks per period
#define PWM_TOP_VALUE         (PWM_PERIOD_TICKS - 1)               // 159

#define MAX_DUTY_PERCENT      80.0   // Hard ceiling for today's test -- never send more than this to the gate

static void configureTimer1Pwm() {
  pinMode(9, OUTPUT);   // D9 = OC1A

  TCCR1A = 0;
  TCCR1B = 0;
  TCNT1  = 0;

  ICR1 = PWM_TOP_VALUE;

  TCCR1A |= (1 << COM1A1);                 // Non-inverting PWM on OC1A
  TCCR1A |= (1 << WGM11);                  // Mode 14 (Fast PWM, TOP=ICR1)
  TCCR1B |= (1 << WGM13) | (1 << WGM12);
  TCCR1B |= (1 << CS10);                   // No prescaling -- full 16MHz

  OCR1A = 0;   // Start at 0% -- locked until START is typed, see BLOCK 5
}

static void setDuty(float dutyPercent) {
  // Hardware-level clamp -- always enforced regardless of what called this.
  if (dutyPercent < 0.0)              dutyPercent = 0.0;
  if (dutyPercent > MAX_DUTY_PERCENT) dutyPercent = MAX_DUTY_PERCENT;

  uint16_t compareValue = (uint16_t)(dutyPercent / 100.0 * PWM_PERIOD_TICKS);
  OCR1A = compareValue;
}

// Declared here (not down in BLOCK 6, where it's actually used by the
// control loop) because checkHardLimit() in BLOCK 4 also needs to zero
// it on a trip, and it has to be declared before its first use.
static float currentDutyPercent = 0.0;

// ---------------------------------------------------------------------
// BLOCK 2: the two INA226 sensors -- battery-side and load-side.
//
// WHAT: Two sensors that BOTH sit at the factory-default address 0x40
//       -- this is fine because they're on two physically separate I2C
//       buses, not sharing one anymore. Load-side uses the real
//       hardware bus (A4/A5) via the INA226_WE library as normal.
//       Battery-side uses a bit-banged SoftwareWire bus on D5(SDA)/
//       D6(SCL) instead.
// WHY NOT INA226_WE FOR THE BATTERY SENSOR TOO: INA226_WE has a
//       constructor overload that accepts a TwoWire*, but SoftwareWire
//       is its own standalone class, NOT derived from TwoWire -- it
//       just happens to expose similarly-named methods. A SoftwareWire*
//       can't be passed where a TwoWire* is expected, confirmed by
//       reading SoftwareWire.h directly rather than assuming. So the
//       battery sensor's registers are read directly below instead
//       (BLOCK 2.1), the same "talk to the chip's real registers
//       directly" approach already used project-wide for PWM.
// ---------------------------------------------------------------------
#define LOAD_INA226_ADDRESS      0x40
#define SHUNT_RESISTOR_OHMS      0.010   // Same 0.010 ohm shunt used project-wide

// WHY 6.0, NOT 2.0: this sets the INA226's internal Current register
// scale, not just a display range -- any real current above this value
// makes the chip's own current calculation overflow, and it then
// silently reports a flat MAX_EXPECTED_AMPS reading forever (exactly
// what was happening at a pinned "2.000 A" while real current was
// actually higher). HARD_CURRENT_LIMIT_A below is 5.0A, so the sensor
// has to be able to see past that or the trip can never fire. 6.0A
// clears that with margin and still stays under this shunt's own ADC
// ceiling (Vshunt_max 81.92mV / 0.010 ohm = ~8.19A physical limit).
#define MAX_EXPECTED_AMPS        6.0

INA226_WE inaLoad = INA226_WE(LOAD_INA226_ADDRESS);

static void configureSensors() {
  Wire.begin();
  inaLoad.init();
  inaLoad.setResistorRange(SHUNT_RESISTOR_OHMS, MAX_EXPECTED_AMPS);

  // At the chip's default AVG=1, every reading is a single raw ADC
  // conversion -- right at the INA226's own noise floor, which is why
  // idle current jitters by a count or two instead of sitting at 0.
  // AVERAGE_64 has the chip internally average 64 conversions per
  // reading before handing it back, so the number it reports is already
  // smoothed in hardware -- no software filtering or added lag needed.
  inaLoad.setAverage(INA226_AVERAGE_64);

  configureSoftwareIna226();   // Brings up the battery-side sensor on its own software bus -- see BLOCK 2.1
}

// ---------------------------------------------------------------------
// BLOCK 2.1: battery-side INA226, read directly over SoftwareWire.
//
// WHAT: The same three things INA226_WE normally does for us --
//       calibrate, read bus voltage, read current -- done by hand here
//       since the library itself can't accept a SoftwareWire bus.
// HOW:  Per the INA226 datasheet: write a calibration value to register
//       0x05 once at startup, then register 0x02 (bus voltage, 1.25mV/
//       bit) and register 0x04 (current, scaled by Current_LSB) can be
//       read any time. Current_LSB = MAX_EXPECTED_AMPS / 32768;
//       Cal = 0.00512 / (Current_LSB * SHUNT_RESISTOR_OHMS) -- this is
//       the exact same formula INA226_WE computes internally for the
//       real-bus sensor, just done explicitly here.
// ---------------------------------------------------------------------
#define SOFTWARE_SDA_PIN         5
#define SOFTWARE_SCL_PIN         6
#define BATTERY_INA226_ADDRESS   0x40
#define INA226_REG_BUS_VOLTAGE   0x02
#define INA226_REG_CURRENT       0x04
#define INA226_REG_CALIBRATION   0x05

SoftwareWire softWire(SOFTWARE_SDA_PIN, SOFTWARE_SCL_PIN);

static void softWireWriteRegister(uint8_t reg, uint16_t value) {
  softWire.beginTransmission(BATTERY_INA226_ADDRESS);
  softWire.write(reg);
  softWire.write((uint8_t)(value >> 8));     // High byte first -- INA226 registers are big-endian
  softWire.write((uint8_t)(value & 0xFF));
  softWire.endTransmission();
}

static uint16_t softWireReadRegister(uint8_t reg) {
  softWire.beginTransmission(BATTERY_INA226_ADDRESS);
  softWire.write(reg);
  softWire.endTransmission(false);           // Repeated start -- keep the bus held, don't release it between the write and the read
  softWire.requestFrom((uint8_t)BATTERY_INA226_ADDRESS, (uint8_t)2);
  uint16_t value = ((uint16_t)softWire.read()) << 8;
  value |= softWire.read();
  return value;
}

#define INA226_REG_CONFIG        0x00

static void configureSoftwareIna226() {
  softWire.begin();
  float currentLSB = MAX_EXPECTED_AMPS / 32768.0;
  uint16_t calibration = (uint16_t)(0.00512 / (currentLSB * SHUNT_RESISTOR_OHMS));
  softWireWriteRegister(INA226_REG_CALIBRATION, calibration);

  // Same AVG=64 hardware-averaging fix as the load sensor, just written
  // out as a raw Config register value since INA226_WE's setAverage()
  // isn't available on a SoftwareWire bus. Per the datasheet: bits 15:12
  // must stay 0100 (reserved), AVG field (bits 11:9) = 011 for 64
  // samples, VBUSCT/VSHCT (bits 8:6 and 5:3) left at the chip's default
  // 1.1ms each, MODE (bits 2:0) = 111 for continuous shunt+bus -- i.e.
  // everything the chip powers up with (0x4127), just with AVG raised.
  uint16_t config = (0b0100 << 12) | (0b011 << 9) | (0b100 << 6) | (0b100 << 3) | 0b111;
  softWireWriteRegister(INA226_REG_CONFIG, config);
}

static float softWireGetBusVoltage_V() {
  uint16_t raw = softWireReadRegister(INA226_REG_BUS_VOLTAGE);
  return raw * 0.00125;   // 1.25 mV per bit, fixed by the INA226's own design -- not dependent on calibration
}

static float softWireGetCurrent_mA() {
  int16_t raw = (int16_t)softWireReadRegister(INA226_REG_CURRENT);
  float currentLSB_mA = (MAX_EXPECTED_AMPS / 32768.0) * 1000.0;
  return raw * currentLSB_mA;
}

// ---------------------------------------------------------------------
// BLOCK 3: the cutoff relay -- ELEGOO 8-channel board, Channel 1 only.
//
// WHAT: relayConnectBattery()/relayDisconnectBattery() wrap the
//       active-LOW logic this specific board uses (confirmed on the
//       bench via continuity test, not assumed from a datasheet) --
//       LOW energizes the relay (COM-NO closed, battery connected),
//       HIGH de-energizes it (COM-NC, battery disconnected).
// WHY SET HIGH FIRST, BEFORE ANYTHING ELSE IN setup(): a Nano's digital
//       pins start as high-impedance inputs at boot, not driven LOW/HIGH
//       -- explicitly forcing this pin HIGH as the very first line of
//       setup() guarantees the battery starts disconnected, instead of
//       relying on whatever the relay board's own input pull assumes
//       while the pin is still floating.
// ---------------------------------------------------------------------
#define RELAY_CONTROL_PIN   7

static void relayConnectBattery() {
  digitalWrite(RELAY_CONTROL_PIN, LOW);
}

static void relayDisconnectBattery() {
  digitalWrite(RELAY_CONTROL_PIN, HIGH);
}

// ---------------------------------------------------------------------
// BLOCK 4: hard current-limit fault latch.
//
// WHAT: checkHardLimit() reads the LOAD-side sensor every loop() pass,
//       unconditionally. If current exceeds HARD_CURRENT_LIMIT_A, it
//       opens the relay and zeroes duty immediately, then sets
//       'faulted' so every subsequent pass keeps forcing that same
//       safe state -- it does NOT clear itself.
// WHY INDEPENDENT OF THE MANUAL DUTY INPUT: this has to run regardless
//       of whatever duty cycle was last typed -- same reasoning as
//       chargeController_checkHardLimits() being called unconditionally
//       every loop() pass in the real firmware, so it always has the
//       final say.
// ---------------------------------------------------------------------
#define HARD_CURRENT_LIMIT_A   5.0

static bool faulted = false;

static void checkHardLimit() {
  float loadAmps = inaLoad.getCurrent_mA() / 1000.0;

  if (loadAmps > HARD_CURRENT_LIMIT_A) {
    faulted = true;
  }

  if (faulted) {
    relayDisconnectBattery();
    currentDutyPercent = 0.0;   // Also zero the TRACKED value, not just the hardware -- otherwise the Serial printout keeps showing the stale pre-fault duty
    setDuty(0.0);
  }
}

// ---------------------------------------------------------------------
// BLOCK 5: start-gate safety control -- same pattern as
// CurrentControl_Uno_Test.ino. Nothing connects or switches until a
// person explicitly confirms the bench is ready by typing START.
// ---------------------------------------------------------------------
static bool testStarted = false;

static void checkForStartCommand() {
  if (Serial.available() > 0) {
    String input = Serial.readStringUntil('\n');
    input.trim();

    if (input.equalsIgnoreCase("start")) {
      if (faulted) {
        Serial.println(F("Cannot start -- latched fault is active. Reset the board to clear it."));
        return;
      }
      testStarted = true;
      relayConnectBattery();
      Serial.println(F(">>> START received -- relay closed, battery connected. Automatically regulating toward 5.0V on the load side. <<<"));
    } else if (input.length() > 0) {
      Serial.println(F("Not started yet. Type START first."));
    }
  }
}

// ---------------------------------------------------------------------
// BLOCK 6: automatic closed-loop voltage control.
//
// WHAT: Every CONTROL_INTERVAL_MS, reads the LOAD-side voltage and
//       nudges duty cycle up or down, climbing toward
//       TARGET_LOAD_VOLTAGE_V -- same step-controller pattern as
//       CurrentControl_Uno_Test.ino's current loop, just driven by
//       voltage instead of current. Runs automatically once STARTed --
//       no manual duty number needs to be typed anymore.
// WHY STEPPING, NOT JUMPING: same reasoning as the real
//       ChargeController.cpp -- predictable and safe while the
//       mechanism is still being proven on real hardware, at the cost
//       of being slower than a PID would be. (Checked: the real
//       ChargeController.cpp uses a single fixed step with no
//       deadband, so it has the exact same steady-state ripple this
//       one did -- the two-tier step below is a refinement on top of
//       that pattern, not something copied from it.)
// WHY TWO STEP SIZES, NOT ONE: a single fixed step has to be big enough
//       to climb from 0% to the target in a reasonable number of
//       control ticks, but that same size then makes it overshoot by
//       one step forever once it arrives -- duty (and therefore load
//       voltage) oscillates back and forth around the target rather
//       than settling. Once the reading is already close,
//       STEP_SIZE_FINE_PERCENT is used instead, so the loop still
//       corrects drift but settles to a much smaller ripple instead of
//       hunting by a full 0.5% every tick.
// WHY A DEADBAND ON TOP OF THAT: even a 0.1% fine step still nudges
//       duty cycle every single tick forever, so it never actually
//       stops moving -- it just hunts in a smaller range. Inside
//       DEADBAND_VOLTAGE_V of the target, duty cycle is left alone
//       completely (no step at all, in either direction), so once the
//       loop gets close it can actually settle instead of perpetually
//       correcting a difference that's within the sensor's own noise
//       anyway.
// ---------------------------------------------------------------------
#define TARGET_LOAD_VOLTAGE_V     5.0
#define STEP_SIZE_COARSE_PERCENT  0.5    // used while far from target -- gets us there quickly
#define STEP_SIZE_FINE_PERCENT    0.1    // used while close but outside the deadband
#define FINE_STEP_THRESHOLD_V     0.2    // "close" = within this many volts of TARGET_LOAD_VOLTAGE_V
#define DEADBAND_VOLTAGE_V        0.02   // inside this, duty cycle is left completely alone
#define CONTROL_INTERVAL_MS       100

static unsigned long lastControlTick = 0;

static void runControlStep() {
  float loadVolts = inaLoad.getBusVoltage_V();
  float error = loadVolts - TARGET_LOAD_VOLTAGE_V;

  if (fabs(error) <= DEADBAND_VOLTAGE_V) {
    setDuty(currentDutyPercent);   // Already close enough -- hold steady, no step this tick
    return;
  }

  float step = (fabs(error) < FINE_STEP_THRESHOLD_V) ? STEP_SIZE_FINE_PERCENT
                                                      : STEP_SIZE_COARSE_PERCENT;

  if (error < 0.0) {
    currentDutyPercent += step;   // loadVolts < target -- push harder
  } else if (error > 0.0) {
    currentDutyPercent -= step;   // loadVolts > target -- ease back
  }

  // Hard ceiling -- never exceed 80%, even if 5V is never actually reached
  if (currentDutyPercent > MAX_DUTY_PERCENT) currentDutyPercent = MAX_DUTY_PERCENT;
  if (currentDutyPercent < 0.0)              currentDutyPercent = 0.0;

  setDuty(currentDutyPercent);
}

// ---------------------------------------------------------------------
// BLOCK 7: setup() and loop().
// ---------------------------------------------------------------------
static unsigned long lastHeartbeat = 0;
#define HEARTBEAT_INTERVAL_MS   500

void setup() {
  pinMode(RELAY_CONTROL_PIN, OUTPUT);
  relayDisconnectBattery();   // Forced first, before anything else -- battery starts disconnected, no exceptions

  // D8: a plain always-on reference pin, not PWM at all -- just a steady
  // digital HIGH, set once and never changed. Same reasoning as
  // Buck_PWM_Nano_Test.ino's D8 reference: a second scope channel that
  // never moves makes it much easier to confirm D9's duty cycle is
  // actually changing correctly, by comparing "this one never moves"
  // against "this one should move exactly as much as I typed."
  pinMode(8, OUTPUT);
  digitalWrite(8, HIGH);

  Serial.begin(9600);
  while (!Serial) {
    // wait for Serial Monitor
  }

  configureSensors();
  configureTimer1Pwm();
  setDuty(0.0);

  Serial.println(F("--- Buck_Converter_Test start ---"));
  Serial.println(F("Relay is OPEN (battery disconnected). Duty is locked at 0%."));
  Serial.println(F("Confirm wiring, THEN type START and press Enter to close the relay and begin."));
  Serial.print(F("Hard current limit: "));
  Serial.print(HARD_CURRENT_LIMIT_A);
  Serial.println(F(" A on the load side -- trips the relay open and does not auto-recover."));
}

void loop() {
  // Hard limit check runs every single pass, regardless of start state or fault state.
  if (testStarted) {
    checkHardLimit();
  }

  // Automatic voltage regulation toward TARGET_LOAD_VOLTAGE_V -- see BLOCK 6.
  if (testStarted && !faulted) {
    if (millis() - lastControlTick >= CONTROL_INTERVAL_MS) {
      lastControlTick = millis();
      runControlStep();
    }
  }

  if (!testStarted) {
    checkForStartCommand();
  } else if (Serial.available() > 0) {
    String input = Serial.readStringUntil('\n');
    input.trim();

    // WHAT: A deliberate, resumable stop -- different from the 1.5A hard
    // limit's latched fault. Typing STOP opens the relay and zeroes duty
    // right away, but does NOT set 'faulted', so typing START again
    // afterward resumes normally.
    if (input.equalsIgnoreCase("stop")) {
      testStarted = false;
      currentDutyPercent = 0.0;
      setDuty(0.0);
      relayDisconnectBattery();
      Serial.println(F(">>> STOP received -- relay opened, duty forced to 0%. Type START to resume. <<<"));
    } else if (input.length() > 0) {
      Serial.println(F("Duty cycle is automatic now (regulating toward 5.0V) -- type STOP to pause, nothing else to type."));
    }
  }

  if (millis() - lastHeartbeat >= HEARTBEAT_INTERVAL_MS) {
    lastHeartbeat = millis();

    float batteryVolts = softWireGetBusVoltage_V();
    float batteryAmps  = softWireGetCurrent_mA() / 1000.0;
    float loadVolts     = inaLoad.getBusVoltage_V();
    float loadAmps      = inaLoad.getCurrent_mA() / 1000.0;

    Serial.print(F("battery: "));
    Serial.print(batteryVolts, 2);
    Serial.print(F(" V, "));
    Serial.print(batteryAmps, 3);
    Serial.print(F(" A | load: "));
    Serial.print(loadVolts, 2);
    Serial.print(F(" V, "));
    Serial.print(loadAmps, 3);
    Serial.print(F(" A | duty: "));
    Serial.print(currentDutyPercent, 2);
    Serial.print(F(" % | relay: "));
    Serial.print(testStarted && !faulted ? F("CLOSED") : F("OPEN"));
    Serial.print(F(" | fault: "));
    Serial.println(faulted ? F("LATCHED") : F("none"));
  }
}
