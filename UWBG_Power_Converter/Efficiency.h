#ifndef EFFICIENCY_H
#define EFFICIENCY_H

// ---------------------------------------------------------------------------
// EFFICIENCY MODULE (public interface)
//
// WHAT: Computes the boost converter's power efficiency by comparing
//       estimated input power (solar + wind + external battery) against
//       battery/boost-output power. Returns all three numbers together
//       (input, output, efficiency%) so callers don't have to re-derive
//       them.
//
// HOW:  efficiency_calculate() reads the solar, wind, external battery, and
//       battery sensors itself (via Sensors.h) and does the arithmetic --
//       callers just ask for one EfficiencyReading, the same pattern as
//       PowerReading from the Sensors module.
//
// WHY:  This is a DERIVED metric built from existing sensor readings, not a
//       new sensor or a control decision -- it doesn't belong in
//       Sensors.cpp (which only knows about individual INA226 chips) or
//       ChargeController.cpp (which is about deciding duty cycle, not
//       reporting statistics). Giving it its own small module keeps each
//       piece of the firmware focused on one job.
//
// NOTE: There's no dedicated combined-input sensor in this design -- see
//       Efficiency.cpp's own header comment for why input power is
//       solar + wind + extBattery added together instead of one direct
//       measurement.
// ---------------------------------------------------------------------------

struct EfficiencyReading {
  float inputPower_W;      // Solar + wind + external battery power -- estimated boost converter input
  float outputPower_W;     // Battery/boost-output power
  float efficiencyPercent; // outputPower_W / inputPower_W * 100, or 0 if input is negligible
};

EfficiencyReading efficiency_calculate();

#endif
