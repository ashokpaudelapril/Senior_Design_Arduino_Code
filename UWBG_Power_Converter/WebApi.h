#ifndef WEB_API_H
#define WEB_API_H

#include <WiFi.h>
#include "Display.h"

// ---------------------------------------------------------------------------
// WEB API MODULE (public interface)
//
// WHAT: The JSON /api/* routes -- GET /api/status (one full snapshot: every
//       power reading, both duty cycles, efficiency, temps, fault/stopped
//       state, and all 8 operator relays' states) plus three command
//       routes: GET /api/relay?name=<NAME>&state=0|1, GET
//       /api/relay/all?state=0|1, and GET /api/charge?action=stop|resume.
//
// HOW:  webApi_handleRequest() is handed the already-authorized client and
//       the request line WebDashboard.cpp already parsed off it. If the
//       path isn't under /api/ at all, it does nothing and returns
//       false, so the caller knows to fall through to WebPage.cpp's
//       read-only page instead (see webDashboard_update()). If it IS an
//       /api/ path, this function handles it completely -- writes the
//       whole response, closes the connection -- and returns true.
//
// WHY A SEPARATE MODULE FROM WebDashboard.cpp AND WebPage.cpp: this
//       module owns the data/JSON shape AND the only command routes on
//       this board; WebDashboard.cpp owns WiFi connection + login only;
//       WebPage.cpp owns the read-only page, which deliberately never
//       calls anything in here. LaptopDashboard/giga_client.py is this
//       module's other client, for the laptop app's actual command UI.
// ---------------------------------------------------------------------------

bool webApi_handleRequest(WiFiClient& client, const String& requestLine, const DisplayData& data);

#endif
