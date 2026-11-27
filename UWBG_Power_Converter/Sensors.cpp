// ---------------------------------------------------------------------------
// SENSORS MODULE (implementation)
//
// WHAT: Sets up I2C and all 8 INA226 sensor objects (solar, wind, external
//       battery, boost output/"battery", and 4 individual load sensors),
//       all reached through a TCA9548A multiplexer, and exposes
//       sensors_init() to bring them online.
//
// HOW:  INA226_WE measures the voltage across a known shunt resistor to
//       derive current (I = V_shunt / R_shunt), then combines that with bus
//       voltage for power. setResistorRange() tells the library our shunt
//       value (0.010 ohm) and the max current we expect to see (2.0 A) so
//       it sizes its internal calibration register correctly -- get this
//       wrong and current/power readings come out scaled incorrectly even
//       though voltage still looks fine.
//
//       Every sensor object below is constructed at the SAME address
//       (INA226_MUXED_ADDR, 0x40) -- what actually determines which
//       physical chip responds is selectMuxChannel(), called immediately
//       before every transaction. An INA226_WE object is really just "a
//       handle for talking to address 0x40"; which real sensor sits behind
//       that address at any moment is entirely the mux's doing.
//
// WHY:  This lives in its own .cpp file (not the main .ino) so the sensor
//       objects and their setup details are private to this module --
//       nothing outside Sensors.cpp/.h needs to know an INA226_WE object or
//       a mux even exists.
// ---------------------------------------------------------------------------

#include <Wire.h>          // I2C bus library
#include <INA226_WE.h>     // INA226 sensor driver library
#include "Sensors.h"       // This module's own public declarations (PowerReading, etc.)
#include "Config.h"        // Sensor channel + calibration constants

INA226_WE inaSolar       = INA226_WE(INA226_MUXED_ADDR);
INA226_WE inaWind        = INA226_WE(INA226_MUXED_ADDR);
INA226_WE inaExtBattery  = INA226_WE(INA226_MUXED_ADDR);
INA226_WE inaBattery     = INA226_WE(INA226_MUXED_ADDR);   // "boost output" -- same point as always, see Sensors.h
INA226_WE inaLoad1       = INA226_WE(INA226_MUXED_ADDR);   // Data center
INA226_WE inaLoad2       = INA226_WE(INA226_MUXED_ADDR);   // EV charging
INA226_WE inaLoad3       = INA226_WE(INA226_MUXED_ADDR);   // LED lamp
INA226_WE inaLoad4       = INA226_WE(INA226_MUXED_ADDR);   // Other

// ---------------------------------------------------------------------------
// selectMuxChannel() -- must be called before any I2C transaction aimed at
// a muxed sensor. The TCA9548A only routes to whichever channel was
// selected last, so this can't be a one-time setup() call -- every
// transaction needs it fresh, for every sensor, every time. A plain raw
// I2C write (not through INA226_WE), same "talk to the real registers
// directly" approach already used project-wide -- the mux has no library
// here, just one control byte.
// ---------------------------------------------------------------------------
static void selectMuxChannel(uint8_t channel) {
  Wire.beginTransmission(TCA9548A_ADDR);
  Wire.write(1 << channel);   // One-hot channel select -- only this channel's SDx/SCx gets bridged to the main bus
  Wire.endTransmission();
}

// ---------------------------------------------------------------------------
// probeAllChannels() -- one-time boot diagnostic. Whether every sensor's
// address jumper was actually reset to the factory default (0x40) when it
// moved behind the mux, versus still carrying its old direct-wired address,
// has never been confirmed on real hardware -- see Config.h. This settles
// it from the real bus at every boot instead of guessing.
// ---------------------------------------------------------------------------
static bool probeAddress(uint8_t addr) {
  Wire.beginTransmission(addr);
  return (Wire.endTransmission() == 0);
}

static void probeChannel(uint8_t channel, const char* label, uint8_t oldAddr) {
  selectMuxChannel(channel);
  bool at0x40  = probeAddress(0x40);
  bool atOld   = (oldAddr != 0x40) ? probeAddress(oldAddr) : at0x40;

  Serial.print(F("  ch"));
  Serial.print(channel);
  Serial.print(F(" ("));
  Serial.print(label);
  Serial.print(F("): 0x40 "));
  Serial.print(at0x40 ? F("ACK") : F("no response"));
  if (oldAddr != 0x40) {
    Serial.print(F(", 0x"));
    Serial.print(oldAddr, HEX);
    Serial.print(F(" "));
    Serial.print(atOld ? F("ACK") : F("no response"));
  }
  Serial.println();
}

static void probeAllChannels() {
  Serial.println(F("Sensors: probing all 8 mux channels..."));
  probeChannel(MUX_CHANNEL_SOLAR,        "solar",        0x40);
  probeChannel(MUX_CHANNEL_WIND,         "wind",         0x42);
  probeChannel(MUX_CHANNEL_EXT_BATTERY,  "ext battery",  0x40);
  probeChannel(MUX_CHANNEL_BOOST_OUTPUT, "boost output", 0x41);
  probeChannel(MUX_CHANNEL_LOAD1,        "load1",        0x44);
  probeChannel(MUX_CHANNEL_LOAD2,        "load2",        0x40);
  probeChannel(MUX_CHANNEL_LOAD3,        "load3",        0x40);
  probeChannel(MUX_CHANNEL_LOAD4,        "load4",        0x40);
  Serial.println(F("All sensor objects assume 0x40 through the mux -- if any line above shows ACK only at its OLD address, that sensor's jumper needs resetting to the factory default."));
}

void sensors_init() {
  Wire.begin();   // Join I2C bus as controller (SDA=pin20, SCL=pin21 on both Mega and Giga)

  probeAllChannels();   // One-time diagnostic -- see comment above probeAllChannels()

  selectMuxChannel(MUX_CHANNEL_SOLAR);
  inaSolar.init();
  inaSolar.setResistorRange(INA226_SHUNT_OHMS, INA226_MAX_AMPS);

  selectMuxChannel(MUX_CHANNEL_WIND);
  inaWind.init();
  inaWind.setResistorRange(INA226_SHUNT_OHMS, INA226_MAX_AMPS);

  selectMuxChannel(MUX_CHANNEL_EXT_BATTERY);
  inaExtBattery.init();
  inaExtBattery.setResistorRange(INA226_SHUNT_OHMS, INA226_MAX_AMPS);

  selectMuxChannel(MUX_CHANNEL_BOOST_OUTPUT);
  inaBattery.init();
  inaBattery.setResistorRange(INA226_SHUNT_OHMS, INA226_MAX_AMPS);

  selectMuxChannel(MUX_CHANNEL_LOAD1);
  inaLoad1.init();
  inaLoad1.setResistorRange(INA226_SHUNT_OHMS, INA226_MAX_AMPS);

  selectMuxChannel(MUX_CHANNEL_LOAD2);
  inaLoad2.init();
  inaLoad2.setResistorRange(INA226_SHUNT_OHMS, INA226_MAX_AMPS);

  selectMuxChannel(MUX_CHANNEL_LOAD3);
  inaLoad3.init();
  inaLoad3.setResistorRange(INA226_SHUNT_OHMS, INA226_MAX_AMPS);

  selectMuxChannel(MUX_CHANNEL_LOAD4);
  inaLoad4.init();
  inaLoad4.setResistorRange(INA226_SHUNT_OHMS, INA226_MAX_AMPS);

  Serial.println(F("Solar, wind, external battery, boost output, and 4 load INA226 sensors initialized."));
}

// ---------------------------------------------------------------------------
// BLOCK 3: sensors_readSolar()
//
// WHAT: Takes one reading from the solar INA226 and returns it as a
//       PowerReading (bus voltage, current, power).
//
// HOW:  Selects MUX_CHANNEL_SOLAR first, then the INA226_WE library exposes
//       getBusVoltage_V() directly in volts, but getCurrent_mA() and
//       getBusPower() return milliamps/milliwatts -- so we divide each by
//       1000 to keep our whole project working in consistent base units.
// ---------------------------------------------------------------------------

PowerReading sensors_readSolar() {
  selectMuxChannel(MUX_CHANNEL_SOLAR);
  PowerReading reading;
  reading.busVoltage_V = inaSolar.getBusVoltage_V();
  reading.current_A    = inaSolar.getCurrent_mA() / 1000.0;
  reading.power_W      = inaSolar.getBusPower() / 1000.0;
  return reading;
}

// ---------------------------------------------------------------------------
// BLOCK 6: sensors_readBattery() -- the boost-output point, see Sensors.h
// ---------------------------------------------------------------------------

PowerReading sensors_readBattery() {
  selectMuxChannel(MUX_CHANNEL_BOOST_OUTPUT);
  PowerReading reading;
  reading.busVoltage_V = inaBattery.getBusVoltage_V();
  reading.current_A    = inaBattery.getCurrent_mA() / 1000.0;
  reading.power_W      = inaBattery.getBusPower() / 1000.0;
  return reading;
}

// ---------------------------------------------------------------------------
// BLOCK 11: sensors_readWind()
// ---------------------------------------------------------------------------

PowerReading sensors_readWind() {
  selectMuxChannel(MUX_CHANNEL_WIND);
  PowerReading reading;
  reading.busVoltage_V = inaWind.getBusVoltage_V();
  reading.current_A    = inaWind.getCurrent_mA() / 1000.0;
  reading.power_W      = inaWind.getBusPower() / 1000.0;
  return reading;
}

// ---------------------------------------------------------------------------
// BLOCK 15: sensors_readExtBattery()
// ---------------------------------------------------------------------------

PowerReading sensors_readExtBattery() {
  selectMuxChannel(MUX_CHANNEL_EXT_BATTERY);
  PowerReading reading;
  reading.busVoltage_V = inaExtBattery.getBusVoltage_V();
  reading.current_A    = inaExtBattery.getCurrent_mA() / 1000.0;
  reading.power_W      = inaExtBattery.getBusPower() / 1000.0;
  return reading;
}

// ---------------------------------------------------------------------------
// BLOCK 17: sensors_readLoad() -- aggregated across 4 sensors, see Sensors.h
// ---------------------------------------------------------------------------

PowerReading sensors_readLoad() {
  selectMuxChannel(MUX_CHANNEL_LOAD1);
  float v1 = inaLoad1.getBusVoltage_V();
  float i1 = inaLoad1.getCurrent_mA() / 1000.0;
  float p1 = inaLoad1.getBusPower() / 1000.0;

  selectMuxChannel(MUX_CHANNEL_LOAD2);
  float i2 = inaLoad2.getCurrent_mA() / 1000.0;
  float p2 = inaLoad2.getBusPower() / 1000.0;

  selectMuxChannel(MUX_CHANNEL_LOAD3);
  float i3 = inaLoad3.getCurrent_mA() / 1000.0;
  float p3 = inaLoad3.getBusPower() / 1000.0;

  selectMuxChannel(MUX_CHANNEL_LOAD4);
  float i4 = inaLoad4.getCurrent_mA() / 1000.0;
  float p4 = inaLoad4.getBusPower() / 1000.0;

  PowerReading reading;
  reading.busVoltage_V = v1;              // Representative -- all 4 should read the same shared bus voltage
  reading.current_A    = i1 + i2 + i3 + i4;
  reading.power_W      = p1 + p2 + p3 + p4;
  return reading;
}

// ---------------------------------------------------------------------------
// BLOCK 34: individual per-load-channel reads -- see Sensors.h. Same 4
// sensors sensors_readLoad() already reads, just returned one at a time
// instead of summed together.
// ---------------------------------------------------------------------------

PowerReading sensors_readLoad1() {
  selectMuxChannel(MUX_CHANNEL_LOAD1);
  PowerReading reading;
  reading.busVoltage_V = inaLoad1.getBusVoltage_V();
  reading.current_A    = inaLoad1.getCurrent_mA() / 1000.0;
  reading.power_W      = inaLoad1.getBusPower() / 1000.0;
  return reading;
}

PowerReading sensors_readLoad2() {
  selectMuxChannel(MUX_CHANNEL_LOAD2);
  PowerReading reading;
  reading.busVoltage_V = inaLoad2.getBusVoltage_V();
  reading.current_A    = inaLoad2.getCurrent_mA() / 1000.0;
  reading.power_W      = inaLoad2.getBusPower() / 1000.0;
  return reading;
}

PowerReading sensors_readLoad3() {
  selectMuxChannel(MUX_CHANNEL_LOAD3);
  PowerReading reading;
  reading.busVoltage_V = inaLoad3.getBusVoltage_V();
  reading.current_A    = inaLoad3.getCurrent_mA() / 1000.0;
  reading.power_W      = inaLoad3.getBusPower() / 1000.0;
  return reading;
}

PowerReading sensors_readLoad4() {
  selectMuxChannel(MUX_CHANNEL_LOAD4);
  PowerReading reading;
  reading.busVoltage_V = inaLoad4.getBusVoltage_V();
  reading.current_A    = inaLoad4.getCurrent_mA() / 1000.0;
  reading.power_W      = inaLoad4.getBusPower() / 1000.0;
  return reading;
}

// ---------------------------------------------------------------------------
// BLOCK 10: sensors_isBatterySensorConnected()
//
// WHAT: Probes the boost-output sensor's I2C address directly (after
//       selecting its mux channel), without asking it for any data, just
//       to see if a device answers at all.
//
// HOW:  Wire.beginTransmission()/endTransmission() is the raw I2C
//       "is anyone listening at this address?" check -- it sends just the
//       address byte and checks for an ACK. endTransmission() returns 0
//       only if a device acknowledged; any other value means nothing
//       responded (not wired, wrong channel, powered off, etc.).
//
// WHY:  This is deliberately separate from sensors_readBattery(), which
//       always returns SOME numbers whether or not a real sensor is there
//       -- the INA226_WE library doesn't distinguish "sensor missing" from
//       "sensor present and reading near zero." This function is the only
//       way calling code (ChargeController) can tell those two cases apart.
// ---------------------------------------------------------------------------

bool sensors_isBatterySensorConnected() {
  selectMuxChannel(MUX_CHANNEL_BOOST_OUTPUT);
  Wire.beginTransmission(INA226_MUXED_ADDR);
  byte error = Wire.endTransmission();
  return (error == 0);
}

// ---------------------------------------------------------------------------
// BLOCK 33: sensors_isLoadSensorConnected() -- see Sensors.h for why this
// requires ALL 4 individual load sensors to respond, not just one.
// ---------------------------------------------------------------------------

bool sensors_isLoadSensorConnected() {
  uint8_t channels[4] = { MUX_CHANNEL_LOAD1, MUX_CHANNEL_LOAD2, MUX_CHANNEL_LOAD3, MUX_CHANNEL_LOAD4 };

  for (uint8_t i = 0; i < 4; i++) {
    selectMuxChannel(channels[i]);
    Wire.beginTransmission(INA226_MUXED_ADDR);
    if (Wire.endTransmission() != 0) {
      return false;   // Any one missing -- don't trust a partial sum
    }
  }
  return true;
}
