# 1. Wiring and Assembly

All pin numbers below refer to the **Arduino GIGA R1 WiFi** and come directly from `Config.h` — if you rewire something, update `Config.h` to match, not just this document. For a flat, pin-number-sorted lookup table, see [00-Pin-Map-Reference.md](00-Pin-Map-Reference.md); this page is the narrative, module-by-module version.

## 1.1 I2C Sensor Bus (8× INA226 behind a TCA9548A mux)

All 8 power monitors share the Giga's I2C bus, but **none of them sit directly on the main bus** — each one is behind a TCA9548A 8-channel I2C multiplexer, one sensor per mux channel:

| Signal | Giga Pin |
|---|---|
| SDA | 20 |
| SCL | 21 |

| Device | Address | Reached via |
|---|---|---|
| TCA9548A mux | `0x70` (A0–A2 to GND) | Direct on D20/D21 |
| Solar INA226 | `0x40` | Mux channel 0 |
| Wind INA226 | `0x40` | Mux channel 1 |
| External battery INA226 | `0x40` | Mux channel 2 |
| Boost output / "battery" INA226 | `0x40` | Mux channel 3 |
| Load 1 (data center) INA226 | `0x40` | Mux channel 4 |
| Load 2 (EV) INA226 | `0x40` | Mux channel 5 |
| Load 3 (LED lamp) INA226 | `0x40` | Mux channel 6 |
| Load 4 (other) INA226 | `0x40` | Mux channel 7 |

Every sensor can safely use the same factory-default address (`0x40`) because the mux's per-channel isolation — not distinct addresses — is what keeps them from colliding. **There is no "common DC bus" sensor in this design** (an earlier revision had one; it was dropped, and `Efficiency.cpp` now sums solar + wind as its input-power figure instead).

**Not yet bench-confirmed**: whether every sensor's address jumper was actually reset to the factory default when it moved behind the mux, or whether some still carry an old direct-wired address from an earlier board revision. `sensors_init()` probes every channel at boot and prints what it actually finds — check that Serial output before trusting any reading.

All sensors use a **0.010 Ω shunt resistor** (the CJMCU-226 board's onboard value), calibrated in firmware for up to **5.0 A** (`INA226_MAX_AMPS` in `Config.h` — raised from an earlier 2.0A after a real reading was confirmed silently clipping at the old ceiling).

## 1.2 Boost Converter Gate Drive (Charging Stage)

| Signal | Giga Pin | Notes |
|---|---|---|
| Gate drive PWM (to TC4427 driver input) | 11 | Drives STM32 TIM8 Channel 2 directly via HAL. ✅ Confirmed on scope: true 100kHz, ~0.042% duty resolution (2400 steps/period). |

`BoostConverter.cpp` has been bench-validated end to end with `ChargeController.cpp`'s CC/CV loop (1.0A constant current, 14.4V constant voltage cap — see [03-Operating-Modes.md](03-Operating-Modes.md)).

## 1.3 Buck Converter Gate Drive (Load Regulation Stage)

| Signal | Giga Pin | Notes |
|---|---|---|
| Gate drive PWM (to buck stage's gate driver) | 1 (D1) | Drives STM32 TIM1 Channel 2 — a separate hardware timer from the boost stage's TIM8, so the two converters never share timer-init code. ⚠ **Not bench-verified on the Giga** — the D1→TIM1 CH2 mapping comes from a third-party reference, not Arduino's own pinout page. Confirm with a scope before trusting it near a real gate driver. |
| Gate driver enable | 13 (D13) | Driven HIGH once in `buck_init()` and never changed — "always enabled," not an active safety interlock. Also the Giga's onboard LED pin; harmless to reuse as a plain GPIO here. |

Regulates the load bus to a **5.0V CV target** (`BuckController.cpp`) — a fundamentally different control profile from the boost stage's CC-then-CV charging, since the load bus's draw is whatever's plugged in, not something to chase up to a target. There is **no current limit on the buck output** (removed at the user's explicit request once real loads were confirmed rated for 5V and the current that implies) — only a hard voltage cutoff (6.0V) and a thermal cutoff remain.

**Component note:** the validated LTspice design's flyback diode (1N5819, ~1A rated) is undersized for real load current — swap it for an SB540 (5A/40V, already used elsewhere in this project) before trusting this on real hardware.

## 1.4 Display and Touch (Hosyond 3.5" ST7796U / FT6336U)

| Signal | Giga Pin | Notes |
|---|---|---|
| LCD_CS | 10 | Display chip-select |
| LCD_RST | 9 | Display reset |
| LCD_RS (DC) | 8 | Display data/command select |
| LED | 7 | Backlight (currently always-on; PWM-capable for future dimming) |
| SDI (MOSI) | D90 (COPI) | Giga main SPI header — fixed by the board |
| SCK | D91 | Giga main SPI header — fixed by the board |
| SDO (MISO) | D89 (CIPO) | Giga main SPI header — fixed by the board |
| CTP_SDA | 20 | **Shared** with the INA226 I2C bus (the touch controller sits directly on the main bus, not behind the mux) |
| CTP_SCL | 21 | **Shared** with the INA226 I2C bus |
| CTP_RST | 6 | Touch controller reset |
| CTP_INT | 3 | Touch controller interrupt |
| SD_CS | *(not connected)* | This project doesn't use the display's microSD slot |
| VCC | 5V | Single pin feeds both the display side and the touch side of the same module header |
| GND | GND | |

**Panel orientation:** this panel is natively a 320×480 **portrait** panel; the firmware uses `tft.setRotation(3)` for 480×320 landscape, confirmed correct for how the panel is physically mounted in this build. The FT6336U touch controller always reports raw coordinates in native portrait space regardless of the display's rotation — `display_handleTouch()` in `Display.cpp` does the portrait→landscape coordinate transform; see its comments if you ever re-mount the panel at a different rotation.

**Touch sensitivity:** the FT6336U's own hardware press-threshold register is set at boot (`TOUCH_SENSITIVITY_THRESHOLD` in `Config.h`) since the library never configures it and the panel's own power-on default required a noticeably firm press. Retune this value (lower = more sensitive) if taps feel too hard or too easy to trigger accidentally.

## 1.5 Temperature Probes (Boost GaN / Buck GaN Switch)

| Signal | Giga Pin | Notes |
|---|---|---|
| Data (1-Wire) | 2 | Shared by **both** probes — DS18B20 uses one bus, not one pin per sensor |
| Pull-up resistor | 4.7 kΩ, between the data line and **3.3V** | **Do not connect to 5V** — the Giga's logic is 3.3V |
| VCC | 3.3V | |
| GND | GND | |

There is **no inductor probe** in this design — just the boost-stage GaN switch and the buck-stage GaN switch, told apart by 1-Wire search order (index 0/1), not by wiring. **Verify this on the bench**: warm one probe and confirm the Serial Monitor's `Temp:` line shows the change on the expected branch.

## 1.6 Relay Module (9 channels — 8 wired, 1 placeholder)

| Relay | Giga Pin | Control |
|---|---|---|
| Solar → common bus | 4 | Operator (touchscreen/web/Serial), no automatic override |
| Wind → common bus | 5 | Operator, no automatic override |
| Data Center load | 12 | Operator intent + automatic power-available veto (`LoadControl.cpp`) |
| EV Charging load | 22 | Operator intent + automatic veto |
| LED Lamp load | 23 | Operator intent + automatic veto |
| Other load | 24 | Operator intent + automatic veto — **not physically wired yet**, needs a 2nd relay module (the 1st 8-channel module is already full with the other 8 channels) |
| Battery/boost-output disconnect | 25 | **Not operator-controlled** — managed automatically by `ChargeController.cpp`. Closed only while charging is actively running; open on any fault, remote-stop, or at boot. ✅ Physically confirmed switching correctly end to end. |
| External battery → common bus (source) | 26 | Operator, no automatic override |
| External battery → wind-drive motor | 27 | Operator, no automatic override — spins the wind turbine to simulate wind input for demo purposes |

**The `JD-VCC` jumper matters.** Most 8-channel relay modules ship with a jumper bridging `VCC` (logic side) and `JD-VCC` (coil side) into one shared 5V rail. The Giga's GPIO is 3.3V logic, so **remove that jumper**:
- `VCC` ← Giga 3.3V (the side the GPIO pins actually talk to)
- `JD-VCC` ← a separate 5V supply (powers the relay coils)
- `GND` is shared between both

**Active-low, not active-high.** `RELAY_ACTIVE_LOW` in `Config.h` assumes a LOW signal turns the relay ON — confirm on the bench (listen/watch for the click while toggling a channel both ways).

**Single actuation path:** every relay command — touchscreen tap, web dashboard click, typed Serial command — funnels through the same `loadControl_setDesired()` call; the actual pin-driving only ever happens inside `loadControl_update()`. This was deliberately verified during a safety audit so no interface can bypass another's intent.

**Motor relay note (wind):** the relay module's coil already has flyback protection built in, but that protects the coil, not the wind drive motor circuit it switches — add a flyback diode across the motor terminals themselves.

## 1.7 Power

| Rail | Feeds |
|---|---|
| 3.3V | Relay module logic side (`VCC`, not `JD-VCC`), temperature-probe pull-up, Giga GPIO logic level |
| 5V | Display `VCC` |
| Separate 5V supply (not from the Giga) | Relay module coil side (`JD-VCC`) |
| Common GND | Shared across the Giga, all sensors, the display, and both converter power stages |

## 1.8 WiFi / Web Dashboard

No additional wiring — the Giga's onboard WiFi module is used directly. See [02-Firmware-Setup.md](02-Firmware-Setup.md) §2.6 and `Config.h`'s `WIFI_SSID_1`/`WIFI_SSID_2` for network credentials (the firmware tries two candidate networks in order and uses whichever is in range).

## 1.9 Assembly Checklist

- [ ] All 8 INA226 sensors confirmed responding behind the mux (check Serial boot output, not just wiring)
- [ ] Gate drive signal (pin 11, boost) and (pin 1, buck) each route to their own driver input, not directly to a GaN gate
- [ ] Display and touch controller share the I2C bus correctly (no address conflict — touch uses its own fixed `0x38`, separate from the `0x40` sensors and `0x70` mux)
- [ ] Common ground verified across all modules with a multimeter before first power-up
- [ ] Temperature probe pull-up resistor connects to 3.3V, not 5V
- [ ] Boost GaN vs. buck GaN probe identity verified on the bench (see §1.5), not just assumed from wiring order
- [ ] Relay module's `VCC`/`JD-VCC` jumper removed, with `VCC` on 3.3V and `JD-VCC` on its own 5V supply
- [ ] Relay active-high/active-low sense confirmed on the bench
- [ ] Flyback diode across the wind drive motor terminals (not just the relay's own coil protection)
- [ ] Buck converter's flyback diode is an SB540 (5A/40V), not the undersized 1N5819 from the original LTspice sim
- [ ] WiFi credentials in `Config.h` match the network you'll actually demo on
