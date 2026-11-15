#include <Arduino.h>
#include <string.h>          // WHAT: strlen() -- used by the base64 encoder and the Authorization header check below
#include <WiFi.h>            // WHAT: the Giga's WiFi library -- WiFi.begin(), WiFiServer, WiFiClient
#include "WebDashboard.h"    // WHAT: this module's own public interface
#include "Config.h"          // WHAT: WIFI_SSID, WIFI_PASSWORD, WEB_DASHBOARD_PORT
#include "Relays.h"          // WHAT: RelayId, RELAY_COUNT -- for listing all 6 relays
#include "LoadControl.h"     // WHAT: loadControl_getDesired()/getActual() -- same source Display.cpp's Relays tab reads from

// ---------------------------------------------------------------------------
// BLOCK 1: the web server object
//
// WHAT: A WiFiServer listening on WEB_DASHBOARD_PORT (80 by default).
// WHY:  File-scope (not inside a function) so both webDashboard_init() and
//       webDashboard_update() can use the same server instance -- same
//       pattern already proven in WiFi_Giga_Test.ino.
// ---------------------------------------------------------------------------
static WiFiServer server(WEB_DASHBOARD_PORT);
static bool wifiConnected = false;   // WHAT: remembers whether setup actually succeeded, so update() can skip work cleanly if not

// ---------------------------------------------------------------------------
// BLOCK 1.1: login -- a minimal base64 encoder, so we can compute what a
// valid "Authorization: Basic ..." header should look like once at
// startup, then just string-compare against it on every request.
//
// WHY WRITTEN BY HAND: Arduino/mbed doesn't ship a base64 helper by
// default, and pulling in a library for one encode-once-at-boot operation
// is more than this needs -- this is the same "write the small thing
// directly" approach already used project-wide (direct PWM registers,
// direct INA226 register reads) rather than reaching for a dependency.
// ---------------------------------------------------------------------------
static char expectedAuthValue[64];   // Holds the base64("username:password") this dashboard requires

static void base64Encode(const char* input, char* output, size_t outputSize) {
  static const char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  size_t inputLen = strlen(input);
  size_t outIndex = 0;

  for (size_t i = 0; i < inputLen; i += 3) {
    uint32_t chunk = ((uint32_t)(uint8_t)input[i]) << 16;
    if (i + 1 < inputLen) chunk |= ((uint32_t)(uint8_t)input[i + 1]) << 8;
    if (i + 2 < inputLen) chunk |= (uint32_t)(uint8_t)input[i + 2];

    if (outIndex + 4 >= outputSize) break;   // Guard against overflowing the output buffer
    output[outIndex++] = table[(chunk >> 18) & 0x3F];
    output[outIndex++] = table[(chunk >> 12) & 0x3F];
    output[outIndex++] = (i + 1 < inputLen) ? table[(chunk >> 6) & 0x3F] : '=';
    output[outIndex++] = (i + 2 < inputLen) ? table[chunk & 0x3F] : '=';
  }
  output[outIndex] = '\0';
}

// ---------------------------------------------------------------------------
// BLOCK 2: webDashboard_init()
//
// WHAT: Joins the configured WiFi network, then starts the server.
// HOW:  Identical connection approach to WiFi_Giga_Test.ino -- the
//       standalone sketch where this was first written and is meant to be
//       bench-verified before being trusted here. Blocking is acceptable
//       because this is one-time startup work, same category as
//       sensors_init()/display_init() elsewhere in setup().
// WHY:  A bounded retry (not an infinite wait) means a missing/wrong
//       network doesn't hang the whole board forever at boot -- if it
//       fails, the rest of the firmware (sensors, charge control, the
//       physical display) still comes up normally; only the web
//       dashboard is unavailable, which is the right failure mode for a
//       feature that's explicitly a bonus view, not required operation.
// ---------------------------------------------------------------------------
void webDashboard_init() {
  Serial.print(F("WebDashboard: connecting to WiFi network "));
  Serial.println(WIFI_SSID);

  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  int attempt = 0;
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);                 // one-time startup wait, same as other init() calls
    Serial.print(F("."));
    attempt++;
    if (attempt > 40) {         // ~20 seconds -- same bailout as WiFi_Giga_Test.ino
      Serial.println();
      Serial.println(F("WebDashboard: WiFi connection FAILED -- dashboard will not be available. Check WIFI_SSID/WIFI_PASSWORD in Config.h."));
      wifiConnected = false;
      return;                   // leave the rest of setup() to continue normally without WiFi
    }
  }

  Serial.println();
  Serial.print(F("WebDashboard: WiFi connected. Open this in a browser on the same network: http://"));
  Serial.println(WiFi.localIP());

  server.begin();
  wifiConnected = true;

  // Compute once what a valid login looks like, so every request after
  // this is just a cheap string compare, not a re-encode every time.
  char credentials[48];
  snprintf(credentials, sizeof(credentials), "%s:%s", DASHBOARD_USERNAME, DASHBOARD_PASSWORD);
  base64Encode(credentials, expectedAuthValue, sizeof(expectedAuthValue));
}

// ---------------------------------------------------------------------------
// BLOCK 3: small HTML-sending helpers
//
// WHAT: Each helper writes one piece of the page directly to the client
//       connection, rather than building one large String in RAM first.
// WHY:  Streaming the response out piece by piece keeps memory use flat
//       regardless of how much content the page has -- the Giga has
//       plenty of RAM for a page this small either way, but streaming is
//       the standard, safer habit for embedded HTTP responses and costs
//       nothing extra to do here.
// ---------------------------------------------------------------------------

// Writes one row of a power-reading table (label, V, A, W).
static void sendPowerRow(WiFiClient& client, const char* label, const PowerReading& r) {
  client.print(F("<tr><td>"));
  client.print(label);
  client.print(F("</td><td>"));
  client.print(r.busVoltage_V, 2);
  client.print(F(" V</td><td>"));
  client.print(r.current_A, 2);
  client.print(F(" A</td><td>"));
  client.print(r.power_W, 2);
  client.print(F(" W</td></tr>"));
}

// Writes one row of the relay-state table, reusing the exact same
// desired/actual/WAIT logic the touchscreen's Relays tab already uses --
// see Display.cpp's drawRelayButton() for the original version of this.
// Now also includes a toggle link that calls loadControl_setDesired() --
// the identical function a touchscreen tap would call -- gated behind the
// login check in webDashboard_update() before this is ever reached.
static void sendRelayRow(WiFiClient& client, const char* label, RelayId relay) {
  bool desired = loadControl_getDesired(relay);
  bool actual  = loadControl_getActual(relay);

  const char* stateText;
  const char* stateColor;
  if (!desired) {
    stateText = "OFF";
    stateColor = "#888888";       // grey -- matches the touchscreen's OFF color intent
  } else if (actual) {
    stateText = "ON";
    stateColor = "#2e8b2e";       // green
  } else {
    stateText = "WAIT";
    stateColor = "#b8860b";       // amber -- matches the touchscreen's WAIT color intent
  }

  client.print(F("<tr><td>"));
  client.print(label);
  client.print(F("</td><td style=\"color:"));
  client.print(stateColor);
  client.print(F(";font-weight:bold\">"));
  client.print(stateText);
  client.print(F("</td><td><a href=\"/toggle?relay="));
  client.print((int)relay);
  client.print(F("&state="));
  client.print(desired ? 0 : 1);   // Link always toggles to the opposite of the current desired state
  client.print(F("\">Turn "));
  client.print(desired ? F("OFF") : F("ON"));
  client.print(F("</a></td></tr>"));
}

// ---------------------------------------------------------------------------
// BLOCK 3.5: sendUnauthorized() -- the login challenge.
//
// WHAT: Tells the browser "you need to log in", which makes it pop up
//       its own built-in username/password prompt and retry the same
//       request with credentials attached -- no custom login page needed.
// ---------------------------------------------------------------------------
static void sendUnauthorized(WiFiClient& client) {
  client.println(F("HTTP/1.1 401 Unauthorized"));
  client.println(F("WWW-Authenticate: Basic realm=\"UWBG Power Converter\""));
  client.println(F("Content-Type: text/html"));
  client.println(F("Connection: close"));
  client.println();
  client.println(F("<html><body><h1>401 Unauthorized</h1><p>Login required.</p></body></html>"));
  delay(1);
  client.stop();
}

// ---------------------------------------------------------------------------
// BLOCK 4: webDashboard_update()
//
// WHAT: Checks for a waiting browser connection; if one exists, reads
//       its request line and headers, checks the login, then either
//       applies a relay toggle or serves the full status page.
// HOW:  Same non-blocking server.available() check as WiFi_Giga_Test.ino,
//       called from the main .ino at the same point the touchscreen
//       display is refreshed, reusing the identical DisplayData struct
//       that was just built for it -- no duplicate sensor reads. Unlike
//       the original read-only version, this now actually parses the
//       request line (for a "/toggle?relay=N&state=0|1" path) and the
//       Authorization header, instead of draining and discarding them.
// WHY LOGIN IS CHECKED FIRST, BEFORE ANYTHING ELSE: no page content and
//       no relay toggle is ever reachable without a valid login -- the
//       function returns via sendUnauthorized() before either path runs
//       if the check fails.
// ---------------------------------------------------------------------------
void webDashboard_update(const DisplayData& data) {
  if (!wifiConnected) {
    return;   // WiFi never came up at boot -- nothing to serve, nothing to check
  }

  WiFiClient client = server.available();   // non-blocking: empty/invalid if nobody's connecting right now
  if (!client) {
    return;
  }

  // Give the browser a brief, bounded moment to finish sending its
  // request before we try to read it -- same reasoning as
  // WiFi_Giga_Test.ino's handleClient().
  unsigned long waitStart = millis();
  while (!client.available() && millis() - waitStart < 1000) {
    // bounded wait for one already-connected client; doesn't stall loop()
  }

  String requestLine = client.readStringUntil('\r');
  client.readStringUntil('\n');   // consume the trailing \n after \r

  bool authorized = false;
  String headerLine;
  do {
    headerLine = client.readStringUntil('\r');
    client.readStringUntil('\n');
    if (headerLine.startsWith("Authorization: Basic ")) {
      String provided = headerLine.substring(strlen("Authorization: Basic "));
      provided.trim();
      if (provided.equals(expectedAuthValue)) {
        authorized = true;
      }
    }
  } while (headerLine.length() > 0);   // A blank line marks the end of the headers

  while (client.available()) {
    client.read();   // Drain anything left (e.g. a request body) -- nothing here needs it
  }

  if (!authorized) {
    sendUnauthorized(client);
    return;
  }

  // --- Relay toggle: GET /toggle?relay=N&state=0|1 -- handled and
  // redirected BEFORE any page content is sent, so this never renders
  // a page body of its own. ---
  int toggleIndex = requestLine.indexOf("/toggle?");
  if (toggleIndex >= 0) {
    int relayIndex = requestLine.indexOf("relay=");
    int stateIndex = requestLine.indexOf("state=");
    if (relayIndex >= 0 && stateIndex >= 0) {
      int relayId = requestLine.substring(relayIndex + 6).toInt();
      int stateVal = requestLine.substring(stateIndex + 6).toInt();
      if (relayId >= 0 && relayId < RELAY_COUNT) {
        loadControl_setDesired((RelayId)relayId, stateVal == 1);
      }
    }
    client.println(F("HTTP/1.1 303 See Other"));
    client.println(F("Location: /"));
    client.println(F("Connection: close"));
    client.println();
    delay(1);
    client.stop();
    return;
  }

  // --- HTTP response headers ---
  client.println(F("HTTP/1.1 200 OK"));
  client.println(F("Content-Type: text/html"));
  client.println(F("Connection: close"));
  client.println();

  // --- Page head: a meta-refresh tag reloads the whole page every 2
  //     seconds, which is the simplest possible way to keep the data
  //     current without writing any JavaScript -- appropriate for a
  //     bonus monitoring view, not a requirement to make fancy. ---
  client.print(F("<!DOCTYPE html><html><head><meta http-equiv=\"refresh\" content=\"2\">"));
  client.print(F("<title>UWBG Power Converter</title>"));
  client.print(F("<style>body{font-family:sans-serif;background:#111;color:#eee;padding:16px}"
                 "h1{font-size:1.3em}table{border-collapse:collapse;margin-bottom:20px}"
                 "td{padding:4px 12px;border-bottom:1px solid #333}"
                 ".fault{color:#e05050;font-weight:bold}.ok{color:#2e8b2e;font-weight:bold}</style>"));
  client.print(F("</head><body>"));
  client.print(F("<h1>UWBG Power Converter -- Live Status</h1>"));

  // --- Fault status, impossible to miss at the top of the page ---
  client.print(F("<p>Status: "));
  if (data.faulted) {
    client.print(F("<span class=\"fault\">FAULT</span> -- "));
    client.print(data.faultReason);
  } else {
    client.print(F("<span class=\"ok\">OK</span>"));
  }
  client.print(F("</p>"));

  // --- Power readings table ---
  client.print(F("<table><tr><th>Point</th><th>Voltage</th><th>Current</th><th>Power</th></tr>"));
  sendPowerRow(client, "Solar", data.solar);
  sendPowerRow(client, "Wind", data.wind);
  sendPowerRow(client, "Common Bus", data.commonBus);
  sendPowerRow(client, "Battery", data.battery);
  client.print(F("</table>"));

  // --- Duty cycle, efficiency, temperatures ---
  client.print(F("<table>"));
  client.print(F("<tr><td>Duty Cycle</td><td>"));
  client.print(data.dutyPercent, 1);
  client.print(F(" %</td></tr>"));
  client.print(F("<tr><td>Efficiency</td><td>"));
  client.print(data.efficiencyPercent, 1);
  client.print(F(" %</td></tr>"));
  client.print(F("<tr><td>GaN Switch Temp</td><td>"));
  if (data.temps.valid) {
    client.print(data.temps.ganSwitchTemp_C, 1);
    client.print(F(" C"));
  } else {
    client.print(F("--"));
  }
  client.print(F("</td></tr><tr><td>Inductor Temp</td><td>"));
  if (data.temps.valid) {
    client.print(data.temps.inductorTemp_C, 1);
    client.print(F(" C"));
  } else {
    client.print(F("--"));
  }
  client.print(F("</td></tr></table>"));

  // --- Relay states -- view-only, matching the touchscreen's Relays tab exactly ---
  client.print(F("<table><tr><th>Relay</th><th>State</th><th>Control</th></tr>"));
  sendRelayRow(client, "Solar", RELAY_SOLAR);
  sendRelayRow(client, "Wind", RELAY_WIND);
  sendRelayRow(client, "Data Center Load", RELAY_LOAD_DATACENTER);
  sendRelayRow(client, "EV Charging Load", RELAY_LOAD_EV);
  sendRelayRow(client, "LED Lamp Load", RELAY_LOAD_LED_LAMP);
  sendRelayRow(client, "Other Load", RELAY_LOAD_OTHER);
  client.print(F("</table>"));

  client.print(F("<p style=\"color:#888;font-size:0.85em\">Relay control above calls the same function a touchscreen tap would -- nothing here can do more than the physical panel can. Duty cycle remains touchscreen-only, not settable from this page.</p>"));
  client.print(F("</body></html>"));

  delay(1);           // same brief pause as WiFi_Giga_Test.ino, so the data above actually goes out before closing
  client.stop();       // close this connection; frees it for the next request
}
