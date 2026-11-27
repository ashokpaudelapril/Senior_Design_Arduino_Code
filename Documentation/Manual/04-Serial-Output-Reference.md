# 4. Serial Output Reference

All output is at **9600 baud**.

## 4.1 Startup Messages (printed once, from `setup()`)

| Message | Meaning |
|---|---|
| (sensor init messages) | I2C bus is up and every channel behind the TCA9548A mux was probed — check this output for any channel that didn't respond before trusting its readings |
| `Display and touch controller initialized.` | Display SPI and touch I2C setup completed |
| `MANUAL PWM TEST MODE: type a duty cycle 0-100 and press Enter.` | Only appears if `MANUAL_PWM_TEST_MODE` is `true` |
| `Type HELP for relay commands (LIST / <NAME> ON / <NAME> OFF / ALL ON / ALL OFF).` | Always printed — see §4.3 for the full command set |

## 4.2 Recurring Status Report (every ~1 second, from `printStatusReport()`)

```
========================================
 UWBG Power Converter -- Status Report
========================================
WiFi: connected (MyNetwork) -- http://192.168.1.50
Charging: OK
----------------------------------------
Solar:          11.98V  0.51A  6.11W
Wind:           0.02V  0.00A  0.00W
Ext Battery:    10.89V  0.00A  0.00W
Battery:        13.85V  0.97A  13.44W
  Boost Duty: 42.50 %
Load (total):   0.00V  0.00A  0.00W
  Buck Duty:  0.00 %
  Load1 (DC):   0.00V  0.00A  0.00W
  Load2 (EV):   0.00V  0.00A  0.00W
  Load3 (LED):  0.00V  0.00A  0.00W
  Load4(Other): 0.00V  0.00A  0.00W
----------------------------------------
Efficiency: 86.31%  (In=6.13W, Out=13.44W)
Temp: Boost GaN=34.10C  Buck GaN=29.80C
========================================
```

| Line | Meaning |
|---|---|
| `WiFi:` | Live link state — `connected (<ssid>) -- http://<ip>` or `not connected (status=N) -- retrying in background`. This is a fresh `WiFi.status()` check every time, not a cached flag, so it reflects a dropped connection too. |
| `Charging:` | `OK`, `STOPPED (remote)` (an operator paused charging deliberately — not a fault), or `FAULT -- <reason>` (see §4.4) |
| `Solar:` / `Wind:` / `Ext Battery:` | That branch's voltage/current/power |
| `Battery:` + `Boost Duty:` | Boost converter output (battery-side) voltage/current/power, and the boost stage's commanded PWM duty cycle (0–80% automatic, whatever was last typed in manual mode) |
| `Load (total):` + `Buck Duty:` | Aggregate across all 4 demo loads, and the buck stage's commanded PWM duty cycle (always closed-loop — see [03-Operating-Modes.md](03-Operating-Modes.md) §3.3) |
| `Load1 (DC):` / `Load2 (EV):` / `Load3 (LED):` / `Load4(Other):` | Each load's own branch, individually — lets a real draw (or its absence) on one specific channel be told apart from the aggregate |
| `Efficiency:` | `In` = solar + wind power combined (the system's real renewable input), `Out` = battery (boost output) power, as a percentage. Shows 0% whenever `In` is below 0.1W, to avoid a meaningless noisy ratio near zero. |
| `Temp:` | Boost GaN and buck GaN switch temperatures, in Celsius. Shows `waiting for probes (not ready yet, or not connected)` instead of numbers for the first ~800ms after power-up, or indefinitely if the probes aren't wired. |

## 4.3 Typed Serial Commands

Type a command and press Enter (requires the Serial Monitor's line ending set to send a newline). Type `HELP` any time to reprint this list from the board itself.

| Command | Effect |
|---|---|
| `LIST` | Prints every relay's desired/actual state |
| `<NAME> ON` / `<NAME> OFF` | Sets one relay's desired state. Names: `SOLAR`, `WIND`, `LOAD_DC`, `LOAD_EV`, `LOAD_LED`, `LOAD_OTHER`, `EXT_BATT_SRC`, `EXT_BATT_WIND` |
| `ALL ON` / `ALL OFF` | Sets all 8 operator relays at once (the battery/boost-output relay, D25, is not reachable here — `ChargeController` manages it automatically) |
| `STOP CHARGING` | Same as the web dashboard's Stop button — pauses boost charging, forces duty to 0%, opens D25 immediately |
| `RESUME CHARGING` | Same as the web dashboard's Resume button — lets `ChargeController` run normally again |
| `RESET FAULT` | Clears a latched boost/buck fault without a physical reset. Does **not** resume charging — still requires a separate `RESUME CHARGING` afterward. Only type this after physically checking the hardware — see [03-Operating-Modes.md](03-Operating-Modes.md) §3.4. |

Every relay command here funnels through the exact same `loadControl_setDesired()` call the touchscreen and web dashboard use — there is one source of truth for relay state, not a separate copy per interface.

## 4.4 Fault Messages

Faults now include the actual reading that tripped them, not just a category — e.g.:

```
FAULT: hard safety limit exceeded (V=15.23V, I=1.62A) -- output disabled.
```

The **same enriched text** (e.g. `Hard limit: battery voltage 15.3V exceeds 15.0V max (I=1.42A)`) is what shows on the touchscreen's Status tab and both web UIs — see [03-Operating-Modes.md](03-Operating-Modes.md) §3.4 for the full list of what can trip each stage, and [05-Troubleshooting.md](05-Troubleshooting.md) for what to do about each one.

All faults **latch** per-stage — the status report will keep showing `FAULT` every second, and (in manual mode) typed duty-cycle values are refused, until `RESET FAULT` or a physical reset clears it.
