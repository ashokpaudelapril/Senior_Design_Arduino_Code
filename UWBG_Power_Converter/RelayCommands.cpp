#include <Arduino.h>
#include "RelayCommands.h"
#include "LoadControl.h"
#include "Relays.h"
#include "ChargeController.h"   // chargeController_remoteStop()/remoteResume()/isRemoteStopped()/clearFault() -- same Serial-command-style control as the relays below, for the boot-time safeguard in the .ino
#include "BuckController.h"     // buckController_clearFault() -- see RESET FAULT below

struct RelayCommandInfo {
  const char* name;
  RelayId     relay;
};

// Same 8 operator relays as Display.cpp's RELAY_BUTTON_COUNT and
// WebDashboard.cpp's /toggle bound -- RELAY_BOOST_OUTPUT is deliberately
// left out, same reasoning as both of those.
static const RelayCommandInfo relayCommands[] = {
  { "SOLAR",         RELAY_SOLAR },
  { "WIND",          RELAY_WIND },
  { "LOAD_DC",       RELAY_LOAD_DATACENTER },
  { "LOAD_EV",       RELAY_LOAD_EV },
  { "LOAD_LED",      RELAY_LOAD_LED_LAMP },
  { "LOAD_OTHER",    RELAY_LOAD_OTHER },
  { "EXT_BATT_SRC",  RELAY_EXT_BATTERY_SOURCE },
  { "EXT_BATT_WIND", RELAY_EXT_BATTERY_WINDMOTOR },
};
static const int RELAY_COMMAND_COUNT = sizeof(relayCommands) / sizeof(relayCommands[0]);

static void printList() {
  Serial.println(F("Relays (name, desired, actual):"));
  for (int i = 0; i < RELAY_COMMAND_COUNT; i++) {
    RelayId relay = relayCommands[i].relay;
    Serial.print(F("  "));
    Serial.print(relayCommands[i].name);
    Serial.print(F("  desired="));
    Serial.print(loadControl_getDesired(relay) ? F("ON") : F("OFF"));
    Serial.print(F("  actual="));
    Serial.println(loadControl_getActual(relay) ? F("ON") : F("OFF"));
  }
  Serial.println(F("(actual can differ from desired for the 4 load relays -- see LoadControl.h's power-available veto)"));
}

static void printHelp() {
  Serial.println(F("Relay commands:"));
  Serial.println(F("  LIST                  -- print every relay's desired/actual state"));
  Serial.println(F("  <NAME> ON             -- e.g. LOAD_EV ON"));
  Serial.println(F("  <NAME> OFF"));
  Serial.println(F("  ALL ON / ALL OFF      -- every relay at once"));
  Serial.println(F("  Names: SOLAR, WIND, LOAD_DC, LOAD_EV, LOAD_LED, LOAD_OTHER, EXT_BATT_SRC, EXT_BATT_WIND"));
  Serial.println(F("  (RELAY_BOOST_OUTPUT/D25 is not reachable here -- ChargeController manages it automatically)"));
  Serial.println(F("Charging commands (same Stop/Resume the web dashboard exposes):"));
  Serial.println(F("  STOP CHARGING         -- pause charging; forces boost duty to 0% and opens D25 immediately"));
  Serial.println(F("  RESUME CHARGING       -- let ChargeController run normally again (closes D25 once it's actively charging)"));
  Serial.println(F("  RESET FAULT           -- clear a latched boost/buck fault (does NOT resume charging -- still requires a separate RESUME CHARGING afterward). Only type this after physically checking the hardware."));
}

void relayCommands_update() {
  if (Serial.available() <= 0) return;

  String input = Serial.readStringUntil('\n');
  input.trim();
  if (input.length() == 0) return;

  if (input.equalsIgnoreCase("list")) {
    printList();
    return;
  }

  if (input.equalsIgnoreCase("help")) {
    printHelp();
    return;
  }

  if (input.equalsIgnoreCase("all on")) {
    for (int i = 0; i < RELAY_COMMAND_COUNT; i++) loadControl_setDesired(relayCommands[i].relay, true);
    Serial.println(F(">>> All 8 operator relays set to desired ON. <<<"));
    return;
  }

  if (input.equalsIgnoreCase("all off")) {
    for (int i = 0; i < RELAY_COMMAND_COUNT; i++) loadControl_setDesired(relayCommands[i].relay, false);
    Serial.println(F(">>> All 8 operator relays set to desired OFF. <<<"));
    return;
  }

  if (input.equalsIgnoreCase("stop charging")) {
    chargeController_remoteStop();
    return;   // chargeController_remoteStop() already prints its own confirmation
  }

  if (input.equalsIgnoreCase("resume charging")) {
    chargeController_remoteResume();
    return;   // chargeController_remoteResume() already prints its own confirmation
  }

  if (input.equalsIgnoreCase("reset fault")) {
    // Typing this over Serial already implies physical presence at the
    // board (unlike the website's Reset button, which needs its own
    // confirmation dialog -- see WebApi.cpp's /api/reset) -- no further
    // confirmation step here, same as every other command in this file.
    chargeController_clearFault();   // Already prints its own confirmation, and forces remoteStopped=true
    buckController_clearFault();
    return;
  }

  int spaceIndex = input.indexOf(' ');
  if (spaceIndex < 0) {
    Serial.println(F("Unknown command. Type HELP for the list of commands."));
    return;
  }

  String name = input.substring(0, spaceIndex);
  String action = input.substring(spaceIndex + 1);
  name.trim();
  action.trim();

  for (int i = 0; i < RELAY_COMMAND_COUNT; i++) {
    if (name.equalsIgnoreCase(relayCommands[i].name)) {
      if (action.equalsIgnoreCase("on")) {
        loadControl_setDesired(relayCommands[i].relay, true);
        Serial.print(F(">>> "));
        Serial.print(relayCommands[i].name);
        Serial.println(F(" desired ON. <<<"));
      } else if (action.equalsIgnoreCase("off")) {
        loadControl_setDesired(relayCommands[i].relay, false);
        Serial.print(F(">>> "));
        Serial.print(relayCommands[i].name);
        Serial.println(F(" desired OFF. <<<"));
      } else {
        Serial.println(F("Expected ON or OFF after the relay name."));
      }
      return;
    }
  }

  Serial.print(F("Unknown relay name: "));
  Serial.println(name);
  Serial.println(F("Type HELP to see valid names."));
}
