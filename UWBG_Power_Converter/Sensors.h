#ifndef SENSORS_H
#define SENSORS_H

// ---------------------------------------------------------------------------
// SENSORS MODULE (public interface)
//
// WHAT: The functions other modules are allowed to call to work with the
//       power-monitoring sensors: solar, wind, external battery, boost
//       output (the point ChargeController regulates against), and the
//       load bus (aggregated from 4 individual per-demo-load sensors).
//       All 8 physical INA226s sit behind a TCA9548A I2C multiplexer --
//       see Config.h.
//
// HOW:  sensors_init() brings up I2C and calibrates each sensor -- call it
//       once from setup(). Other modules only see these function
//       signatures, not the INA226_WE objects or the mux channel-select
//       mechanics themselves (those live in Sensors.cpp).
//
// WHY:  Hiding the sensor objects behind functions means the boost-converter
//       control loop and the display code can ask "what's the solar power
//       right now?" without knowing anything about I2C addresses, the mux,
//       or the INA226 library. If sensor hardware changes again, only
//       Sensors.cpp needs to change -- nothing else in the project does.
// ---------------------------------------------------------------------------

void sensors_init();

// ---------------------------------------------------------------------------
// BLOCK 3: reading a sensor
//
// WHAT: A struct bundling the three values one INA226 reading gives us
//       (bus voltage, current, power).
//
// HOW:  Each read function (sensors_readSolar(), sensors_readBattery(), ...)
//       takes one I2C snapshot from its sensor and returns all three
//       numbers together in a PowerReading.
//
// WHY:  A struct return keeps the three numbers from one sensor together as
//       a single reading, instead of three separate global variables (which
//       risks mixing values from different points in time) or the caller
//       juggling three separate function calls. Naming it generically
//       (PowerReading, not SolarReading) lets every sensor share the same
//       struct instead of a near-identical one per sensor.
// ---------------------------------------------------------------------------

struct PowerReading {
  float busVoltage_V;   // Bus voltage at this sensor's location, in volts
  float current_A;      // Current through this sensor's shunt, in amps
  float power_W;        // Power at this sensor's location, in watts
};

PowerReading sensors_readSolar();

// ---------------------------------------------------------------------------
// BLOCK 6: reading the boost-output ("battery") sensor
//
// WHAT: sensors_readBattery() takes a reading from the boost converter's
//       output -- the point feeding the battery. Same physical point and
//       function name as always; it's now reached through the mux
//       (MUX_CHANNEL_BOOST_OUTPUT) instead of a direct address.
//
// WHY:  This is what the CC/CV charging algorithm (ChargeController) regulates
//       against -- it needs the actual voltage/current reaching the battery,
//       not the solar array's output.
// ---------------------------------------------------------------------------

PowerReading sensors_readBattery();

// ---------------------------------------------------------------------------
// BLOCK 11: reading the wind branch sensor
//
// WHAT: sensors_readWind() takes a reading from the wind branch sensor.
//
// WHY:  Lets us monitor the wind generation path independently -- the
//       block diagram's wind system target is ~2-5W combined, and this is
//       how we'd actually measure it.
// ---------------------------------------------------------------------------

PowerReading sensors_readWind();

// ---------------------------------------------------------------------------
// BLOCK 15: reading the external battery sensor
//
// WHAT: sensors_readExtBattery() takes a reading from the external
//       battery's own sensor -- the source that can either feed the
//       common bus directly (RELAY_EXT_BATTERY_SOURCE) or power the
//       wind-drive motor (RELAY_EXT_BATTERY_WINDMOTOR). A distinct
//       measurement point from the boost-output/battery sensor above.
// ---------------------------------------------------------------------------

PowerReading sensors_readExtBattery();

// ---------------------------------------------------------------------------
// BLOCK 17: reading the load bus -- aggregated from 4 sensors behind the mux
//
// WHAT: sensors_readLoad() returns ONE PowerReading representing the whole
//       load bus: current is the SUM across all 4 individual demo-load
//       sensors (data center, EV, LED lamp, other), voltage is read from
//       the first of them (they should all read the same shared bus
//       voltage), and power is the sum of each load's own power. This
//       keeps BuckController.cpp's CV-with-ceiling logic unchanged -- it
//       still just asks for one load reading, same as when there was only
//       one physical load sensor.
//
// HOW:  Internally selects MUX_CHANNEL_LOAD1 through LOAD4 in turn and
//       reads each one -- there's no way to read multiple mux channels
//       "at once," so this is 4 sequential I2C round-trips per call.
// ---------------------------------------------------------------------------

PowerReading sensors_readLoad();

// ---------------------------------------------------------------------------
// BLOCK 34: reading one individual load channel, instead of the aggregate
//
// WHAT: The same 4 physical sensors sensors_readLoad() already reads and
//       sums together, exposed individually -- for a display/dashboard
//       that wants to show "Load 1: 0.25A" rather than just one combined
//       bus-wide number.
//
// WHY A SEPARATE SET OF FUNCTIONS, NOT A PARAMETERIZED sensors_readLoad(int):
//       BuckController.cpp's control loop is built around one aggregate
//       reading and shouldn't change -- these are purely additive, for
//       callers that specifically want the per-load breakdown.
// ---------------------------------------------------------------------------

PowerReading sensors_readLoad1();   // Data center demo load
PowerReading sensors_readLoad2();   // EV charging demo load
PowerReading sensors_readLoad3();   // LED lamp demo load
PowerReading sensors_readLoad4();   // Other demo load -- not physically wired to a relay channel yet, but the sensor channel still exists

// ---------------------------------------------------------------------------
// BLOCK 10: sensor presence check
//
// WHAT: Checks whether the boost-output/battery sensor is actually
//       responding on the I2C bus right now, without reading its data.
//
// WHY:  sensors_readBattery() has no way to tell "no sensor here" apart
//       from "sensor here, reporting near-zero" -- both can come back
//       looking like 0V/0A. The CC/CV control loop (ChargeController) needs
//       to know the difference: a missing/disconnected sensor means it's
//       flying blind and should shut the output off, not keep ramping duty
//       cycle based on a reading that isn't real.
// ---------------------------------------------------------------------------

bool sensors_isBatterySensorConnected();

// ---------------------------------------------------------------------------
// BLOCK 33: load bus presence check -- same reasoning as
// sensors_isBatterySensorConnected() above, for BuckController to use
// against sensors_readLoad(). Reports true only if ALL 4 individual load
// sensors respond -- same conservative "don't trust partial data" philosophy
// used everywhere else in this project, not just the majority of them.
// ---------------------------------------------------------------------------

bool sensors_isLoadSensorConnected();

#endif
