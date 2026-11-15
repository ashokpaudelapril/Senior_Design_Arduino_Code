#ifndef WEB_DASHBOARD_H
#define WEB_DASHBOARD_H

#include "Display.h"   // Reuses DisplayData -- the dashboard shows exactly what the touchscreen shows

// ---------------------------------------------------------------------------
// WEB DASHBOARD: password-protected status + relay control, over the
// Giga's own WiFi
//
// WHAT: A second "display" for the same data the touchscreen already
//       shows (solar/wind/bus/battery, duty cycle, efficiency,
//       temperatures, fault status) plus the 6 relays' states, reachable
//       from any browser on the same WiFi network -- PLUS the ability to
//       toggle any of the 6 relays remotely, gated behind HTTP Basic
//       Auth (Config.h's DASHBOARD_USERNAME/DASHBOARD_PASSWORD).
//
// HOW:  webDashboard_init() connects to WiFi (Config.h credentials) and
//       starts a web server. webDashboard_update() takes the same
//       DisplayData struct the touchscreen uses, checks for a waiting
//       browser connection, checks its Authorization header against the
//       configured login, and either serves the page (with a toggle link
//       per relay) or applies a relay toggle via loadControl_setDesired()
//       -- the exact same call the touchscreen's own relay buttons make.
//
// WHY RELAY CONTROL IS HERE, BUT DUTY CYCLE ISN'T: this goes beyond what
//       the Product Specification's Safety section formally covers -- an
//       explicit extra the team chose to add, not a reviewed requirement.
//       It's scoped narrowly: a remote toggle calls the identical
//       function a touchscreen tap would, so it can't do anything the
//       touchscreen couldn't already do. Duty cycle remains deliberately
//       untouched and touchscreen-only -- a higher-stakes control than
//       load switching, and out of scope for this extension.
//
// STILL UNVERIFIED ON REAL HARDWARE -- see Config.h's BLOCK 31 comment.
// ---------------------------------------------------------------------------

void webDashboard_init();
void webDashboard_update(const DisplayData& data);

#endif
