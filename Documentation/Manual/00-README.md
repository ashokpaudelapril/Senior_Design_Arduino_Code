# UWBG Power Convertor — Build & Operation Manual

This manual covers how to wire, set up, and operate the Arduino firmware for the hybrid solar/wind power conversion system (boost charge controller + buck load regulator + touchscreen + web dashboard). For *why* the design decisions were made, see the `Product Specification/` folder instead — this manual is the practical "how to actually build and run this" reference.

## Sections

0. [00-Pin-Map-Reference.md](00-Pin-Map-Reference.md) — fast pin-number lookup table (derived from `Config.h`)
1. [01-Wiring-and-Assembly.md](01-Wiring-and-Assembly.md) — pin connections for sensors, gate drives, relays, display, and temperature probes
2. [02-Firmware-Setup.md](02-Firmware-Setup.md) — required libraries, Arduino IDE setup, uploading, and the laptop dashboard app
3. [03-Operating-Modes.md](03-Operating-Modes.md) — manual PWM test mode vs. automatic CC/CV charging, plus the buck stage, remote stop/resume, and fault reset
4. [04-Serial-Output-Reference.md](04-Serial-Output-Reference.md) — what every Serial Monitor message means, and the typed Serial command set
5. [05-Troubleshooting.md](05-Troubleshooting.md) — faults, common issues, and how to resolve them
6. [06-Display-Guide.md](06-Display-Guide.md) — the Home screen and the Measurement/Control touchscreen groups

## Quick Start

1. Wire the board per [01-Wiring-and-Assembly.md](01-Wiring-and-Assembly.md) (check [00-Pin-Map-Reference.md](00-Pin-Map-Reference.md) for a fast pin lookup)
2. Install the libraries listed in [02-Firmware-Setup.md](02-Firmware-Setup.md)
3. Open `UWBG_Power_Converter.ino` in the Arduino IDE, check `Config.h` for `MANUAL_PWM_TEST_MODE` (see [03-Operating-Modes.md](03-Operating-Modes.md))
4. Upload, then open Serial Monitor at **9600 baud**
5. Read output per [04-Serial-Output-Reference.md](04-Serial-Output-Reference.md)
6. Optionally run the laptop dashboard app (`LaptopDashboard/`, see [02-Firmware-Setup.md](02-Firmware-Setup.md) §2.6) for a browser-based view with trend charts, or open `http://<giga-ip>/` directly for the board's own read-only page

## What this system actually is, in one paragraph

An Arduino GIGA R1 WiFi reads solar, wind, external-battery, and battery/boost-output power through 8 INA226 sensors behind an I2C multiplexer, runs a GaN-based boost converter in closed-loop CC/CV mode to charge a 12.8V LiFePO4 battery, and runs a separate GaN-based buck converter to regulate a 5V load bus feeding 4 relay-switched demo loads. Two DS18B20 probes watch GaN switch temperature on each stage. 9 relays (8 wired) give the operator control over sources/loads; an automatic "enough power available" check has final say over the 4 load relays. All of this is visible and controllable from three places that read/write the exact same underlying state: a 3.5" touchscreen, the board's own built-in WiFi page, and an optional Flask app on a laptop with trend charts.

This manual reflects the firmware as of the GIGA R1 WiFi port with the buck stage, relay/load control, WiFi dashboard, and Home/Measurement/Control touchscreen structure all in place. Update it as the code changes — it should always describe what the code actually does, not what's planned.
