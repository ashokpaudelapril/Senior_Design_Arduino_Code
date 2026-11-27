// ---------------------------------------------------------------------------
// EFFICIENCY MODULE (implementation)
//
// WHAT: Implements efficiency_calculate() as described in Efficiency.h.
//
// HOW:  Sums solar + wind + external battery readings for input power and
//       takes one reading from the battery/boost-output sensor for output
//       power, then divides -- guarded against the near-zero-input case
//       described in Config.h's EFFICIENCY_MIN_INPUT_POWER_W comment.
//
// WHY EXTERNAL BATTERY COUNTS AS INPUT TOO (added 2026-11-24, at the
//       user's explicit request): RELAY_EXT_BATTERY_SOURCE feeds the
//       external battery into the SAME common bus solar and wind feed --
//       it's a third source into the boost converter's input side, not a
//       separate path. Leaving it out meant this metric read 0% during
//       exactly the bench setup the team has been using most (external
//       battery providing real power while solar/wind sit at 0A) --
//       technically correct under the old solar+wind-only definition,
//       but not useful for what was actually being tested.
//
// WHY NO DEDICATED "COMBINED INPUT" SENSOR IN THIS DESIGN: the common DC
//       bus sensor that used to serve this purpose was dropped when the
//       sensor plan moved to 8 points behind the mux -- all three
//       sources combine at a physical node the firmware has no sensor
//       for, so adding their three individually-measured readings is the
//       best available estimate of input power. This will slightly
//       undercount versus a true combined measurement (it won't capture
//       any loss between the three sensors and that combining node), but
//       it's the same actual power either way, just measured in three
//       pieces instead of one.
// ---------------------------------------------------------------------------

#include "Efficiency.h"
#include "Sensors.h"
#include "Config.h"

EfficiencyReading efficiency_calculate() {
  PowerReading solar      = sensors_readSolar();        // Snapshot of the solar branch
  PowerReading wind       = sensors_readWind();         // Snapshot of the wind branch
  PowerReading extBattery = sensors_readExtBattery();   // Snapshot of the external battery branch
  PowerReading battery    = sensors_readBattery();      // Snapshot of boost output

  EfficiencyReading result;
  result.inputPower_W  = solar.power_W + wind.power_W + extBattery.power_W;   // Estimated power entering the boost converter -- see WHY above
  result.outputPower_W = battery.power_W;     // Power actually reaching the battery

  if (result.inputPower_W < EFFICIENCY_MIN_INPUT_POWER_W) {
    result.efficiencyPercent = 0.0;   // Input too small to divide by meaningfully -- report 0 instead of noise
  } else {
    result.efficiencyPercent = (result.outputPower_W / result.inputPower_W) * 100.0;   // Standard efficiency ratio
  }

  return result;   // Hand all three numbers back together
}
