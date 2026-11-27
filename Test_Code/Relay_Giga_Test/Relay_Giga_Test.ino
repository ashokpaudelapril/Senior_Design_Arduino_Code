// =====================================================================
// Relay_Giga_Test
//
// WHAT: A standalone sketch for the actual Giga R1 WiFi board that
//       drives ALL 9 relay pins directly -- same pin numbers as the
//       real project (Config.h), same RELAY_ACTIVE_LOW convention, but
//       NOTHING else: no mux, no sensors, no buck/boost PWM, no
//       display. Just plain digitalWrite() per relay, one at a time,
//       by name.
//
// WHY THIS EXISTS: the UNO test (Relay_Uno_Test.ino) already proved the
//       relay module itself and its channels click fine when driven
//       directly. This sketch exists to test the OTHER half: does the
//       GIGA's own D25 (and D22/D23/D24/D26/D27) pin actually reach the
//       module at all. It isolates that question from everything else
//       in the real firmware (mux timing, sensor reads, PWM, etc.) that
//       could otherwise be a distraction while debugging a relay.
//
// IMPORTANT -- TWO DIFFERENT PHYSICAL HEADERS ON THIS BOARD:
//       Per Arduino's official GIGA R1 WiFi pinout (SKU ABX00063):
//         - D4, D5, D12, D20, D21 live on the MAIN Uno-shield-compatible
//           header (the familiar one).
//         - D22, D23, D24, D25, D26, D27 live on a SEPARATE, second
//           header -- the GIGA is "Mega form-factor," so it has the
//           same extra extended-digital header a Mega2560 has, on a
//           different part of the board from the main header. These
//           pins map to completely different STM32 pins internally
//           (D25 = PJ0, not anywhere near D20/D21's PB11/PH4) and have
//           NOTHING to do with the main header's physical location.
//       If a relay on the extended header doesn't respond, the single
//       most likely explanation is a wire landing on the wrong header
//       entirely, or miscounted along it -- not a code bug. This sketch
//       prints which header each relay is on every time it lists them,
//       so that's always in front of you while testing.
//
// HOW:  Type LIST to print every relay with its pin/header. Type a
//       relay's name followed by ON or OFF (e.g. "BOOST_OUT ON") to
//       drive it directly. All 9 relays forced OFF/open at boot, same
//       safe-default philosophy as relays_init() in the real firmware.
//
// SAFETY: No real power source involved -- this is purely to confirm
//         each relay channel clicks/switches on command from the Giga
//         itself. Keep the actual battery/solar/wind/load wiring
//         disconnected from the relay module while running this.
// =====================================================================

#include <Arduino.h>

#define RELAY_ACTIVE_LOW true   // Same convention as the real project's Config.h -- verify against your module if nothing clicks as expected

struct RelayInfo {
  const char* name;
  uint8_t     pin;
  const char* channel;  // Confirmed physical module channel -- see below
  const char* header;   // Just informational -- printed on LIST and on every ON/OFF, so the physical-location reminder is always visible
};

// Same 9 relays, same pin numbers, same order as RelayId in the real
// project's Relays.h -- just renamed to short typeable names here.
// Channel numbers confirmed by the user's actual physical wiring
// (NOT relayPins[] order -- those don't match on this board):
//   IN1=SOLAR  IN2=WIND  IN3=EXT_BATT_SRC  IN4=BOOST_OUT
//   IN5=LOAD_DC  IN6=LOAD_EV  IN7=LOAD_LED  IN8=EXT_BATT_WIND
static RelayInfo relays[] = {
  { "SOLAR",         4,  "IN1", "MAIN header"     },
  { "WIND",          5,  "IN2", "MAIN header"     },
  { "LOAD_DC",       12, "IN5", "MAIN header"     },
  { "LOAD_EV",       22, "IN6", "EXTENDED header" },
  { "LOAD_LED",      23, "IN7", "EXTENDED header" },
  { "LOAD_OTHER",    24, "--",  "EXTENDED header -- not physically wired to a channel yet" },
  { "BOOST_OUT",     25, "IN4", "EXTENDED header -- this is the battery/boost-output disconnect relay. IN4 already confirmed to click fine when driven directly from the UNO test -- so if this doesn't click from here, suspect the D25-to-IN4 wire/ground, not the module." },
  { "EXT_BATT_SRC",  26, "IN3", "EXTENDED header" },
  { "EXT_BATT_WIND", 27, "IN8", "EXTENDED header" },
};
static const int RELAY_TEST_COUNT = sizeof(relays) / sizeof(relays[0]);

static void setRelay(int index, bool closed) {
  bool pinShouldBeHigh = RELAY_ACTIVE_LOW ? !closed : closed;
  digitalWrite(relays[index].pin, pinShouldBeHigh ? HIGH : LOW);
  Serial.print(F(">>> "));
  Serial.print(relays[index].name);
  Serial.print(F(" (D"));
  Serial.print(relays[index].pin);
  Serial.print(F(", "));
  Serial.print(relays[index].channel);
  Serial.print(F(", "));
  Serial.print(relays[index].header);
  Serial.print(F(") -- commanded "));
  Serial.print(closed ? F("CLOSED") : F("OPEN"));
  Serial.println(F(". Did it click? Does the module's LED for that channel respond? <<<"));
}

static void printList() {
  Serial.println(F("Relays (name, pin, module channel, header):"));
  for (int i = 0; i < RELAY_TEST_COUNT; i++) {
    Serial.print(F("  "));
    Serial.print(relays[i].name);
    Serial.print(F("  ->  D"));
    Serial.print(relays[i].pin);
    Serial.print(F("  ("));
    Serial.print(relays[i].channel);
    Serial.print(F(", "));
    Serial.print(relays[i].header);
    Serial.println(F(")"));
  }
}

void setup() {
  Serial.begin(9600);
  while (!Serial) {
    // wait for the Serial Monitor, same reasoning as every other test sketch here
  }

  for (int i = 0; i < RELAY_TEST_COUNT; i++) {
    pinMode(relays[i].pin, OUTPUT);
    bool pinShouldBeHigh = RELAY_ACTIVE_LOW ? true : false;   // "true" here means OPEN (de-energized) -- see setRelay()'s inversion
    digitalWrite(relays[i].pin, pinShouldBeHigh ? HIGH : LOW);
  }

  Serial.println(F("--- Relay_Giga_Test start ---"));
  Serial.println(F("All 9 relays forced OPEN at boot."));
  Serial.println();
  printList();
  Serial.println();
  Serial.println(F("Commands:"));
  Serial.println(F("  LIST                  -- print the table above again"));
  Serial.println(F("  <NAME> ON             -- close that relay (e.g. BOOST_OUT ON)"));
  Serial.println(F("  <NAME> OFF            -- open that relay"));
  Serial.println(F("  ALL ON                -- close every relay"));
  Serial.println(F("  ALL OFF               -- open every relay"));
}

void loop() {
  if (Serial.available() <= 0) return;

  String input = Serial.readStringUntil('\n');
  input.trim();
  if (input.length() == 0) return;

  if (input.equalsIgnoreCase("list")) {
    printList();
    return;
  }

  if (input.equalsIgnoreCase("all on")) {
    for (int i = 0; i < RELAY_TEST_COUNT; i++) setRelay(i, true);
    return;
  }

  if (input.equalsIgnoreCase("all off")) {
    for (int i = 0; i < RELAY_TEST_COUNT; i++) setRelay(i, false);
    return;
  }

  int spaceIndex = input.indexOf(' ');
  if (spaceIndex < 0) {
    Serial.println(F("Unknown command. Type LIST, or '<NAME> ON' / '<NAME> OFF'."));
    return;
  }

  String name = input.substring(0, spaceIndex);
  String action = input.substring(spaceIndex + 1);
  name.trim();
  action.trim();

  for (int i = 0; i < RELAY_TEST_COUNT; i++) {
    if (name.equalsIgnoreCase(relays[i].name)) {
      if (action.equalsIgnoreCase("on")) {
        setRelay(i, true);
      } else if (action.equalsIgnoreCase("off")) {
        setRelay(i, false);
      } else {
        Serial.println(F("Expected ON or OFF after the relay name."));
      }
      return;
    }
  }

  Serial.print(F("Unknown relay name: "));
  Serial.println(name);
  Serial.println(F("Type LIST to see valid names."));
}
