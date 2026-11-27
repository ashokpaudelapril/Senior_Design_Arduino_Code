// ---------------------------------------------------------------------------
// TEMPERATURE SENSORS MODULE (implementation)
//
// WHAT: Reads the boost GaN switch and buck GaN switch DS18B20 probes
//       over 1-Wire, without ever blocking loop() while waiting on a
//       conversion. No inductor probe exists in this design.
//
// HOW:  Both probes share one 1-Wire bus (TEMP_SENSOR_PIN). Each DS18B20
//       has its own unique, factory-burned 64-bit ID, and the
//       DallasTemperature library finds all devices on the bus during
//       begin() and lets you read them back by index (0, 1, ...) in the
//       order its search found them -- index[1] is the boost GaN switch
//       probe, index[0] is the buck GaN switch probe (CONFIRMED on real
//       combined boost+buck hardware 2026-11-23 -- see VERIFY note
//       below; this is the opposite of the original index 0/1 guess).
//
//       temperatureSensors_init() also prints every discovered probe's
//       raw 8-byte 1-Wire address to Serial once at boot. Index-based
//       identification is a reasonable starting point at 2 probes -- those
//       printed addresses are there so identification can move to
//       something permanent (matching by address instead of search order)
//       once they're recorded, without needing another live round of
//       "warm a probe and watch Serial" to re-derive them later.
//
//       probes.setWaitForConversion(false) is the key call: it tells the
//       library NOT to block when requestTemperatures() is called. Instead
//       the DS18B20 chips do their conversion in the background, and
//       temperatureSensors_update() implements a small state machine:
//         1. Every TEMP_REQUEST_INTERVAL_MS, if not already mid-conversion,
//            call requestTemperatures() and start timing.
//         2. Once TEMP_CONVERSION_TIME_MS has passed since that request,
//            read the results and cache them.
//       temperatureSensors_getLatest() just returns that cache -- it never
//       waits on anything, so it's safe to call from anywhere, as often as
//       needed.
//
// WHY:  See TemperatureSensors.h -- the straightforward blocking API would
//       freeze the whole firmware for up to 750ms per reading. This
//       two-step request/collect pattern is the same non-blocking
//       philosophy used everywhere else in this project (millis()-based
//       timers instead of delay()).
//
// CONFIRMED ON HARDWARE 2026-11-23: index 1 is the boost GaN probe and
//       index 0 is the buck GaN probe -- the reverse of this module's
//       original guess. Real combined boost+buck bench testing showed
//       the probe originally labeled "boost" (then index 0) reading
//       hotter while the buck stage was the one actually dissipating
//       more power (21W out vs. 14.6W on the boost side) -- the opposite
//       of what real switching losses would produce if the original
//       labels were right, which is what prompted swapping them. The
//       search order is determined by comparing each device's unique ID
//       bit-by-bit, not by which one was plugged in "first," so this
//       stays consistent run-to-run on this same hardware.
// ---------------------------------------------------------------------------

#include <Arduino.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include "TemperatureSensors.h"
#include "Config.h"

static OneWire oneWireBus(TEMP_SENSOR_PIN);       // The 1-Wire bus itself, on one pin
static DallasTemperature probes(&oneWireBus);     // The library that talks DS18B20's protocol over that bus

static TemperatureReading latestReading = {0.0, 0.0, false};  // Cached result; starts "invalid" until the first read completes
static unsigned long lastRequestTime = 0;                      // millis() timestamp of the last requestTemperatures() call
static bool conversionPending = false;                         // True while waiting out TEMP_CONVERSION_TIME_MS

// ---------------------------------------------------------------------------
// printDiscoveredAddresses() -- one-time Serial dump of every probe's raw
// 1-Wire address, so the index-to-probe mapping assumed above can later be
// replaced with permanent address-based matching instead of search order.
// Not used for any decision-making -- this is purely diagnostic output.
// ---------------------------------------------------------------------------
static void printDiscoveredAddresses() {
  uint8_t count = probes.getDeviceCount();
  Serial.print(F("TemperatureSensors: found "));
  Serial.print(count);
  Serial.println(F(" DS18B20 probe(s) on the 1-Wire bus:"));

  for (uint8_t i = 0; i < count; i++) {
    DeviceAddress addr;
    if (!probes.getAddress(addr, i)) continue;   // Shouldn't happen for i < count, but don't print garbage if it does

    Serial.print(F("  index "));
    Serial.print(i);
    Serial.print(F(": "));
    for (uint8_t b = 0; b < 8; b++) {
      if (addr[b] < 0x10) Serial.print('0');   // Zero-pad single hex digits so every address prints as exactly 16 characters
      Serial.print(addr[b], HEX);
      if (b < 7) Serial.print(' ');
    }
    Serial.println();
  }
}

void temperatureSensors_init() {
  probes.begin();                        // Scans the bus and finds every DS18B20 present -- this is what assigns index 0, 1, 2, ...
  probes.setWaitForConversion(false);    // Critical: without this, requestTemperatures() blocks for ~750ms by default
  printDiscoveredAddresses();            // One-time diagnostic dump -- see the comment above printDiscoveredAddresses()
}

void temperatureSensors_update() {
  unsigned long now = millis();

  if (!conversionPending && (now - lastRequestTime >= TEMP_REQUEST_INTERVAL_MS)) {
    // Time to start a new reading. This call returns immediately (non-blocking mode)
    // while the DS18B20s convert in the background.
    probes.requestTemperatures();
    lastRequestTime = now;
    conversionPending = true;
    return;   // Nothing to collect yet -- the conversion just started
  }

  if (conversionPending && (now - lastRequestTime >= TEMP_CONVERSION_TIME_MS)) {
    // Enough time has passed that both probes should be done converting -- safe to read now.
    // CONFIRMED 2026-11-23: the indices were backwards from the original
    // assumption. Real combined boost+buck bench testing showed the
    // probe labeled "boost" reading hotter while the BUCK stage was the
    // one actually under heavy load (21W out vs. 14.6W on the boost
    // side) -- the opposite of what real switching losses would produce
    // if the labels were right. Swapped here so the labels now match
    // physical reality instead of raw search order.
    latestReading.boostGanSwitchTemp_C = probes.getTempCByIndex(1);   // Index 1 -- boost GaN switch probe
    latestReading.buckGanSwitchTemp_C  = probes.getTempCByIndex(0);   // Index 0 -- buck GaN switch probe

    // DEVICE_DISCONNECTED_C (-127.0) is the library's way of saying "this index didn't
    // respond" -- treat that the same way Sensors.cpp treats a missing I2C sensor: don't
    // trust the number, flag it instead.
    latestReading.valid = (latestReading.boostGanSwitchTemp_C != DEVICE_DISCONNECTED_C) &&
                           (latestReading.buckGanSwitchTemp_C  != DEVICE_DISCONNECTED_C);

    conversionPending = false;   // Ready to start the next cycle once TEMP_REQUEST_INTERVAL_MS passes again
  }
}

TemperatureReading temperatureSensors_getLatest() {
  return latestReading;   // Always instant -- just returns whatever was cached by the last completed update()
}
