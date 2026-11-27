#ifndef WEB_PAGE_H
#define WEB_PAGE_H

#include <WiFi.h>

// ---------------------------------------------------------------------------
// WEB PAGE MODULE (public interface)
//
// WHAT: A READ-ONLY status page served at GET / -- live power readings,
//       duty cycles, efficiency, temperatures, fault/charging status,
//       and all 8 relays' states. No relay toggle, no All ON/OFF, no
//       Stop/Resume -- this page cannot command anything. It exists
//       purely so anyone on the WiFi network can see what's going on
//       without needing the laptop app (LaptopDashboard/) running.
//
// WHY READ-ONLY, WHEN THE UNDERLYING /api/* ROUTES CAN COMMAND THINGS:
//       the laptop app (LaptopDashboard/) is the one place meant to
//       actually control relays/charging -- this page is for anyone who
//       just wants to LOOK at status without being handed that ability.
//       It simply never calls webApi_handleRequest()'s command routes
//       (/api/relay, /api/relay/all, /api/charge) -- no button or link
//       anywhere on this page points at them. The command routes
//       themselves still exist on this board (the laptop app needs
//       them) and are still gated by the same login as this page --
//       this is a UI-level separation ("this page has no command
//       buttons"), not a deeper security boundary between read and
//       write access.
//
// HOW:  webPage_send() streams one fixed HTML/CSS/JS document, identical
//       on every request -- no DisplayData needed. Its own JS calls GET
//       /api/status (WebApi.cpp) once a second and fills in the DOM, the
//       same source of truth the laptop app polls, so both always agree.
// ---------------------------------------------------------------------------

void webPage_send(WiFiClient& client);

#endif
