// =====================================================================
// Relay_Uno_Test
//
// WHAT: A standalone, throwaway sketch for a stock Arduino UNO. Drives
//       ONE relay channel (wire it to IN1 on the module) directly from
//       a plain digitalWrite() -- no mux, no sensors, no buck/boost
//       code, nothing else that could be wrong.
//
// WHY:  The Giga's D25 channel isn't physically switching when
//       commanded, and it's still unclear whether the fault is (a) the
//       relay module/channel itself, (b) the JD-VCC coil power, or (c)
//       something specific to the Giga's D25 wiring. This sketch
//       removes (c) entirely -- if THIS sketch can't make the relay
//       click either, the problem is in the module or its coil power,
//       not anything Giga-specific. If this sketch DOES make it click,
//       the module/coil power are fine and the problem is isolated to
//       the Giga side (the D25 pin itself, or the wire from D25 to the
//       module's IN pin).
//
// WIRING FOR THIS TEST:
//   - UNO D2   -> relay module IN1
//   - UNO 5V   -> relay module JD-VCC (coil power) -- or whatever
//                 separate coil supply you're using on the real setup;
//                 just make sure it's actually connected, since a
//                 missing JD-VCC is the single most common reason a
//                 relay module's opto-isolator switches internally but
//                 the coil never audibly/physically clicks.
//   - UNO GND  -> relay module GND (both VCC's grounds, if separate)
//   - UNO 5V   -> relay module VCC (logic side) if it needs its own
//                 supply separate from JD-VCC -- check your specific
//                 module's silkscreen/datasheet.
//
// HOW:  Same RELAY_ACTIVE_LOW convention as the main project's
//       Relays.cpp/Config.h (confirmed there: true = LOW turns the
//       relay ON) -- this sketch assumes the same module family, so
//       "ON" here drives D2 LOW.
//
// SAFETY: No real power source involved in this test -- it's purely to
//         confirm the relay module clicks/switches on command. Keep
//         the actual battery/boost-output wiring disconnected from
//         this module while testing with the UNO.
// =====================================================================

#include <Arduino.h>

#define RELAY_PIN           2      // UNO D2 -> relay module IN1
#define RELAY_ACTIVE_LOW    true   // Same convention as the main project -- verify against your module if it doesn't click as expected
#define STATUS_LED_PIN      13     // UNO's onboard LED -- mirrors the COMMANDED state, independent of the relay module's own LED.
                                   // If this LED and the relay module's LED ever disagree, the problem is between D2 and the module
                                   // (wiring, JD-VCC); if they agree but the relay still doesn't click, the problem is the relay/coil itself.

static bool relayClosed = false;   // Tracked here for the heartbeat printout

static void setRelay(bool closed) {
  bool pinShouldBeHigh = RELAY_ACTIVE_LOW ? !closed : closed;
  digitalWrite(RELAY_PIN, pinShouldBeHigh ? HIGH : LOW);
  digitalWrite(STATUS_LED_PIN, closed ? HIGH : LOW);
  relayClosed = closed;
}

void setup() {
  Serial.begin(9600);
  while (!Serial) {
    // wait for the Serial Monitor, same reasoning as every other test sketch here
  }

  pinMode(RELAY_PIN, OUTPUT);
  pinMode(STATUS_LED_PIN, OUTPUT);
  setRelay(false);   // Safe default: start open, same philosophy as every relay in this project

  Serial.println(F("--- Relay_Uno_Test start ---"));
  Serial.println(F("UNO D2 -> relay module IN1. Onboard LED (D13) mirrors the COMMANDED state."));
  Serial.println(F("Relay forced OPEN at boot."));
  Serial.println();
  Serial.println(F("Commands:"));
  Serial.println(F("  ON      -- close the relay (listen/watch for the click + module LED)"));
  Serial.println(F("  OFF     -- open the relay"));
  Serial.println(F("  TOGGLE  -- flip whatever state it's currently in"));
}

void loop() {
  if (Serial.available() > 0) {
    String input = Serial.readStringUntil('\n');
    input.trim();

    if (input.equalsIgnoreCase("on")) {
      setRelay(true);
      Serial.println(F(">>> RELAY ON -- did it click? Does the module's own LED light up? <<<"));
    } else if (input.equalsIgnoreCase("off")) {
      setRelay(false);
      Serial.println(F(">>> RELAY OFF -- did it click back? <<<"));
    } else if (input.equalsIgnoreCase("toggle")) {
      setRelay(!relayClosed);
      Serial.print(F(">>> RELAY "));
      Serial.print(relayClosed ? F("ON") : F("OFF"));
      Serial.println(F(" <<<"));
    } else if (input.length() > 0) {
      Serial.println(F("Unknown command. Type ON, OFF, or TOGGLE."));
    }
  }

  static unsigned long lastHeartbeat = 0;
  if (millis() - lastHeartbeat >= 2000) {
    lastHeartbeat = millis();
    Serial.print(F("heartbeat | commanded: "));
    Serial.println(relayClosed ? F("ON") : F("OFF"));
  }
}
