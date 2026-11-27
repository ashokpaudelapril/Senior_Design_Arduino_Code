#ifndef WEB_DASHBOARD_H
#define WEB_DASHBOARD_H

#include "Display.h"   // Reuses DisplayData -- the dashboard shows exactly what the touchscreen shows

// ---------------------------------------------------------------------------
// WEB DASHBOARD: password-protected status + JSON API, over the Giga's
// own WiFi -- two consumers, two very different privilege levels
//
// WHAT: Exposes the same data the touchscreen already shows (solar/wind/
//       bus/battery, duty cycles, efficiency, temperatures, fault status)
//       plus the 8 operator relays' states, gated behind HTTP Basic Auth
//       (Config.h's DASHBOARD_USERNAME/DASHBOARD_PASSWORD).
//
//       Two things are served from the same WiFiServer:
//         GET /       -- a READ-ONLY built-in page (WebPage.cpp): live
//                        numbers and relay state, no command buttons at
//                        all. For anyone on the WiFi network who just
//                        wants to look, no laptop required.
//         GET /api/*  -- the JSON API (WebApi.cpp): the same data, plus
//                        the actual relay-toggle/all-on-off/charge
//                        stop-resume routes. This is what the laptop app
//                        (LaptopDashboard/) uses -- the only place
//                        meant to actually command the hardware.
//       Both read the exact same underlying state; the page just never
//       calls the command routes, by construction, not by withholding
//       different credentials -- see WebPage.h for the fuller reasoning.
//
// HOW:  webDashboard_init() connects to WiFi (Config.h credentials) and
//       starts a web server. webDashboard_update() takes the same
//       DisplayData struct the touchscreen uses, checks for a waiting
//       browser connection, checks its Authorization header against the
//       configured login, then routes by path to either the JSON API or
//       the read-only page -- both ultimately read from (and the API
//       also writes to) the same loadControl_setDesired()/
//       chargeController_remoteStop()/etc. functions the touchscreen's
//       own buttons call.
//
// WHY RELAY CONTROL IS IN THE API AT ALL, BUT DUTY CYCLE ISN'T: this goes
//       beyond what the Product Specification's Safety section formally
//       covers -- an explicit extra the team chose to add, not a
//       reviewed requirement. It's scoped narrowly: a remote toggle
//       calls the identical function a touchscreen tap would, so it
//       can't do anything the touchscreen couldn't already do. Duty
//       cycle remains deliberately untouched and touchscreen-only -- a
//       higher-stakes control than load switching, and out of scope for
//       this extension.
//
// STILL UNVERIFIED ON REAL HARDWARE -- see Config.h's BLOCK 31 comment.
// ---------------------------------------------------------------------------

void webDashboard_init();
// Cache telemetry and accept a pending connection.
void webDashboard_update(const DisplayData& data);
// Advance the pending request using bytes that have already arrived.
void webDashboard_service();

// ---------------------------------------------------------------------------
// WHAT: Prints one line summarizing the LIVE WiFi link state --
//       "connected (<ssid>) -- http://<ip>" or "not connected (status=N)
//       -- retrying in background" -- to Serial.
//
// WHY A LIVE CHECK, NOT JUST THIS MODULE'S OWN "wifiConnected" FLAG: that
//       internal flag only gets set once, right after a successful
//       connect, and is never rechecked afterward (wifiConnect_update()
//       only runs attemptWifiConnect() again while it's already false) --
//       so it would go on claiming "connected" even if the link actually
//       dropped later (router restart, out of range, etc). Reading
//       WiFi.status() fresh here instead means this always reports what's
//       really true right now, independent of that cached flag.
//
// WHY THIS LIVES HERE, NOT IN THE MAIN .ino: this module already owns
//       every WiFi-related detail (connection, retries, the server) --
//       the .ino printing its own "WiFi: ..." line would mean reaching
//       into WiFi.h globals directly from a file that otherwise knows
//       nothing about WiFi at all.
// ---------------------------------------------------------------------------
void webDashboard_printStatus();

#endif
