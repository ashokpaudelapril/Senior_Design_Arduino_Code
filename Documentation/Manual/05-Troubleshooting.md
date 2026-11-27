# 5. Troubleshooting

## 5.1 A Fault Has Latched

**Symptom:** Serial status report shows `Charging: FAULT -- <reason>` every second, that stage's duty stuck at 0%. In manual mode, typed duty cycle values are refused.

**This is deliberate** — neither controller auto-retries, since a fault that clears itself could ramp right back into the same hazard.

1. **Read the reason text first** — it now includes the actual reading and limit, e.g. `Hard limit: battery voltage 15.3V exceeds 15.0V max (I=1.42A)` or `Overtemperature: boost GaN switch 97.3C exceeds 90.0C max`. Don't guess; the number tells you exactly what to go check.
   - `Battery sensor not responding` / `Load sensor not responding` → check that sensor's wiring and that it's actually responding (see §5.2)
   - `Possible open circuit: duty pinned at...` → check that something is actually connected to that stage's output
   - `Hard limit: ...` → voltage or current actually exceeded the safety ceiling — check what's actually connected and whether something is drawing more than expected
   - `Overtemperature: ...` → check cooling/airflow near that GaN switch before clearing the fault
2. Fix the underlying issue — **physically inspect the hardware**, don't just clear the fault and hope
3. Clear it either way:
   - Type `RESET FAULT` over Serial, or use the Reset Fault button on the board's page / laptop dashboard (confirmation dialog asks whether you've actually checked the hardware — this is a real weakening of the original "only a power cycle clears a fault" guarantee, use it honestly)
   - Or press the Giga's reset button / power-cycle the board
   - Either way, charging does **not** auto-resume — type `RESUME CHARGING` or use the Resume button afterward

## 5.2 Sensor Readings Look Like 0.00 V / 0.00 A

**Likely cause:** that sensor isn't responding behind the TCA9548A mux (not selected correctly, not wired, not powered — see [01-Wiring-and-Assembly.md](01-Wiring-and-Assembly.md) §1.1).

**Check:**
- All 8 sensors should be at `0x40` behind the mux (`0x70`), not a direct-wired address from an older board revision
- Check the Serial boot output for which channels actually responded
- Verify with a multimeter that each sensor board has power (VCC/GND) before checking I2C
- A reading that's always *exactly* 0.00 (never any noise) usually means "not responding," not "genuinely zero input"

## 5.3 PWM Signal Looks Wrong on the Oscilloscope

**Boost stage not ~100kHz:** confirm you're probing pin 11. `BoostConverter.cpp` drives TIM8 Channel 2 directly via STM32 HAL at a measured 240MHz kernel clock with a 2400-tick period — exactly 100kHz. If the frequency is off, check that `TIM8_CLOCK_HZ` in `Config.h` still reads `240000000UL` — that value was measured on real hardware, don't "correct" it without re-measuring.

**Buck stage not ~100kHz:** confirm you're probing pin D1, driving TIM1 Channel 2. This pin/timer mapping is **not yet bench-verified** (see [01-Wiring-and-Assembly.md](01-Wiring-and-Assembly.md) §1.3) — if the signal looks wrong, that mapping is the first thing to re-check, not the frequency math.

**Duty cycle doesn't move smoothly (either stage):** should not happen. Mbed's standard `PwmOut` API was confirmed by scope measurement to only give ~10% duty steps at 100kHz — that's why both `BoostConverter.cpp` and `BuckConverter.cpp` bypass it and drive their timers directly, giving ~0.042% resolution. Coarse, jumpy behavior is a regression worth investigating, not expected.

**No signal at all:** confirm the relevant `_init()` function ran in `setup()`, and that you're not in a latched fault state or (boost only) a remote-stopped state forcing 0% duty. A flat line at 0V with no switching is 0% duty working correctly, not a failure.

## 5.4 Display Shows Nothing / Wrong Colors / Garbled

- **Blank/white screen:** confirm all SPI pins are wired, **especially LCD_RST** — a disconnected reset pin commonly produces a blank white screen on this panel.
- **Colors look wrong (background/text swapped, washed out, or looks like nothing changed after a color edit):** do **not** reach for `tft.invertDisplay(true)` as a first fix. It was tried on this exact panel and caused real display corruption (upside-down rendering, grey colors) — removed. If colors genuinely look swapped, suspect the specific color VALUE being sent (e.g. one particular RGB565 value misbehaving) over a blanket hardware inversion — a true inversion would also break fully-saturated colors like the STOP/START red/green buttons, which have stayed correct throughout this project's color changes.
- **Garbled/corrupted rendering, wrong orientation:** if this just started after a firmware change, check git history / recent diffs for any new low-level display-controller command (anything calling a `tft.` function other than the drawing primitives) — that's the most likely culprit, based on direct experience with this panel.
- **Touch not responding, or needs a long/hard press:** see §5.6.

## 5.5 WiFi / Web Dashboard Issues

- **Serial shows `WiFi: not connected (status=N)` indefinitely:** confirm `WIFI_SSID_1`/`WIFI_PASSWORD_1` (and `_2`) in `Config.h` match a network actually in range. The firmware retries forever in the background (`WIFI_RETRY_INTERVAL_MS`), so this isn't fatal — the rest of the system keeps running regardless of WiFi state.
- **Board's own page (`http://<giga-ip>/`) won't load:** confirm you're using the IP the Serial `WiFi:` line reports, port 80 (the default — no `:port` needed). Confirm your browser is on the *same* WiFi network as the Giga.
- **Login prompt rejects the password:** must match `Config.h`'s `DASHBOARD_USERNAME`/`DASHBOARD_PASSWORD` exactly.
- **Laptop dashboard (`LaptopDashboard/`) shows "Giga Unreachable":** confirm the "Giga IP" field on the dashboard matches the board's actual current IP (it can change if your router hands out a new DHCP lease), and that the laptop is on the same network. A single slow response doesn't immediately show this — only several consecutive failed polls in a row do, so a flaky one-off network blip shouldn't trigger it.
- **Laptop dashboard won't start: `ModuleNotFoundError: No module named 'flask'`:** the virtual environment isn't active — see [02-Firmware-Setup.md](02-Firmware-Setup.md) §2.6.

## 5.6 Touchscreen Doesn't Respond, or Needs a Long/Hard Press

- Confirm `CTP_SDA`/`CTP_SCL` (pins 20/21, shared with the sensor I2C bus) and `CTP_RST`/`CTP_INT` (pins 6/3) are wired.
- **"Needs a hard press":** check `TOUCH_SENSITIVITY_THRESHOLD` in `Config.h` (lower = more sensitive) — the touch chip's own press-threshold register, written at boot since the library never configures it.
- **"Needs a long press" / "sometimes a tap does nothing," especially on toggle-style buttons (relay buttons):** this was previously a real bug — `display_handleTouch()` used to re-run its full action on *every* touch poll while a finger was still down, so a press spanning 2+ polls could double-fire a toggle back to its starting state. It's now edge-triggered (fires once per press, on the instant it begins), with a short poll interval (`DISPLAY_TOUCH_POLL_INTERVAL_MS`) so a brief tap isn't missed entirely between samples. If this regresses, check that `display_handleTouch()` still tracks a `wasTouching`-style edge rather than acting on every poll where a finger is detected.
- **Tapping opens the wrong tab, or left/right feels backwards:** the touch controller reports raw coordinates in the panel's native portrait space regardless of display rotation — see [01-Wiring-and-Assembly.md](01-Wiring-and-Assembly.md) §1.4 and the coordinate-transform comments in `display_handleTouch()`.

## 5.7 "It Was Working, Now It's Not" After an Edit

Check `Config.h` first — most behavior changes in this firmware (targets, pins, timing, mode, WiFi credentials) live there. A misplaced edit to a constant (wrong pin number, wrong address, `MANUAL_PWM_TEST_MODE` left in the wrong state) is the most common cause of a sudden regression. If it's a display/color/touch regression specifically, check §5.4/§5.6 first — both have caused real, documented problems on this exact hardware before.
