# 0. Pin Map Reference — Arduino GIGA R1 WiFi

A single, pin-number-sorted lookup table: look up a pin, find out what it does (or confirm it's free). For the full wiring/assembly instructions, jumper settings, and bench-verification checklist, see `01-Wiring-and-Assembly.md` — this file is a faster "what's on D7 again?" reference, not a replacement for it.

**Source of truth:** every pin number below is `#define`'d in `UWBG_Power_Converter/Config.h`. If you rewire something, update `Config.h` first — this table is derived from it, not the other way around.

## Digital pins, sorted by number

| Pin | Function | Module | Notes |
|---|---|---|---|
| D1 | Buck converter gate drive (STM32 TIM1 Channel 2) | `BuckConverter.cpp` (mechanism) + `BuckController.cpp` (CV-with-ceiling policy) | ⚠ **Not bench-verified on the Giga.** The D1→TIM1 CH2 mapping, and the `GPIO_AF1_TIM1` alternate-function number used in `BuckConverter.cpp`, come from general STM32 convention, not a confirmed datasheet lookup for this specific pin. Confirm with a scope before trusting it near a real gate driver — same bar the boost gate drive (D11) already cleared. |
| D2 | Temperature probes — 1-Wire data bus (shared by both DS18B20s: boost GaN switch, buck GaN switch — no inductor probe in this design) | `TemperatureSensors.cpp` | Pull-up resistor (4.7kΩ) goes to **3.3V, not 5V** — the Giga's logic is 3.3V. Probes are told apart by 1-Wire search order (index 0/1), not by pin — ⚠ not yet bench-verified which physical probe is which index; `temperatureSensors_init()` prints each probe's raw address to Serial at boot as a first step toward permanent address-based identification. |
| D3 | Touch controller interrupt (CTP_INT) | `Display.cpp` | |
| D4 | Relay 1 — Solar → common bus | `Relays.cpp` | Active-LOW (`RELAY_ACTIVE_LOW`) — confirm on bench. |
| D5 | Relay 2 — Wind → common bus | `Relays.cpp` | Active-LOW — confirm on bench. |
| D6 | Touch controller reset (CTP_RST) | `Display.cpp` | |
| D7 | Display backlight (LED) | `Display.cpp` | PWM-capable; currently just driven HIGH (always on), no dimming implemented yet. |
| D8 | Display DC / RS (data-command select) | `Display.cpp` | |
| D9 | Display reset | `Display.cpp` | |
| D10 | Display chip-select | `Display.cpp` | |
| D11 | Boost converter gate drive (STM32 TIM8 Channel 2) | `BoostConverter.cpp` | ✅ Confirmed on scope: true 100kHz, ~0.042% duty resolution (2400 steps). |
| D12 | Relay 3 — Data Center demo load | `Relays.cpp` | Active-LOW — confirm on bench. |
| D13 | Buck gate driver enable | `BuckConverter.cpp` | Driven HIGH once in `buck_init()` and never changed — "always enabled," not an active safety interlock. Also the Giga's onboard LED pin; using it as a plain GPIO just lights the LED, no conflict. Boost's TC4427 has no equivalent pin — this is buck-only. |
| D20 | I2C bus — SDA | `Sensors.cpp` (4× INA226) + `Display.cpp` (touch controller) | Shared bus — see the I2C address table below. |
| D21 | I2C bus — SCL | `Sensors.cpp` + `Display.cpp` | Shared bus. |
| D22 | Relay 4 — EV Charging demo load | `Relays.cpp` | Active-LOW — confirm on bench. |
| D23 | Relay 5 — LED Lamp demo load | `Relays.cpp` | Active-LOW — confirm on bench. |
| D24 | Relay 6 — Other demo load *(placeholder — 4th load, not physically wired yet)* | `Relays.cpp` | Active-LOW — confirm on bench. Needs a 2nd relay module once the load's actually added — see note below. |
| D25 | Relay 7 — Battery/boost-output disconnect | `Relays.cpp`, driven by `ChargeController.cpp` | **Not operator-controlled.** Closed only while charging is actively running; open on any fault, remote-stop, or at boot. Prevents input/output equalizing across the boost stage and combining with solar's voltage to exceed 15V. No touch button or web toggle — see `Display.cpp`'s `RELAY_BUTTON_COUNT` and `WebDashboard.cpp`'s `/toggle` bound. ✅ Physically confirmed clicking/switching correctly on command as of 2026-11-23 — see the channel-mapping note below for how this was debugged. |
| D26 | Relay 8 — External battery → common bus (source) | `Relays.cpp` | Active-LOW — confirm on bench. Direct operator control, no automatic override (same as solar/wind). |
| D27 | Relay 9 — External battery → wind-drive motor | `Relays.cpp` | Active-LOW — confirm on bench. Spins the wind turbine to simulate wind input; direct operator control. |
| D89 (CIPO) | Display SPI — MISO | `Display.cpp` | ✅ Confirmed: this is the Giga's **default** hardware `SPI` object (not the secondary `SPI1`, which lives at D10-D13 on this board — opposite of the usual Arduino convention). Not a firmware pin choice, can't be moved. |
| D90 (COPI) | Display SPI — MOSI | `Display.cpp` | Same default-`SPI` bus as D89/D91. |
| D91 (SCK) | Display SPI — clock | `Display.cpp` | Same default-`SPI` bus as D89/D90. |

**Relay module capacity (confirmed current wiring):** D4/D5/D12/D22/D23/D25/D26/D27 (solar, wind, 3 of the 4 loads, boost-output disconnect, external battery ×2) fill the one ELEGOO 8-channel module that's physically wired right now. D24 (the 4th load) has no relay channel to plug into until a 2nd module arrives — the GPIO pin is already configured in firmware, it's just not connected to anything yet. Once the 2nd module is in, no firmware changes are needed: all 9 relay pins already exist in `Config.h`/`Relays.h`, this was built for exactly this scenario.

**Relay module channel mapping (confirmed with the user, NOT `relayPins[]` order):**

| Module channel | Giga pin | Relay |
|---|---|---|
| IN1 | D4 | Solar |
| IN2 | D5 | Wind |
| IN3 | D26 | External battery source |
| IN4 | D25 | **Boost-output/battery disconnect** |
| IN5 | D12 | Load 1 (data center) |
| IN6 | D22 | Load 2 (EV) |
| IN7 | D23 | Load 3 (LED lamp) |
| IN8 | D27 | External battery windmotor |

✅ **Resolved 2026-11-23:** D25/IN4 was bench-confirmed stuck — clicked fine when driven directly from a UNO (`Test_Code/UNO_Sketches/Relay_Uno_Test.ino`) but not from the Giga's own D25 pin, even via a minimal direct-pin test sketch (`Test_Code/Relay_Giga_Test/Relay_Giga_Test.ino`). That isolated the fault to the physical path between the Giga's D25 pin and IN4 (not the module, not firmware logic) — now fixed and confirmed working end-to-end.

**D11 vs. D89-91 — why there's no conflict:** `BoostConverter.cpp` drives D11 directly as a timer/GPIO pin, never through the `SPI`/`SPI1` library objects. `Display.cpp` constructs its driver as `Adafruit_ST7796S_kbv tft(LCD_CS_PIN, LCD_RS_PIN, LCD_RST_PIN)` — the 3-argument form, confirmed by reading `Adafruit_SPITFT.cpp` directly (`hwspi._spi = &SPI;`) to bind to the **default** `SPI` object, which on this board is D89/90/91, not D10-13. So the display's SPI traffic and the boost gate drive's PWM never touch the same physical pin. (D10-13 is this board's *secondary* `SPI1` header — backwards from most other Arduino boards — and nothing in this project uses it.)

## I2C bus addresses (all share D20/D21)

All 8 INA226 current/voltage monitors sit behind a TCA9548A multiplexer; the touch controller sits directly on the main bus, not behind the mux. Superseded the old direct-jumper-address scheme entirely — there is no longer a "common DC bus" sensor (dropped; `Efficiency.cpp` now sums solar + wind instead).

| Device | Reached via | Address behind the mux |
|---|---|---|
| TCA9548A mux (master side) | D20/D21 directly | `0x70` (A0-A2 = GND) |
| Solar INA226 | Mux channel 0 (`MUX_CHANNEL_SOLAR`) | `0x40` (factory default) |
| Wind INA226 | Mux channel 1 (`MUX_CHANNEL_WIND`) | `0x40` |
| External battery INA226 | Mux channel 2 (`MUX_CHANNEL_EXT_BATTERY`) | `0x40` |
| Boost output / "battery" INA226 | Mux channel 3 (`MUX_CHANNEL_BOOST_OUTPUT`) | `0x40` |
| Load 1 (data center) INA226 | Mux channel 4 (`MUX_CHANNEL_LOAD1`) | `0x40` |
| Load 2 (EV) INA226 | Mux channel 5 (`MUX_CHANNEL_LOAD2`) | `0x40` |
| Load 3 (LED lamp) INA226 | Mux channel 6 (`MUX_CHANNEL_LOAD3`) | `0x40` |
| Load 4 (other) INA226 | Mux channel 7 (`MUX_CHANNEL_LOAD4`) | `0x40` |
| FT6336U touch controller | D20/D21 directly (not behind the mux) | `0x38`, fixed by the chip |

⚠ **Not yet bench-confirmed**: whether every sensor's address jumper was actually reset to the factory default (`0x40`) when it moved behind the mux, versus some still carrying an old direct-wired address. `sensors_init()` probes every channel at boot and prints what it actually finds — check that Serial output before trusting any reading from this table.

`sensors_readLoad()` returns ONE aggregate reading: current summed across all 4 load channels, voltage read from load 1 (channel 4) as representative since they share the same bus. `BuckController.cpp` is unchanged by this — it still just calls `sensors_readLoad()` once, same as when there was a single physical load sensor.

## Power rails

| Rail | Feeds |
|---|---|
| 3.3V | Relay module logic side (`VCC`, **not** `JD-VCC`), temperature-probe pull-up, Giga GPIO logic level |
| 5V | Display `VCC` — single pin shared by both the ST7796U display side and the FT6336U touch side of the same module header; there's no separate touch VCC |
| Separate 5V supply (not from the Giga) | Relay module coil side (`JD-VCC`) |
| Common GND | Shared across the Giga, all sensors, the display, and the boost converter's power stage |

## What's still free

D14–D19 (A0–A5 usable as digital pins), D28 and up, and the Giga's second I2C/SPI headers are all untouched by this project as of 2026-11-22. The GIGA R1 WiFi has far more pins than the Uno/Mega boards used for bench testing, so cross-check any new addition (e.g. a buzzer) against the official Arduino GIGA R1 WiFi pinout diagram rather than assuming — this table only covers pins this project actually uses.
