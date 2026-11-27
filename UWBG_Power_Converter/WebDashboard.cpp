#include <Arduino.h>
#include <string.h>          // WHAT: strlen() -- used by the base64 encoder and the Authorization header check below
#include <WiFi.h>            // WHAT: the Giga's WiFi library -- WiFi.begin(), WiFiServer, WiFiClient
#include "WebDashboard.h"    // WHAT: this module's own public interface
#include "Config.h"          // WHAT: WIFI_SSID, WIFI_PASSWORD, WEB_DASHBOARD_PORT
#include "WebApi.h"          // WHAT: the JSON /api/* routes -- see webApi_handleRequest()
#include "WebPage.h"         // WHAT: the read-only built-in status page -- see webPage_send()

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
// BLOCK 1.2: WiFi retry timer.
//
// WHAT: Tracks when to fire the next WiFi.begin() attempt.
//
// CORRECTED 2026-11-23: this used to be a 2-state machine (CONNECTING,
// then poll WiFi.status() across later loop() passes; WAITING_TO_RETRY
// in between) built on the assumption that WiFi.begin() returns
// immediately and connects in the background. That assumption was
// wrong -- reading WiFi.cpp directly shows WiFi.begin() calls the
// underlying wifi_if->connect(), which BLOCKS until the attempt
// succeeds, fails, or hits WIFI_TIMEOUT_MS (via WiFi.setTimeout()) --
// there is no "still connecting, check again later" phase to poll for;
// the result is already final the instant WiFi.begin() returns. So this
// is now just a single timestamp: has it been WIFI_RETRY_INTERVAL_MS
// since the last (resolved, one way or another) attempt? If so, make
// another one.
// ---------------------------------------------------------------------------
static unsigned long lastWifiAttemptTime = 0;   // millis() timestamp of the last WiFi.begin() call

// ---------------------------------------------------------------------------
// BLOCK 1.3: candidate WiFi networks -- see Config.h's WIFI_SSID_1/2 for
// the WHY. Built from the two #define pairs rather than listed directly
// here, keeping Config.h as the one place network credentials live.
// ---------------------------------------------------------------------------
struct WifiCredential { const char* ssid; const char* password; };
static const WifiCredential wifiNetworks[] = {
  { WIFI_SSID_1, WIFI_PASSWORD_1 },
  { WIFI_SSID_2, WIFI_PASSWORD_2 },
};
static const int WIFI_NETWORK_COUNT = sizeof(wifiNetworks) / sizeof(wifiNetworks[0]);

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
// WHAT: Makes the first WiFi connection attempt.
// HOW:  Calls WiFi.setTimeout(WIFI_TIMEOUT_MS) once, then attemptWifiConnect()
//       (below) does the actual work this and every retry share.
// WHY STILL A BLOCKING CALL HERE: this one call, at boot, blocking for up
//       to WIFI_TIMEOUT_MS per candidate network tried, is the same
//       accepted one-time startup cost as sensors_init()/display_init()
//       elsewhere in setup() -- just now possibly WIFI_NETWORK_COUNT
//       times as long in the worst case (every candidate fails). It's
//       later retries (from loop(), forever) that need to be reasoned
//       about differently -- see attemptWifiConnect()'s own comment.
// ---------------------------------------------------------------------------
static bool attemptWifiConnect() {
  // UPDATED 2026-11-24: tries each configured network in turn (see
  // Config.h's WIFI_SSID_1/2) and stops at the first one that actually
  // connects -- lets the board pick whichever network is actually in
  // range without reflashing, and prints which one won so whoever's
  // running the laptop/phone dashboard knows which network to join.
  for (int i = 0; i < WIFI_NETWORK_COUNT; i++) {
    if (wifiNetworks[i].ssid == nullptr || wifiNetworks[i].ssid[0] == '\0') {
      continue;   // Empty slot (WIFI_SSID_2 left as "") -- skip it
    }

    Serial.print(F("WebDashboard: trying WiFi network "));
    Serial.println(wifiNetworks[i].ssid);

    // WHAT: explicitly passing ENC_TYPE_WPA2 (not the default
    //       ENC_TYPE_UNKNOWN) skips WiFi.begin()'s own scan-and-match
    //       step entirely -- with ENC_TYPE_UNKNOWN, it scans first and
    //       infers the security type from whichever scan result it
    //       matches the SSID to, which can pick up the wrong entry (e.g.
    //       a 5GHz broadcast of the same hotspot name with different
    //       security parameters than the 2.4GHz one) and feed a
    //       mismatched security type into the real connection attempt --
    //       a plausible cause of a consistent WL_CONNECT_FAILED that more
    //       time alone can't fix. iPhone Personal Hotspot and typical
    //       phone/router WiFi both default to WPA2-Personal.
    WiFi.begin(wifiNetworks[i].ssid, wifiNetworks[i].password, ENC_TYPE_WPA2);   // BLOCKS internally for up to WIFI_TIMEOUT_MS -- see Config.h's comment on WIFI_TIMEOUT_MS
    lastWifiAttemptTime = millis();

    if (WiFi.status() == WL_CONNECTED) {
      Serial.print(F("WebDashboard: WiFi connected to "));
      Serial.print(wifiNetworks[i].ssid);
      Serial.print(F(". Open this in a browser on THAT SAME network: http://"));
      Serial.println(WiFi.localIP());

      server.begin();

      // Compute once what a valid login looks like, so every request
      // after this is just a cheap string compare, not a re-encode every
      // time.
      char credentials[48];
      snprintf(credentials, sizeof(credentials), "%s:%s", DASHBOARD_USERNAME, DASHBOARD_PASSWORD);
      base64Encode(credentials, expectedAuthValue, sizeof(expectedAuthValue));
      return true;
    }

    Serial.print(F("WebDashboard: "));
    Serial.print(wifiNetworks[i].ssid);
    Serial.print(F(" failed (WiFi.status() = "));   // numeric WL_* status code -- see WiFi.h: WL_NO_SSID_AVAIL=1, WL_CONNECT_FAILED=4, WL_CONNECTION_LOST=5, WL_DISCONNECTED=6, WL_IDLE_STATUS=0 (never got anywhere)
    Serial.print(WiFi.status());
    Serial.println(F(")"));
    WiFi.disconnect();   // Explicit disconnect before trying the next candidate (or the next retry cycle) -- a failed attempt can leave the module's internal state a little inconsistent otherwise
  }

  Serial.print(F("WebDashboard: none of the configured networks connected -- will retry in "));
  Serial.print(WIFI_RETRY_INTERVAL_MS / 1000);
  Serial.println(F("s. Check WIFI_SSID_1/2 + WIFI_PASSWORD_1/2 in Config.h, and if the status was WL_CONNECT_FAILED (4), also check that network's security mode (WPA3-only networks can reject this board's WiFi module -- try enabling \"Maximize Compatibility\" if one of these is an iPhone hotspot)."));
  return false;
}

void webDashboard_init() {
  WiFi.setHostname(WIFI_HOSTNAME);     // Must be called before WiFi.begin() -- see Config.h
  WiFi.setTimeout(WIFI_TIMEOUT_MS);    // Also must be called before WiFi.begin() -- raises the library's internal 7s default

  wifiConnected = attemptWifiConnect();
}

// ---------------------------------------------------------------------------
// BLOCK 2a: wifiConnect_update() -- retries forever, from loop(), once
// WIFI_RETRY_INTERVAL_MS has passed since the last attempt.
//
// WHY THIS IS CALLED RARELY, NOT EVERY PASS: attemptWifiConnect() calls
// WiFi.begin(), which BLOCKS for up to WIFI_TIMEOUT_MS every time it's
// called (see above) -- there's no way to make that itself non-blocking
// with this library. The real-time control loops (boost/buck PWM,
// sensor reads, the independent hard-limit safety checks) DO pause for
// that duration whenever a retry actually fires. That's an accepted,
// bounded tradeoff specifically because retries are spaced
// WIFI_RETRY_INTERVAL_MS (20s) apart, not every loop() pass -- a feature
// that's explicitly a bonus view pausing the rest of the firmware for
// up to WIFI_TIMEOUT_MS once every 20s (only while disconnected, never
// once it's up) is acceptable; doing that on every single loop() pass
// would not be.
// ---------------------------------------------------------------------------
static void wifiConnect_update() {
  if (millis() - lastWifiAttemptTime >= WIFI_RETRY_INTERVAL_MS) {
    wifiConnected = attemptWifiConnect();
  }
}

// ---------------------------------------------------------------------------
// BLOCK 3: sendUnauthorized() -- the login challenge.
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

// Accept clients on the existing telemetry cadence. Read only bytes that
// are already buffered so a browser waiting to send headers cannot stall
// display rendering or the rest of loop().
static WiFiClient requestClient;
static DisplayData latestTelemetry;
static unsigned long requestStarted;
static String requestLine;
static char headerLine[1024];
static size_t headerLength;
static size_t headerBytes;
static bool haveRequestLine;
static bool authorized;
static constexpr unsigned long HEADER_TIMEOUT_MS = 1500;
static constexpr size_t MAX_HEADER_BYTES = 4096;
static constexpr size_t HEADER_READ_BUDGET = 384;
static constexpr char AUTH_PREFIX[] = "Authorization: Basic ";

void webDashboard_update(const DisplayData& data) {
  if (!wifiConnected) {
    wifiConnect_update();
    return;
  }

  latestTelemetry = data;
  if (requestClient) return;
  requestClient = server.available();
  if (!requestClient) return;

  requestStarted = millis();
  requestLine = "";
  headerLength = 0;
  headerBytes = 0;
  haveRequestLine = false;
  authorized = false;
}

void webDashboard_service() {
  if (!requestClient) return;
  if (millis() - requestStarted >= HEADER_TIMEOUT_MS) {
    requestClient.stop();
    return;
  }

  for (size_t i = 0; i < HEADER_READ_BUDGET && requestClient.available(); ++i) {
    const int byte = requestClient.read();
    if (byte < 0) return;

    if (++headerBytes > MAX_HEADER_BYTES || headerLength == sizeof(headerLine) - 1) {
      requestClient.stop();
      return;
    }
    if (byte != '\n') {
      headerLine[headerLength++] = (char)byte;
      continue;
    }

    if (headerLength == 0 || headerLine[headerLength - 1] != '\r') {
      requestClient.stop();
      return;
    }
    headerLine[--headerLength] = '\0';
    if (!haveRequestLine) {
      if (headerLength == 0) {
        requestClient.stop();
        return;
      }
      requestLine = headerLine;
      haveRequestLine = true;
    } else if (headerLength == 0) {
      if (!authorized) sendUnauthorized(requestClient);
      else if (!webApi_handleRequest(requestClient, requestLine, latestTelemetry)) webPage_send(requestClient);
      return;
    } else if (strncmp(headerLine, AUTH_PREFIX, sizeof(AUTH_PREFIX) - 1) == 0) {
      String provided = headerLine + sizeof(AUTH_PREFIX) - 1;
      provided.trim();
      if (provided.equals(expectedAuthValue)) authorized = true;
    }
    headerLength = 0;
  }
}

// ---------------------------------------------------------------------------
// webDashboard_printStatus() -- see WebDashboard.h for why this checks
// WiFi.status() live instead of trusting the wifiConnected flag above.
// ---------------------------------------------------------------------------
void webDashboard_printStatus() {
  Serial.print(F("WiFi:     "));
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print(F("connected ("));
    Serial.print(WiFi.SSID());
    Serial.print(F(") -- http://"));
    Serial.println(WiFi.localIP());
  } else {
    Serial.print(F("not connected (status="));
    Serial.print(WiFi.status());
    Serial.println(F(") -- retrying in background"));
  }
}
