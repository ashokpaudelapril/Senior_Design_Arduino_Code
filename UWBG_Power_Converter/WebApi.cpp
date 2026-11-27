#include <Arduino.h>
#include <string.h>
#include "WebApi.h"
#include "Relays.h"         // RelayId, RELAY_BOOST_OUTPUT -- same operator-relay bound used everywhere else
#include "LoadControl.h"    // loadControl_getDesired()/getActual()/setDesired()
#include "ChargeController.h" // chargeController_remoteStop()/remoteResume()/clearFault()
#include "BuckController.h"   // buckController_clearFault() -- see /api/reset below

// ---------------------------------------------------------------------------
// BLOCK 1: query-string parsing
//
// WHAT: Extracts the value of one "key=" query parameter from a GET
//       request line, stopping at the next '&' or the trailing
//       " HTTP/1.1" space -- whichever comes first. Returns an empty
//       String if the key isn't present at all.
// WHY:  One shared helper instead of duplicating this substring math once
//       per parameter (relay name, state, action) -- the kind of small
//       direct helper this project writes by hand rather than pulling in
//       a URL-parsing library for.
// ---------------------------------------------------------------------------
static String getQueryParam(const String& requestLine, const char* key) {
  int idx = requestLine.indexOf(key);
  if (idx < 0) return String();
  int start = idx + strlen(key);
  int end = requestLine.length();
  int ampIdx = requestLine.indexOf('&', start);
  if (ampIdx >= 0 && ampIdx < end) end = ampIdx;
  int spaceIdx = requestLine.indexOf(' ', start);
  if (spaceIdx >= 0 && spaceIdx < end) end = spaceIdx;
  return requestLine.substring(start, end);
}

// ---------------------------------------------------------------------------
// BLOCK 2: relay name lookup
//
// WHAT: Same 8 names as RelayCommands.cpp's Serial command table, so the
//       Serial commands, this JSON API, and both web frontends (the
//       built-in page and the laptop app) all agree on one naming scheme.
// ---------------------------------------------------------------------------
struct RelayNameEntry { const char* name; RelayId relay; };
static const RelayNameEntry relayNames[] = {
  { "SOLAR",         RELAY_SOLAR },
  { "WIND",          RELAY_WIND },
  { "LOAD_DC",       RELAY_LOAD_DATACENTER },
  { "LOAD_EV",       RELAY_LOAD_EV },
  { "LOAD_LED",      RELAY_LOAD_LED_LAMP },
  { "LOAD_OTHER",    RELAY_LOAD_OTHER },
  { "EXT_BATT_SRC",  RELAY_EXT_BATTERY_SOURCE },
  { "EXT_BATT_WIND", RELAY_EXT_BATTERY_WINDMOTOR },
};
static const int RELAY_NAME_COUNT = sizeof(relayNames) / sizeof(relayNames[0]);

// ---------------------------------------------------------------------------
// BLOCK 3: small JSON-sending helpers -- each streams directly to the
// client connection rather than building one large String in RAM first,
// same habit the rest of this project's embedded HTTP responses use.
// ---------------------------------------------------------------------------

static void sendJsonPower(WiFiClient& client, const char* key, const PowerReading& r, bool trailingComma) {
  client.print(F("\""));
  client.print(key);
  client.print(F("\":{\"v\":"));
  client.print(r.busVoltage_V, 2);
  client.print(F(",\"i\":"));
  client.print(r.current_A, 2);
  client.print(F(",\"w\":"));
  client.print(r.power_W, 2);
  client.print(F("}"));
  if (trailingComma) client.print(F(","));
}

static void sendJsonRelay(WiFiClient& client, const char* name, RelayId relay, bool trailingComma) {
  client.print(F("\""));
  client.print(name);
  client.print(F("\":{\"desired\":"));
  client.print(loadControl_getDesired(relay) ? F("true") : F("false"));
  client.print(F(",\"actual\":"));
  client.print(loadControl_getActual(relay) ? F("true") : F("false"));
  client.print(F("}"));
  if (trailingComma) client.print(F(","));
}

// GET /api/status -- the one full snapshot both web frontends poll.
static void sendStatusJson(WiFiClient& client, const DisplayData& data) {
  client.println(F("HTTP/1.1 200 OK"));
  client.println(F("Content-Type: application/json"));
  client.println(F("Connection: close"));
  client.println();

  client.print(F("{\"faulted\":"));
  client.print(data.faulted ? F("true") : F("false"));
  client.print(F(",\"faultReason\":\""));
  client.print(data.faulted ? data.faultReason : "");
  client.print(F("\",\"remoteStopped\":"));
  client.print(data.remoteStopped ? F("true") : F("false"));
  client.print(F(",\"dutyPercent\":"));
  client.print(data.dutyPercent, 1);
  client.print(F(",\"buckDutyPercent\":"));
  client.print(data.buckDutyPercent, 1);
  client.print(F(",\"efficiencyPercent\":"));
  client.print(data.efficiencyPercent, 1);

  client.print(F(",\"temps\":{\"valid\":"));
  client.print(data.temps.valid ? F("true") : F("false"));
  client.print(F(",\"boostC\":"));
  client.print(data.temps.valid ? data.temps.boostGanSwitchTemp_C : 0.0, 1);
  client.print(F(",\"buckC\":"));
  client.print(data.temps.valid ? data.temps.buckGanSwitchTemp_C : 0.0, 1);
  client.print(F("}"));

  client.print(F(",\"power\":{"));
  sendJsonPower(client, "solar", data.solar, true);
  sendJsonPower(client, "wind", data.wind, true);
  sendJsonPower(client, "extBattery", data.extBattery, true);
  sendJsonPower(client, "battery", data.battery, true);
  sendJsonPower(client, "load", data.load, true);
  sendJsonPower(client, "load1", data.load1, true);
  sendJsonPower(client, "load2", data.load2, true);
  sendJsonPower(client, "load3", data.load3, true);
  sendJsonPower(client, "load4", data.load4, false);
  client.print(F("}"));

  client.print(F(",\"relays\":{"));
  sendJsonRelay(client, "SOLAR", RELAY_SOLAR, true);
  sendJsonRelay(client, "WIND", RELAY_WIND, true);
  sendJsonRelay(client, "LOAD_DC", RELAY_LOAD_DATACENTER, true);
  sendJsonRelay(client, "LOAD_EV", RELAY_LOAD_EV, true);
  sendJsonRelay(client, "LOAD_LED", RELAY_LOAD_LED_LAMP, true);
  sendJsonRelay(client, "LOAD_OTHER", RELAY_LOAD_OTHER, true);
  sendJsonRelay(client, "EXT_BATT_SRC", RELAY_EXT_BATTERY_SOURCE, true);
  sendJsonRelay(client, "EXT_BATT_WIND", RELAY_EXT_BATTERY_WINDMOTOR, false);
  client.print(F("}"));

  client.print(F("}"));

  delay(1);
  client.stop();
}

static void sendJsonOk(WiFiClient& client) {
  client.println(F("HTTP/1.1 200 OK"));
  client.println(F("Content-Type: application/json"));
  client.println(F("Connection: close"));
  client.println();
  client.println(F("{\"ok\":true}"));
  delay(1);
  client.stop();
}

static void sendJsonNotFound(WiFiClient& client) {
  client.println(F("HTTP/1.1 404 Not Found"));
  client.println(F("Content-Type: application/json"));
  client.println(F("Connection: close"));
  client.println();
  client.println(F("{\"error\":\"not found\"}"));
  delay(1);
  client.stop();
}

// ---------------------------------------------------------------------------
// BLOCK 4: webApi_handleRequest() -- see WebApi.h for the full contract.
// ---------------------------------------------------------------------------
bool webApi_handleRequest(WiFiClient& client, const String& requestLine, const DisplayData& data) {
  if (requestLine.indexOf("/api/status") >= 0) {
    sendStatusJson(client, data);
    return true;
  }

  // "/api/relay/all?" checked before "/api/relay?" since the latter is a
  // plain substring match and would also match inside the former.
  if (requestLine.indexOf("/api/relay/all?") >= 0) {
    int stateVal = getQueryParam(requestLine, "state=").toInt();
    for (int relayId = 0; relayId < RELAY_BOOST_OUTPUT; relayId++) {
      loadControl_setDesired((RelayId)relayId, stateVal == 1);
    }
    sendJsonOk(client);
    return true;
  }

  if (requestLine.indexOf("/api/relay?") >= 0) {
    String name = getQueryParam(requestLine, "name=");
    int stateVal = getQueryParam(requestLine, "state=").toInt();
    for (int i = 0; i < RELAY_NAME_COUNT; i++) {
      if (name.equalsIgnoreCase(relayNames[i].name)) {
        loadControl_setDesired(relayNames[i].relay, stateVal == 1);
        break;
      }
    }
    sendJsonOk(client);
    return true;
  }

  // No fault check needed here: chargeController_update() itself checks
  // the fault flag before the remote-stop flag, so calling remoteResume()
  // while a real fault is latched is already a no-op at the source.
  if (requestLine.indexOf("/api/charge?") >= 0) {
    String action = getQueryParam(requestLine, "action=");
    if (action.equalsIgnoreCase("stop")) {
      chargeController_remoteStop();
    } else if (action.equalsIgnoreCase("resume")) {
      chargeController_remoteResume();
    }
    sendJsonOk(client);
    return true;
  }

  // GET /api/reset -- clears BOTH controllers' latched faults together,
  // since the operator confirming "everything's been physically checked"
  // (the laptop app's confirmation dialog -- see LaptopDashboard/
  // templates/dashboard.html) is a statement about the whole system, not
  // just whichever half happened to fault. See ChargeController.h's
  // chargeController_clearFault() for why this is a real weakening of
  // the original physical-reset-only fault guarantee, not just a new
  // feature -- this route is exactly that tradeoff, made explicit.
  // Deliberately does NOT also resume charging: chargeController_
  // clearFault() forces remoteStopped=true, so the operator must still
  // make a separate, explicit Resume call afterward.
  if (requestLine.indexOf("/api/reset") >= 0) {
    chargeController_clearFault();
    buckController_clearFault();
    sendJsonOk(client);
    return true;
  }

  if (requestLine.indexOf("/api/") >= 0) {
    sendJsonNotFound(client);   // Some other /api/... path this board doesn't know
    return true;
  }

  return false;   // Not an /api/ path at all -- caller falls through to WebPage.cpp
}
