#ifndef RELAY_COMMANDS_H
#define RELAY_COMMANDS_H

// ---------------------------------------------------------------------------
// RELAY COMMANDS: typed Serial control over the 8 operator relays, for bench
// bring-up without the touchscreen or web dashboard connected.
//
// WHAT: LIST / "<NAME> ON" / "<NAME> OFF" over Serial, for the same 8
//       operator-controlled relays the touchscreen's Relays tab and the web
//       dashboard's /toggle endpoint already expose (solar, wind, the 4 load
//       relays, the 2 external-battery relays). RELAY_BOOST_OUTPUT (D25) is
//       deliberately NOT reachable here -- same safety reasoning as
//       Display.cpp's RELAY_BUTTON_COUNT and WebDashboard.cpp's /toggle
//       bound: it's exclusively managed by ChargeController.
//
// HOW:  Goes through LoadControl.cpp's loadControl_setDesired(), the exact
//       same entry point the touchscreen and web dashboard already use --
//       this is a third way to set operator intent, not a bypass of the
//       power-available veto the 4 load relays still get from
//       loadControl_update().
//
// WHY:  Running the full combined boost+buck system on the bench needs a
//       way to drive the relays before the display/touch/web dashboard are
//       trusted or even connected -- same motivation as
//       Buck_Converter_Giga_Test.ino's CONNECTBATTERY/CONNECTLOADS commands,
//       just covering the full relay set in the real firmware instead of an
//       isolated test sketch.
// ---------------------------------------------------------------------------

void relayCommands_update();   // Call once per loop() pass -- cheap, returns immediately if nothing was typed

#endif
