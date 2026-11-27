#include <Arduino.h>     // WHAT: not strictly needed for anything in here, but every module includes it for consistency/future-proofing.
#include "LoadControl.h" // WHAT: this module's own public interface.
#include "Relays.h"      // WHAT: RelayId, relays_setState(), relays_getState() -- the mechanism this module drives.
#include "Sensors.h"     // WHAT: sensors_readBattery() -- the real sensor the power-available check reads.
#include "Config.h"       // WHAT: LOAD_ENABLE_MIN_BATTERY_POWER_W.
#include "ChargeController.h"   // WHAT: chargeController_isFaulted() -- see the fault-shutdown check in loadControl_update()
#include "BuckController.h"     // WHAT: buckController_isFaulted() -- same reasoning, for a buck-side fault

// ---------------------------------------------------------------------------
// BLOCK 1: operator intent
//
// WHAT: What the operator last asked for, per relay, via the touchscreen.
// HOW:  A plain bool array, indexed the same way as Relays.cpp's own
//       arrays (RELAY_SOLAR = 0, RELAY_WIND = 1, etc.).
// WHY:  This has to be stored SEPARATELY from Relays.cpp's energized
//       state, specifically because they're allowed to disagree for the
//       4 load relays -- an operator can ask for the data center load to
//       be on, and it can sit there NOT actually energized (desired=true,
//       actual=false) until enough power is available. If we only stored
//       one state per relay, there'd be nowhere to remember "the operator
//       still wants this on" while it's being held off.
// ---------------------------------------------------------------------------
static bool desiredState[RELAY_COUNT] = { false, false, false, false, false, false };

void loadControl_init() {
  for (int i = 0; i < RELAY_COUNT; i++) {
    desiredState[i] = false;   // Nobody has asked for anything yet -- matches relays_init()'s own all-OFF startup state
  }
}

void loadControl_setDesired(RelayId relay, bool desiredOn) {
  if (relay < 0 || relay >= RELAY_COUNT) return;   // bad index -- ignore rather than write out of bounds
  desiredState[relay] = desiredOn;                  // just records intent -- loadControl_update() decides what actually happens
}

bool loadControl_getDesired(RelayId relay) {
  if (relay < 0 || relay >= RELAY_COUNT) return false;
  return desiredState[relay];
}

bool loadControl_getActual(RelayId relay) {
  // WHAT: proxies straight to Relays.cpp's own tracked state.
  // WHY:  Relays.cpp already remembers exactly this (see relays_getState()
  //       in Relays.cpp) -- no reason to track a second, possibly-stale
  //       copy of the same information here.
  return relays_getState(relay);
}

// ---------------------------------------------------------------------------
// BLOCK 2: loadControl_update()
//
// WHAT: The actual policy decision, run every loop() pass. For
//       RELAY_SOLAR and RELAY_WIND, actual always matches desired
//       directly -- there's no automatic override for those two. For the
//       4 load relays, actual = desired AND "enough power is available".
//
// HOW:  Reads the battery sensor once per call (not once per relay --
//       the same power reading applies to all 4 load relays equally,
//       since this is a single shared threshold, not a per-load one).
//
// WHY:  This is the ONE place that knows the load relays have an
//       automatic veto and the solar/wind relays don't -- see LoadControl.h.
//       Running it every loop() pass (rather than on its own timer) is
//       safe because it's cheap: one sensor read already being done
//       elsewhere in loop() anyway, a handful of comparisons, and
//       digitalWrite() calls that only actually toggle a pin when the
//       commanded state changes (Relays.cpp doesn't skip redundant writes,
//       but digitalWrite() itself is fast enough that this isn't a
//       concern at loop() speed).
// ---------------------------------------------------------------------------
void loadControl_update() {
  // ---------------------------------------------------------------------
  // UPDATED 2026-11-24: fault shutdown -- ALL 8 operator relays, at the
  // user's explicit request. Added after noticing that only
  // RELAY_BOOST_OUTPUT (D25, see ChargeController.cpp) was ever tied to
  // a fault -- every other relay here was driven purely by operator
  // intent (plus the power-available veto for loads), so a hard-limit
  // fault on EITHER controller left solar/wind/external-battery/loads
  // sitting in whatever state the operator last set them to, with
  // nothing shutting them off automatically.
  //
  // WHY NOT JUST CLEAR desiredState[] HERE: this deliberately only
  // overrides what gets WRITTEN to the relays while faulted -- it does
  // NOT touch desiredState[] itself. That means operator intent survives
  // a fault exactly like chargeController_remoteStop()'s own fault path
  // already does for D25: once the fault is cleared (a physical reset --
  // faults never clear themselves, see ChargeController.h/BuckController.h),
  // every relay picks back up from whatever the operator had actually
  // asked for, instead of forcing a second re-enable step on top of the
  // reset itself.
  //
  // WHY NOT A DEDICATED BUCK-OUTPUT RELAY TOO: a buck fault has no relay
  // of its own -- buckController_checkHardLimits() already forces buck
  // duty to 0% directly, same as it always has, which is treated as
  // sufficient (a deliberate choice, not an oversight -- adding one would
  // be a hardware change, not just firmware).
  // ---------------------------------------------------------------------
  if (chargeController_isFaulted() || buckController_isFaulted()) {
    // Bounded at RELAY_BOOST_OUTPUT, not RELAY_COUNT -- same "operator
    // relays" bound used everywhere else (WebApi.cpp's /api/relay/all,
    // RelayCommands.cpp's ALL ON/OFF). D25 itself is NOT touched here --
    // it stays exclusively ChargeController's to manage (see the .ino's
    // own comment in loadControl_init()'s call site), and it's already
    // forced open by chargeController_checkHardLimits() independently.
    for (int i = 0; i < RELAY_BOOST_OUTPUT; i++) {
      relays_setState((RelayId)i, false);
    }
    return;
  }

  // ---------------------------------------------------------------------
  // UPDATED 2026-11-24: if the operator has every one of the 8 relays
  // desired OFF, nothing is or can be connected anywhere -- no source
  // feeding the common bus, no load on the buck output. Letting the
  // boost/buck control loops keep running at that point just means duty
  // cycle chasing whatever floating/disconnected reading shows up on a
  // genuinely unconnected node, for no real purpose -- the exact failure
  // mode buckController_resetDuty() already exists to guard against (see
  // BuckController.h). Calling chargeController_remoteStop() here reuses
  // that existing machinery instead of adding a second way to zero duty:
  // it opens D25 and zeroes boost duty directly, and the main .ino's own
  // loop() already zeroes buck duty too, every pass charging is stopped
  // or faulted.
  //
  // DELIBERATELY ONE-DIRECTIONAL: this only ever calls remoteStop(), NEVER
  // remoteResume(). Turning any single relay back on must never by itself
  // resume charging -- that stays an explicit operator action (the
  // dashboard's Resume button / RESUME CHARGING), exactly like every
  // other remote-stop path in this project. Without that asymmetry, this
  // would fight an operator who deliberately hit Stop for an unrelated
  // reason the moment any relay happened to be on.
  //
  // Checks desiredState[] (operator INTENT), not the actual/energized
  // state -- a load relay can be desired=true but actual=false purely
  // because of the power-available veto below; that's still a real
  // "the operator wants this on," not an all-off condition.
  //
  // EDGE-TRIGGERED, NOT LEVEL-TRIGGERED -- CRITICAL: this only fires on
  // the TRANSITION from "something was on" to "now nothing is," via
  // wasAnyRelayDesired, NOT just whenever nothing happens to be on right
  // now. A level-triggered version (just "if nothing is on and not
  // already stopped, stop") has a real bug: an operator who clicks
  // Resume BEFORE turning anything back on (a completely normal
  // sequence) would see their own Resume silently undone on the very
  // next loop() pass, since at that instant nothing is on yet and
  // remoteStopped has just become false -- the Resume button would look
  // broken, flipping straight back to "STOPPED" with no visible cause.
  // Tracking the previous pass's state and only acting on a true->false
  // transition avoids that: resuming with nothing on yet is correctly
  // seen as "no transition happened" (it was already false, still is),
  // not re-triggered as a fresh stop.
  // ---------------------------------------------------------------------
  static bool wasAnyRelayDesired = false;   // Matches the real all-off state at boot (loadControl_init() zeroes desiredState[])
  bool anyRelayDesired = false;
  for (int i = 0; i < RELAY_BOOST_OUTPUT; i++) {
    if (desiredState[i]) {
      anyRelayDesired = true;
      break;
    }
  }
  if (wasAnyRelayDesired && !anyRelayDesired && !chargeController_isRemoteStopped()) {
    chargeController_remoteStop();
  }
  wasAnyRelayDesired = anyRelayDesired;

  // Solar, wind, and the 2 external-battery relays: no automatic
  // override. What the operator asked for is exactly what gets
  // energized -- these are sources/drive circuits, not loads being
  // shed, so LOAD_ENABLE_MIN_BATTERY_POWER_W doesn't apply to them.
  relays_setState(RELAY_SOLAR, desiredState[RELAY_SOLAR]);
  relays_setState(RELAY_WIND, desiredState[RELAY_WIND]);
  relays_setState(RELAY_EXT_BATTERY_SOURCE, desiredState[RELAY_EXT_BATTERY_SOURCE]);
  relays_setState(RELAY_EXT_BATTERY_WINDMOTOR, desiredState[RELAY_EXT_BATTERY_WINDMOTOR]);

  // The 4 load relays: desired AND "enough power available" -- read the
  // battery/charge-output sensor once, reuse the result for all 4.
  float batteryPower_W = sensors_readBattery().power_W;
  bool powerAvailable = (batteryPower_W >= LOAD_ENABLE_MIN_BATTERY_POWER_W);

  relays_setState(RELAY_LOAD_DATACENTER, desiredState[RELAY_LOAD_DATACENTER] && powerAvailable);
  relays_setState(RELAY_LOAD_EV,         desiredState[RELAY_LOAD_EV]         && powerAvailable);
  relays_setState(RELAY_LOAD_LED_LAMP,   desiredState[RELAY_LOAD_LED_LAMP]   && powerAvailable);
  relays_setState(RELAY_LOAD_OTHER,      desiredState[RELAY_LOAD_OTHER]      && powerAvailable);
}
