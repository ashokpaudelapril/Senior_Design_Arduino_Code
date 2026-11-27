# 2. Firmware Setup

## 2.1 Required Arduino Libraries

Install these via **Sketch → Include Library → Manage Libraries** in the Arduino IDE (or manually if not listed there):

| Library | Purpose | Notes |
|---|---|---|
| `INA226_WE` (by Wolfgang Ewald) | Reading the 8 INA226 power monitors | Chosen over Adafruit's INA226 library for its explicit shunt-resistor/current-range calibration |
| `Adafruit_ST7796S_kbv` | Driving the display | The bundled Hosyond demo library is not used (reviewers reported it buggy/outdated) |
| `Adafruit GFX Library` | Required dependency of `Adafruit_ST7796S_kbv` | Provides the drawing primitives (text, shapes) the display driver builds on |
| `Arduino-FT6336U` (by aselectroworks, GitHub) | Reading the capacitive touch controller | May need manual ZIP install if not in the Library Manager index — search GitHub `aselectroworks/Arduino-FT6336U` |
| `OneWire` | 1-Wire bus protocol for the DS18B20 temperature probes | Standard, well-maintained library |
| `DallasTemperature` | DS18B20-specific reading on top of `OneWire` | Depends on `OneWire` being installed |

`Wire.h`, `SPI.h`, and `WiFi.h` are built into the Arduino Mbed core for the GIGA R1 WiFi and don't need separate installation.

## 2.2 Board Selection

In the Arduino IDE: install **Arduino Mbed OS Giga Boards** from Boards Manager, then select **Tools → Board → Arduino GIGA R1 WiFi**.

## 2.3 Project Structure

The `UWBG_Power_Converter/` sketch is modular — each file has one responsibility:

| File | Responsibility |
|---|---|
| `UWBG_Power_Converter.ino` | Top-level `setup()`/`loop()` only — calls into modules, owns the status-report printer |
| `Config.h` | All pin numbers, I2C addresses, WiFi credentials, and tuning constants in one place |
| `Sensors.h` / `.cpp` | TCA9548A mux select + INA226 reading for all 8 channels |
| `BoostConverter.h` / `.cpp` | Boost stage gate-drive PWM generation (TIM8, pin 11) |
| `ChargeController.h` / `.cpp` | Boost stage's CC/CV charging algorithm, hard-limit faults, remote stop/resume |
| `BuckConverter.h` / `.cpp` | Buck stage gate-drive PWM generation (TIM1, pin D1) |
| `BuckController.h` / `.cpp` | Buck stage's CV load-regulation algorithm and its own hard-limit faults |
| `TestMode.h` / `.cpp` | Manual duty-cycle override for bench testing (boost stage only) |
| `Display.h` / `.cpp` | Touchscreen: Home screen, Measurement/Control tab groups, drawing, and touch handling |
| `TemperatureSensors.h` / `.cpp` | Boost GaN / buck GaN DS18B20 probes, over 1-Wire |
| `Efficiency.h` / `.cpp` | Power-in (solar + wind) vs. power-out (battery) efficiency calculation |
| `Relays.h` / `.cpp` | Mechanism: drives the 9 relay-module channels on/off, hiding the active-low electrical detail |
| `LoadControl.h` / `.cpp` | Policy: tracks operator intent for all 8 directly-controlled relays, applies the automatic "enough power available" veto to the 4 load relays |
| `RelayCommands.h` / `.cpp` | Typed Serial command interface (`LIST`, `<NAME> ON/OFF`, `ALL ON/OFF`, `STOP/RESUME CHARGING`, `RESET FAULT`) |
| `WebDashboard.h` / `.cpp` | WiFi connect/retry, the shared `WiFiServer`, HTTP Basic Auth, and routing between the two pages below |
| `WebPage.h` / `.cpp` | The board's own read-only status page, served at `GET /` |
| `WebApi.h` / `.cpp` | The JSON API (`GET /api/status`, `/api/relay`, `/api/relay/all`, `/api/charge`, `/api/reset`) the laptop dashboard polls and commands through |

All `.h`/`.cpp` files must remain in the same folder as `UWBG_Power_Converter.ino` — the Arduino IDE compiles everything in the sketch folder together automatically.

## 2.4 Uploading

1. Connect the Giga via USB (use the USB-C port)
2. Select the correct **Tools → Port**
3. Click **Upload**
4. Once uploaded, open **Tools → Serial Monitor**, set baud rate to **9600**

## 2.5 Before Every Upload — Check `Config.h`

The single most important thing to check before uploading is `MANUAL_PWM_TEST_MODE` near the bottom of `Config.h` — see [03-Operating-Modes.md](03-Operating-Modes.md) for what each setting does. Uploading with the wrong mode active is the most common source of "why isn't it charging" or "why won't the PWM move" confusion. Also confirm `WIFI_SSID_1`/`WIFI_PASSWORD_1` (and optionally `_2`) match a network you'll actually be on, if you want the web dashboard reachable.

## 2.6 Laptop Dashboard App (optional)

`LaptopDashboard/` is a small Flask app that runs on a laptop on the **same WiFi network** as the Giga, not on the board itself. It polls the board's JSON API (`/api/status`, `/api/history`) in a background thread and serves a richer browser page with live-updating values, relay/charge controls, and trend charts — all from the same underlying state the touchscreen and the board's own page show.

**Setup:**
```
cd LaptopDashboard
python3 -m venv .venv
source .venv/bin/activate        # .venv\Scripts\activate on Windows
pip install -r requirements.txt  # flask, requests
python3 app.py
```
Then open `http://localhost:5050/` in a browser on the same machine (or `http://<laptop-ip>:5050/` from another device on the same network, e.g. a phone). The Giga's IP/hostname is set from the dashboard's own "Giga IP" field (persisted to `giga_config.json` — no code edit needed to repoint it at a different board).

**Common gotcha:** `ModuleNotFoundError: No module named 'flask'` almost always means the virtual environment isn't active — re-run `source .venv/bin/activate` (you should see `(.venv)` prefixed in the shell prompt) before `python3 app.py`.

This app is entirely optional — the touchscreen and the board's own `http://<giga-ip>/` page work with no laptop involved at all.
