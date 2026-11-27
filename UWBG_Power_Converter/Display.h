#ifndef DISPLAY_H
#define DISPLAY_H

// ---------------------------------------------------------------------------
// DISPLAY MODULE (public interface)
//
// WHAT: A 2-level status screen on the Hosyond 3.5" ST7796U panel.
//       UPDATED 2026-11-24 -- the board now boots to a HOME screen: 4 big
//       buttons, STOP / START / MEASUREMENT / CONTROL, no tab bar.
//       STOP forces every operator relay open and stops charging; START
//       forces every operator relay closed (subject to LoadControl's own
//       power-available veto, same as any other relay command) and
//       resumes charging -- the single most-reachable "stop/start
//       everything" controls on the panel, by design.
//       MEASUREMENT and CONTROL each lead into a GROUP of the tabs that
//       existed before this change, now reached one level deep instead
//       of all sitting in one flat bar:
//         Measurement: Solar | Wind | Ext Batt | Battery | Loads | Temp
//         Control:     Control | Relays | Status
//       Each group has its own tab bar with a leading "Home" segment to
//       return to the Home screen. Tapping a tab within a group switches
//       to it, same as the old flat tab bar did.
//
// HOW:  display_init() brings up the panel and touch controller and draws
//       Home. display_update() queues fresh telemetry. display_renderStep()
//       draws queued changes. display_handleTouch() routes a tap
//       based on the current screen -- Home's 4 buttons, a group's tab
//       bar, or (on two tabs specifically) a real action below the tab
//       bar (see Display.cpp):
//         Relays -- toggles one of the 8 relay buttons, or ALL ON/ALL OFF,
//                   via LoadControl.h.
//         Status -- the Stop/Resume buttons, via ChargeController.h.
//       Home's STOP/START and these two tabs' interactions are all a
//       deliberate, narrow exception to "the display only draws what
//       it's given": the touchscreen itself needs to be able to cause
//       these specific interactions, not just display state, so
//       Display.cpp calls directly into LoadControl.h/ChargeController.h
//       for reading AND writing that state in those places, instead of
//       threading it through DisplayData like every other value.
//
// WHY:  Each tab shows one category of information at a readable size,
//       instead of cramming everything onto one screen, and grouping them
//       under Home keeps the two or three MOST urgent actions (stop/start
//       everything) reachable in one tap from wherever the operator left
//       the panel, without hunting through a flat bar of 9 tabs. The
//       display only draws what it's given and does no calculations.
// ---------------------------------------------------------------------------

#include "Sensors.h"
#include "TemperatureSensors.h"

struct DisplayData {
  PowerReading solar;        // Solar branch voltage/current/power
  PowerReading wind;         // Wind branch voltage/current/power
  PowerReading extBattery;   // External battery voltage/current/power
  PowerReading battery;      // Battery / boost output voltage/current/power
  PowerReading load;         // Load bus voltage/current/power (aggregated across all 4 demo loads -- see Sensors.cpp's sensors_readLoad())
  PowerReading load1;        // Data center demo load, individually (see sensors_readLoad1())
  PowerReading load2;        // EV charging demo load, individually
  PowerReading load3;        // LED lamp demo load, individually
  PowerReading load4;        // "Other" demo load, individually (see sensors_readLoad4()) -- the 8th physical sensor, previously only folded into the `load` aggregate above and never shown on its own
  float dutyPercent;         // Commanded PWM duty cycle, 0-100 (boost stage)
  float buckDutyPercent;     // Commanded PWM duty cycle, 0-100 (buck stage)
  float efficiencyPercent;   // Boost efficiency, 0 when input is negligible
  TemperatureReading temps;  // Boost GaN / buck GaN temperatures; temps.valid false if not ready yet
  bool faulted;              // True if the charge controller has latched a fault
  const char* faultReason;   // Short reason text, e.g. "Battery sensor not responding"; empty ("") if not faulted
  bool remoteStopped;        // True if an operator has deliberately paused charging from the web dashboard (not a fault -- see ChargeController.h BLOCK 32)
};

enum DisplayTab {
  TAB_SOLAR = 0,
  TAB_WIND,
  TAB_EXT_BATTERY,
  TAB_BATTERY,
  TAB_LOADS,     // Added 2026-11-24: individual Load1-4 breakdown -- previously only the website/Serial showed this
  TAB_CONTROL,
  TAB_TEMP,
  TAB_RELAYS,
  TAB_STATUS,
  TAB_COUNT
};

void display_init();
void display_update(const DisplayData& data);
void display_handleTouch();
void display_renderStep();

#endif
