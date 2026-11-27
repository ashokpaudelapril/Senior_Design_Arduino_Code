// =====================================================================
// Boost_Converter_Test  (now also runs the buck converter test)
//
// WHAT: One sketch, two independently-controlled converters, sharing
//       one Arduino Uno:
//         BOOST: three input-side INA226 sensors (solar, wind, external
//                bench battery) feed the common DC bus; one output-side
//                INA226 watches the battery actually being charged.
//                Closed-loop CC/CV control drives OC1A (D9): 1.0A
//                constant current until the output hits 14.4V, then
//                holds voltage there.
//         BUCK:  one load-side INA226 sensor (battery-side reuses the
//                boost output sensor above -- same physical battery).
//                Closed-loop CV control drives OC1B (D10): climbs
//                toward 5.0V on the load side, same stabilizing
//                step/deadband scheme.
//       Both PWM outputs share ONE Timer1 instance (same 100kHz period),
//       but have fully independent duty cycles, fault latches, and
//       fault latches -- a single shared START/STOP (BLOCK 3) brings
//       both up or down together.
//
// WHY ONE SKETCH, NOT TWO: this lets both converters be bench-tested on
//       one Uno without re-wiring between them, and without either
//       converter's pins/relays/sensors overlapping the other's --
//       every pin the boost half already used (D2,D3,D4,D5,D6,D7,D9,
//       D11,D12,A4,A5) is untouched; the buck half only uses D8, D10,
//       D13, A0, and A1 -- A2/A3 are free (buck's battery-side reading
//       reuses the boost output sensor instead of needing its own).
//
// SAFETY: Each converter has its OWN independent fault latch and its
//       own relay(s) -- a fault on one never touches the other. Both
//       follow the same philosophy already used throughout this
//       project: relays start OPEN on every boot, only close after the
//       matching START_* command, and latch OPEN (no auto-recovery) on
//       a hard-limit trip. The boost side additionally has the
//       external-battery relay, which latches OPEN on its own once the
//       output reaches 14.4V (battery considered charged), independent
//       of either fault latch.
// =====================================================================

#include <Arduino.h>
#include <Wire.h>
#include <INA226_WE.h>
#include <SoftwareWire.h>

// ---------------------------------------------------------------------
// BLOCK 1: shared Timer1 PWM setup -- ONE timer, TWO independent
// compare channels. OC1A (D9) drives the boost gate, OC1B (D10) drives
// the buck gate. Both run at the exact same 100kHz (ICR1=159, Fast PWM
// Mode 14, no prescaling, 16MHz clock) because they share the same
// TOP value -- but OCR1A and OCR1B are separate registers, so each
// gate's duty cycle is set independently.
// ---------------------------------------------------------------------
#define UNO_CLOCK_HZ           16000000UL
#define PWM_FREQUENCY_HZ       100000UL
#define PWM_PERIOD_TICKS       (UNO_CLOCK_HZ / PWM_FREQUENCY_HZ)   // 160 ticks per period
#define PWM_TOP_VALUE           (PWM_PERIOD_TICKS - 1)             // 159

#define MAX_DUTY_PERCENT  80.0   // Shared safety ceiling, both converters -- matches the real ChargeController.cpp

static void configureTimer1Pwm() {
  pinMode(9, OUTPUT);    // D9  = OC1A (boost gate)
  pinMode(10, OUTPUT);   // D10 = OC1B (buck gate)

  TCCR1A = 0;
  TCCR1B = 0;
  TCNT1  = 0;

  ICR1 = PWM_TOP_VALUE;

  TCCR1A |= (1 << COM1A1) | (1 << COM1B1);   // Non-inverting PWM on BOTH OC1A and OC1B
  TCCR1A |= (1 << WGM11);                    // Mode 14 (Fast PWM, TOP=ICR1)
  TCCR1B |= (1 << WGM13) | (1 << WGM12);
  TCCR1B |= (1 << CS10);                     // No prescaling -- full 16MHz

  OCR1A = 0;   // Boost starts at 0% -- locked until START
  OCR1B = 0;   // Buck starts at 0% -- locked until START
}

static void setDutyBoost(float dutyPercent) {
  if (dutyPercent < 0.0)             dutyPercent = 0.0;
  if (dutyPercent > MAX_DUTY_PERCENT) dutyPercent = MAX_DUTY_PERCENT;
  OCR1A = (uint16_t)(dutyPercent / 100.0 * PWM_PERIOD_TICKS);
}

static void setDutyBuck(float dutyPercent) {
  if (dutyPercent < 0.0)             dutyPercent = 0.0;
  if (dutyPercent > MAX_DUTY_PERCENT) dutyPercent = MAX_DUTY_PERCENT;
  OCR1B = (uint16_t)(dutyPercent / 100.0 * PWM_PERIOD_TICKS);
}

// Declared here, not down where they're actually used by each control
// loop, because each hard-limit fault check also needs to zero its own
// duty on a trip, and they have to be declared before first use.
static float boostDutyPercent = 0.0;
static float buckDutyPercent  = 0.0;

// A generic always-HIGH scope reference, same trick used in both
// standalone test sketches -- only one is needed since it's just a
// "this line never moves" comparison point, usable against either gate.
#define SCOPE_REFERENCE_PIN   8

// ---------------------------------------------------------------------
// BLOCK 2: relays -- three total. Two for the boost side (output/
// battery relay + external-battery relay, same roles as before), one
// for the buck side (its own output/load relay). All three are
// active-LOW (confirmed on the bench for the original relay boards --
// reconfirm if either converter is now on a different relay board).
//
// WHY "BATTERY" FOR BOOST BUT "LOAD" FOR BUCK, NOT THE SAME WORD FOR
// BOTH: boost's output genuinely IS the battery (it steps solar/wind up
// to charge it), so that relay protects the battery. Buck's topology is
// the opposite -- the battery is buck's INPUT, and its output is a load
// (there's no battery on buck's output side at all) -- so BUCK_RELAY_PIN
// protects whatever load is drawing the 5V output, not a battery.
// ---------------------------------------------------------------------
#define BOOST_RELAY_PIN           7    // Boost output/battery relay
#define EXT_BATTERY_RELAY_PIN     4    // Boost external-battery relay
#define BUCK_RELAY_PIN            13   // Buck output/load relay
#define SOLAR_RELAY_PIN           A2   // Solar input relay -- A2/A3 were the two free pins left over once the redundant buck battery sensor was removed

static void boostRelayConnect()    { digitalWrite(BOOST_RELAY_PIN, LOW); }
static void boostRelayDisconnect() { digitalWrite(BOOST_RELAY_PIN, HIGH); }
static void extBatteryConnect()    { digitalWrite(EXT_BATTERY_RELAY_PIN, LOW); }
static void extBatteryDisconnect() { digitalWrite(EXT_BATTERY_RELAY_PIN, HIGH); }
static void buckRelayConnect()     { digitalWrite(BUCK_RELAY_PIN, LOW); }
static void buckRelayDisconnect()  { digitalWrite(BUCK_RELAY_PIN, HIGH); }
static void solarRelayConnect()    { digitalWrite(SOLAR_RELAY_PIN, LOW); }
static void solarRelayDisconnect() { digitalWrite(SOLAR_RELAY_PIN, HIGH); }

// ---------------------------------------------------------------------
// BLOCK 4: all five INA226 sensors.
//
// Boost side (unchanged from before): one real-Wire output sensor,
// three SoftwareWire input sensors (solar, wind, external battery).
// Buck side (new): both sensors have to be SoftwareWire too, since the
// real Wire bus (A4/A5) is already spoken for by the boost output
// sensor at the same default 0x40 address -- same reasoning already
// applied to the other three boost inputs.
// ---------------------------------------------------------------------
#define SHUNT_RESISTOR_OHMS      0.010
#define OUTPUT_MAX_AMPS          2.0    // Boost output -- past its own 1.5A hard limit
#define INPUT_MAX_AMPS           3.0    // Boost inputs -- past their ~2A/branch spec
#define BUCK_MAX_AMPS            6.0    // Buck load sensor -- past its own 5.0A hard limit (same fix as the standalone buck test)

#define OUTPUT_INA226_ADDRESS    0x40
INA226_WE inaOutput = INA226_WE(OUTPUT_INA226_ADDRESS);

#define SOLAR_SDA_PIN        2
#define SOLAR_SCL_PIN        3
#define WIND_SDA_PIN         5
#define WIND_SCL_PIN         6
#define EXT_BATT_SDA_PIN     11
#define EXT_BATT_SCL_PIN     12
#define BUCK_LOAD_SDA_PIN    A0
#define BUCK_LOAD_SCL_PIN    A1
// No separate buck battery-side sensor -- boost's output and buck's
// battery-side input are the same physical battery, so inaOutput
// (BLOCK 4, real Wire bus) is reused for both. A2/A3 are free.
#define SOFTWIRE_INA226_ADDRESS 0x40

#define INA226_REG_CONFIG        0x00
#define INA226_REG_BUS_VOLTAGE   0x02
#define INA226_REG_CURRENT       0x04
#define INA226_REG_CALIBRATION   0x05

SoftwareWire softWireSolar(SOLAR_SDA_PIN, SOLAR_SCL_PIN);
SoftwareWire softWireWind(WIND_SDA_PIN, WIND_SCL_PIN);
SoftwareWire softWireExtBattery(EXT_BATT_SDA_PIN, EXT_BATT_SCL_PIN);
SoftwareWire softWireBuckLoad(BUCK_LOAD_SDA_PIN, BUCK_LOAD_SCL_PIN);

static void softWireWriteRegister(SoftwareWire &bus, uint8_t reg, uint16_t value) {
  bus.beginTransmission(SOFTWIRE_INA226_ADDRESS);
  bus.write(reg);
  bus.write((uint8_t)(value >> 8));     // High byte first -- INA226 registers are big-endian
  bus.write((uint8_t)(value & 0xFF));
  bus.endTransmission();
}

static uint16_t softWireReadRegister(SoftwareWire &bus, uint8_t reg) {
  bus.beginTransmission(SOFTWIRE_INA226_ADDRESS);
  bus.write(reg);
  bus.endTransmission(false);           // Repeated start -- keep the bus held between write and read
  bus.requestFrom((uint8_t)SOFTWIRE_INA226_ADDRESS, (uint8_t)2);
  uint16_t value = ((uint16_t)bus.read()) << 8;
  value |= bus.read();
  return value;
}

// maxAmps is passed in (rather than a single project-wide constant)
// since the boost inputs (3.0A) and the buck sensors (6.0A) use
// different calibration ranges.
static void configureSoftwareIna226(SoftwareWire &bus, float maxAmps) {
  bus.begin();

  float currentLSB = maxAmps / 32768.0;
  uint16_t calibration = (uint16_t)(0.00512 / (currentLSB * SHUNT_RESISTOR_OHMS));
  softWireWriteRegister(bus, INA226_REG_CALIBRATION, calibration);

  // AVG=64 (field value 3) at bits 11:9, everything else left at the
  // chip's own default -- see Buck_Converter_Test.ino for the full
  // bit-by-bit derivation of this value.
  uint16_t config = (0b0100 << 12) | (0b011 << 9) | (0b100 << 6) | (0b100 << 3) | 0b111;
  softWireWriteRegister(bus, INA226_REG_CONFIG, config);
}

static float softWireGetBusVoltage_V(SoftwareWire &bus) {
  uint16_t raw = softWireReadRegister(bus, INA226_REG_BUS_VOLTAGE);
  return raw * 0.00125;   // 1.25 mV per bit, fixed by the INA226's own design
}

static float softWireGetCurrent_A(SoftwareWire &bus, float maxAmps) {
  int16_t raw = (int16_t)softWireReadRegister(bus, INA226_REG_CURRENT);
  float currentLSB_A = maxAmps / 32768.0;
  return raw * currentLSB_A;
}

static void configureSensors() {
  Wire.begin();
  inaOutput.init();
  inaOutput.setResistorRange(SHUNT_RESISTOR_OHMS, OUTPUT_MAX_AMPS);
  inaOutput.setAverage(INA226_AVERAGE_64);

  configureSoftwareIna226(softWireSolar, INPUT_MAX_AMPS);
  configureSoftwareIna226(softWireWind, INPUT_MAX_AMPS);
  configureSoftwareIna226(softWireExtBattery, INPUT_MAX_AMPS);
  configureSoftwareIna226(softWireBuckLoad, BUCK_MAX_AMPS);
}

// ---------------------------------------------------------------------
// BLOCK 3: independent start-gates for each converter, plus the boost
// side's extra charged-latch. Each converter's state is fully separate
// -- starting/stopping/faulting one never touches the other.
// ---------------------------------------------------------------------
static bool boostStarted = false;
static bool boostFaulted = false;             // Set by checkBoostHardLimit()
static bool extBatteryChargedLatch = false;   // Set by checkExtBatteryChargedLatch(), boost-only

static bool buckStarted = false;
static bool buckFaulted = false;              // Set by checkBuckHardLimit()

static void applyBoostRelayStates() {
  if (boostStarted && !boostFaulted) {
    boostRelayConnect();
  } else {
    boostRelayDisconnect();
  }

  // Solar input relay -- same simple gating as the boost output relay
  // above: stays open until START is typed, so solar only actually
  // connects to the common bus once the operator explicitly says so --
  // not before, and not automatically.
  if (boostStarted && !boostFaulted) {
    solarRelayConnect();
  } else {
    solarRelayDisconnect();
  }

  if (boostStarted && !boostFaulted && !extBatteryChargedLatch) {
    extBatteryConnect();
  } else {
    extBatteryDisconnect();
  }
}

static void applyBuckRelayState() {
  if (buckStarted && !buckFaulted) {
    buckRelayConnect();
  } else {
    buckRelayDisconnect();
  }
}

// WHAT: one shared START/STOP, controlling BOTH converters together --
// each converter's own fault latch can still independently block its
// half from actually starting (e.g. if boost is latched faulted, START
// still brings buck up normally and just reports boost separately).
static void checkForCommands() {
  if (Serial.available() <= 0) {
    return;
  }

  String input = Serial.readStringUntil('\n');
  input.trim();

  if (input.equalsIgnoreCase("start")) {
    if (!boostFaulted) {
      boostStarted = true;
      applyBoostRelayStates();
    } else {
      Serial.println(F("Boost NOT started -- latched fault is active. Reset the board to clear it."));
    }

    if (!buckFaulted) {
      buckStarted = true;
      applyBuckRelayState();
    } else {
      Serial.println(F("Buck NOT started -- latched fault is active. Reset the board to clear it."));
    }

    Serial.println(F(">>> START received -- both relays closed (unless latched faulted above), automatic control begins. <<<"));
    if (extBatteryChargedLatch) {
      Serial.println(F("External battery stays OPEN -- output already reached 14.4V earlier this run."));
    }

  } else if (input.equalsIgnoreCase("stop")) {
    boostStarted = false;
    boostDutyPercent = 0.0;
    setDutyBoost(0.0);
    applyBoostRelayStates();

    buckStarted = false;
    buckDutyPercent = 0.0;
    setDutyBuck(0.0);
    applyBuckRelayState();

    Serial.println(F(">>> STOP received -- all relays opened, both duty cycles forced to 0%. Type START to resume. <<<"));

  } else if (input.length() > 0) {
    Serial.println(F("Unknown command. Use START or STOP."));
  }
}

// ---------------------------------------------------------------------
// BLOCK 5: hard-limit fault latches -- fully independent per converter.
// Each runs unconditionally whenever its own converter is started,
// regardless of what that converter's own control step just decided.
// ---------------------------------------------------------------------
#define BOOST_HARD_LIMIT_MAX_VOLTAGE_V   15.0   // Matches the real Config.h
#define BOOST_HARD_LIMIT_MAX_CURRENT_A   1.5    // Matches the real Config.h
#define BUCK_HARD_CURRENT_LIMIT_A        5.0    // Matches the standalone Buck_Converter_Test.ino

static void checkBoostHardLimit() {
  float outVolts = inaOutput.getBusVoltage_V();
  float outAmps   = inaOutput.getCurrent_mA() / 1000.0;

  if (outVolts > BOOST_HARD_LIMIT_MAX_VOLTAGE_V || outAmps > BOOST_HARD_LIMIT_MAX_CURRENT_A) {
    boostFaulted = true;
  }

  if (boostFaulted) {
    boostDutyPercent = 0.0;
    setDutyBoost(0.0);
    applyBoostRelayStates();
  }
}

static void checkBuckHardLimit() {
  float loadAmps = softWireGetCurrent_A(softWireBuckLoad, BUCK_MAX_AMPS);

  if (loadAmps > BUCK_HARD_CURRENT_LIMIT_A) {
    buckFaulted = true;
  }

  if (buckFaulted) {
    buckDutyPercent = 0.0;
    setDutyBuck(0.0);
    applyBuckRelayState();
  }
}

// ---------------------------------------------------------------------
// BLOCK 6: automatic closed-loop control for each converter. Both use
// the same coarse/fine-step-plus-deadband stabilizing scheme.
// ---------------------------------------------------------------------
#define CHARGE_TARGET_CURRENT_A      1.0    // Boost CC target -- matches the real Config.h
#define CHARGE_TARGET_VOLTAGE_V      14.4   // Boost CV target -- matches the real Config.h
#define CHARGE_STEP_COARSE_PERCENT   0.5
#define CHARGE_STEP_FINE_PERCENT     0.1
#define CURRENT_FINE_THRESHOLD_A     0.10
#define CURRENT_DEADBAND_A           0.02
#define VOLTAGE_FINE_THRESHOLD_V     0.5
#define VOLTAGE_DEADBAND_V           0.05

#define BUCK_TARGET_LOAD_VOLTAGE_V   5.0
#define BUCK_STEP_COARSE_PERCENT     0.5
#define BUCK_STEP_FINE_PERCENT       0.1
#define BUCK_FINE_STEP_THRESHOLD_V   0.2
#define BUCK_DEADBAND_VOLTAGE_V      0.02

#define CONTROL_INTERVAL_MS          100

static float pickStep(float absError, float fineThreshold, float coarseStep, float fineStep) {
  return (absError < fineThreshold) ? fineStep : coarseStep;
}

// ---------------------------------------------------------------------
// BLOCK 8: external-battery auto-cutoff (boost-only) -- once the output
// reaches the 14.4V CV target, the battery is considered charged and
// the external bench source is no longer needed. Latches (doesn't
// auto-reconnect if voltage later dips).
// ---------------------------------------------------------------------
static void checkExtBatteryChargedLatch() {
  if (extBatteryChargedLatch) {
    return;
  }

  float outVolts = inaOutput.getBusVoltage_V();
  if (outVolts >= CHARGE_TARGET_VOLTAGE_V) {
    extBatteryChargedLatch = true;
    applyBoostRelayStates();
    Serial.println(F(">>> Output reached 14.4V -- battery considered charged. External battery relay opened, latched off. <<<"));
  }
}

static unsigned long lastBoostControlTick = 0;
static unsigned long lastBuckControlTick  = 0;

static void runBoostControlStep() {
  float outVolts = inaOutput.getBusVoltage_V();
  float outAmps   = inaOutput.getCurrent_mA() / 1000.0;

  float voltageError = outVolts - CHARGE_TARGET_VOLTAGE_V;   // >0 once at/over the CV cap
  float currentError = outAmps  - CHARGE_TARGET_CURRENT_A;   // >0 once at/over the CC target

  if (voltageError >= 0.0) {
    if (voltageError <= VOLTAGE_DEADBAND_V) { setDutyBoost(boostDutyPercent); return; }
    boostDutyPercent -= pickStep(voltageError, VOLTAGE_FINE_THRESHOLD_V, CHARGE_STEP_COARSE_PERCENT, CHARGE_STEP_FINE_PERCENT);
  } else if (currentError < 0.0) {
    if (fabs(currentError) <= CURRENT_DEADBAND_A) { setDutyBoost(boostDutyPercent); return; }
    boostDutyPercent += pickStep(fabs(currentError), CURRENT_FINE_THRESHOLD_A, CHARGE_STEP_COARSE_PERCENT, CHARGE_STEP_FINE_PERCENT);
  } else {
    if (fabs(currentError) <= CURRENT_DEADBAND_A) { setDutyBoost(boostDutyPercent); return; }
    boostDutyPercent -= pickStep(fabs(currentError), CURRENT_FINE_THRESHOLD_A, CHARGE_STEP_COARSE_PERCENT, CHARGE_STEP_FINE_PERCENT);
  }

  if (boostDutyPercent > MAX_DUTY_PERCENT) boostDutyPercent = MAX_DUTY_PERCENT;
  if (boostDutyPercent < 0.0)              boostDutyPercent = 0.0;
  setDutyBoost(boostDutyPercent);
}

static void runBuckControlStep() {
  float loadVolts = softWireGetBusVoltage_V(softWireBuckLoad);
  float error = loadVolts - BUCK_TARGET_LOAD_VOLTAGE_V;

  if (fabs(error) <= BUCK_DEADBAND_VOLTAGE_V) {
    setDutyBuck(buckDutyPercent);
    return;
  }

  float step = pickStep(fabs(error), BUCK_FINE_STEP_THRESHOLD_V, BUCK_STEP_COARSE_PERCENT, BUCK_STEP_FINE_PERCENT);

  if (error < 0.0) {
    buckDutyPercent += step;
  } else if (error > 0.0) {
    buckDutyPercent -= step;
  }

  if (buckDutyPercent > MAX_DUTY_PERCENT) buckDutyPercent = MAX_DUTY_PERCENT;
  if (buckDutyPercent < 0.0)              buckDutyPercent = 0.0;
  setDutyBuck(buckDutyPercent);
}

// ---------------------------------------------------------------------
// BLOCK 7: setup().
// ---------------------------------------------------------------------
void setup() {
  pinMode(BOOST_RELAY_PIN, OUTPUT);
  pinMode(EXT_BATTERY_RELAY_PIN, OUTPUT);
  pinMode(BUCK_RELAY_PIN, OUTPUT);
  pinMode(SOLAR_RELAY_PIN, OUTPUT);
  boostRelayDisconnect();   // All four relays forced open first, before anything else
  extBatteryDisconnect();
  buckRelayDisconnect();
  solarRelayDisconnect();

  pinMode(SCOPE_REFERENCE_PIN, OUTPUT);
  digitalWrite(SCOPE_REFERENCE_PIN, HIGH);

  Serial.begin(9600);
  while (!Serial) {
    // wait for Serial Monitor
  }

  configureTimer1Pwm();
  setDutyBoost(0.0);
  setDutyBuck(0.0);
  configureSensors();

  Serial.println(F("--- Boost_Converter_Test (boost + buck) start ---"));
  Serial.println(F("All relays OPEN, both duty cycles locked at 0%."));
  Serial.println(F("Commands: START / STOP -- controls both converters together."));
  Serial.print(F("Boost hard limit: "));
  Serial.print(BOOST_HARD_LIMIT_MAX_VOLTAGE_V);
  Serial.print(F("V / "));
  Serial.print(BOOST_HARD_LIMIT_MAX_CURRENT_A);
  Serial.println(F("A on the output."));
  Serial.print(F("Buck hard limit: "));
  Serial.print(BUCK_HARD_CURRENT_LIMIT_A);
  Serial.println(F("A on the load side. Neither fault auto-recovers -- reset the board to clear."));
}

// ---------------------------------------------------------------------
// BLOCK 9: main loop -- each converter's fault check, charged-latch
// (boost only), and control step run independently, gated only by its
// own started/faulted state. One combined heartbeat print every
// HEARTBEAT_INTERVAL_MS.
// ---------------------------------------------------------------------
static unsigned long lastHeartbeat = 0;
#define HEARTBEAT_INTERVAL_MS   500

void loop() {
  if (boostStarted) {
    checkBoostHardLimit();
  }
  if (boostStarted && !boostFaulted) {
    checkExtBatteryChargedLatch();
    if (millis() - lastBoostControlTick >= CONTROL_INTERVAL_MS) {
      lastBoostControlTick = millis();
      runBoostControlStep();
    }
  }

  if (buckStarted) {
    checkBuckHardLimit();
  }
  if (buckStarted && !buckFaulted) {
    if (millis() - lastBuckControlTick >= CONTROL_INTERVAL_MS) {
      lastBuckControlTick = millis();
      runBuckControlStep();
    }
  }

  checkForCommands();

  if (millis() - lastHeartbeat >= HEARTBEAT_INTERVAL_MS) {
    lastHeartbeat = millis();

    float solarVolts = softWireGetBusVoltage_V(softWireSolar);
    float solarAmps  = softWireGetCurrent_A(softWireSolar, INPUT_MAX_AMPS);
    float windVolts  = softWireGetBusVoltage_V(softWireWind);
    float windAmps   = softWireGetCurrent_A(softWireWind, INPUT_MAX_AMPS);
    float extVolts   = softWireGetBusVoltage_V(softWireExtBattery);
    float extAmps    = softWireGetCurrent_A(softWireExtBattery, INPUT_MAX_AMPS);
    float outVolts   = inaOutput.getBusVoltage_V();
    float outAmps    = inaOutput.getCurrent_mA() / 1000.0;

    Serial.print(F("BOOST solar: "));
    Serial.print(solarVolts, 2);
    Serial.print(F(" V, "));
    Serial.print(solarAmps, 3);
    Serial.print(F(" A | wind: "));
    Serial.print(windVolts, 2);
    Serial.print(F(" V, "));
    Serial.print(windAmps, 3);
    Serial.print(F(" A | ext_batt: "));
    Serial.print(extVolts, 2);
    Serial.print(F(" V, "));
    Serial.print(extAmps, 3);
    Serial.print(F(" A | output: "));
    Serial.print(outVolts, 2);
    Serial.print(F(" V, "));
    Serial.print(outAmps, 3);
    Serial.print(F(" A | duty: "));
    Serial.print(boostDutyPercent, 2);
    Serial.print(F(" % | relay: "));
    Serial.print(boostStarted && !boostFaulted ? F("CLOSED") : F("OPEN"));
    Serial.print(F(" | solar_relay: "));
    Serial.print(boostStarted && !boostFaulted ? F("CLOSED") : F("OPEN"));
    Serial.print(F(" | ext_relay: "));
    Serial.print((boostStarted && !boostFaulted && !extBatteryChargedLatch) ? F("CLOSED") : F("OPEN"));
    Serial.print(F(" | fault: "));
    Serial.println(boostFaulted ? F("LATCHED") : F("none"));

    // Battery-side reading reuses outVolts/outAmps from the BOOST block
    // above -- boost's output and buck's battery-side input are the
    // same physical battery, so there's no separate sensor to read.
    float loadVolts  = softWireGetBusVoltage_V(softWireBuckLoad);
    float loadAmps   = softWireGetCurrent_A(softWireBuckLoad, BUCK_MAX_AMPS);

    Serial.print(F("BUCK  battery: "));
    Serial.print(outVolts, 2);
    Serial.print(F(" V, "));
    Serial.print(outAmps, 3);
    Serial.print(F(" A | load: "));
    Serial.print(loadVolts, 2);
    Serial.print(F(" V, "));
    Serial.print(loadAmps, 3);
    Serial.print(F(" A | duty: "));
    Serial.print(buckDutyPercent, 2);
    Serial.print(F(" % | relay: "));
    Serial.print(buckStarted && !buckFaulted ? F("CLOSED") : F("OPEN"));
    Serial.print(F(" | fault: "));
    Serial.println(buckFaulted ? F("LATCHED") : F("none"));
  }
}
