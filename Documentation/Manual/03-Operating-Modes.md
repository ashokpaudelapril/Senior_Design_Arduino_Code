# 3. Operating Modes

## 3.1 `MANUAL_PWM_TEST_MODE` — Boost Stage Only

```cpp
#define MANUAL_PWM_TEST_MODE true    // or false
```

This **compile-time** switch (re-upload required to change it) only affects the **boost/charging stage**. The buck/load-regulation stage always runs its own closed-loop control regardless of this setting — see §3.3.

### Manual mode (`true`)

**Purpose:** bench-test the boost converter's PWM output in isolation, without trusting the CC/CV algorithm.

1. Upload with `MANUAL_PWM_TEST_MODE` set to `true`
2. Open Serial Monitor at 9600 baud — you'll see `MANUAL PWM TEST MODE: type a duty cycle 0-100 and press Enter.`
3. Type a number (e.g. `25`) and press Enter
4. The gate drive pin (11) immediately switches to that duty cycle at ~100kHz; confirmation prints `Manual duty cycle set to: 25.00 %`

`ChargeController`'s automatic CC/CV loop never runs in this mode. Sensor readings still print every second, but nothing acts on them except your typed values. The hard voltage/current/thermal limits (§3.4) still apply in this mode — they're the only protection manual mode has.

### Automatic mode (`false`)

**Purpose:** real closed-loop CC/CV battery charging.

`ChargeController` reads the battery sensor every 50ms (`CONTROL_LOOP_INTERVAL_MS`) and adjusts duty cycle to chase:
- **Constant Current (CC):** 1.0 A into the battery, while voltage is below the cap
- **Constant Voltage (CV):** 14.4 V cap, once reached

Duty cycle is capped at 80% as a safety ceiling.

## 3.2 Remote Stop / Resume (Boost Stage)

Independent of a latched fault, an operator can deliberately pause charging from any interface (touchscreen Home screen's STOP/START, touchscreen Status tab, the board's `/api/charge`, the laptop dashboard, or the `STOP CHARGING`/`RESUME CHARGING` Serial commands). This:
- Forces boost duty to 0% and opens the battery/boost-output relay (D25) immediately
- Is **not a fault** — no fault reason, fully resumable with no root-cause investigation needed
- Starts **true on every boot** — the board never auto-resumes charging on power-up; an operator must explicitly hit Resume

The buck stage is held at a clean 0% duty (not actively regulating) whenever boost is remote-stopped or faulted, since the two stages share a node and there's no real power possible on it while boost is disconnected.

## 3.3 Buck Stage (Load Regulation) — Always Running

The buck stage regulates the 5V load bus independently of `MANUAL_PWM_TEST_MODE`, on its own 100ms-paced control loop (`BuckController.cpp`): a coarse step while far from the 5.0V target, a finer step once close, and a deadband right at target so it actually settles instead of perpetually correcting. There is **no current limit** on this stage — it was removed at the user's explicit request once real loads were confirmed rated for 5V; only a hard voltage cutoff (6.0V) and thermal cutoff can stop it.

## 3.4 Fault Protection (Both Stages, Both Modes)

Each stage latches its own fault independently:

| Stage | Fault triggers |
|---|---|
| Boost (`ChargeController`) | Battery sensor not responding (automatic mode only) · duty pinned at the 80% ceiling for 3+ seconds without reaching the CC target (open-circuit signature, automatic mode only) · hard voltage (>15.0V) or current (>1.5A) limit (both modes) · boost GaN overtemperature (>85°C, both modes) |
| Buck (`BuckController`) | Load sensor not responding · hard load-bus voltage (>6.0V) · buck GaN overtemperature (>85°C) |

A fault forces that stage's duty to 0%; a boost fault also opens the battery/boost-output relay (D25) and (via `LoadControl.cpp`) forces every one of the 8 operator relays off. **Fault reasons now include the actual reading that tripped them and the limit it crossed** (e.g. `Hard limit: battery voltage 15.3V exceeds 15.0V max (I=1.42A)`), not just a category name — shown identically on the touchscreen's Status tab, the board's own page, and the laptop dashboard.

### Clearing a fault

Historically this required a physical power-cycle/reset. **`RESET FAULT`** (typed over Serial, or the Reset Fault button on the website/laptop dashboard) now clears a latched fault **without** a physical reset — this is a deliberate, documented weakening of the original guarantee, gated behind a confirmation dialog on the web UI asking whether the hardware has actually been physically inspected. Reset Fault:
- Clears **both** stages' fault flags together (an operator confirming "everything's been checked" is a statement about the whole system)
- **Never** auto-resumes charging — it forces `remoteStopped = true`, so a separate explicit Resume is still required afterward
- Does not replace actually diagnosing *why* it faulted first — see [05-Troubleshooting.md](05-Troubleshooting.md)

A physical power-cycle/reset still clears a fault too (it re-runs `setup()`, which re-initializes both controllers) — Reset Fault is an additional option, not a replacement.

## 3.5 Switching Boost Between Manual and Automatic

| From | To | Steps |
|---|---|---|
| Manual → Automatic | Edit `Config.h`: `MANUAL_PWM_TEST_MODE` → `false`, re-upload | Confirm the battery sensor is wired and responding first |
| Automatic → Manual | Edit `Config.h`: `MANUAL_PWM_TEST_MODE` → `true`, re-upload | Safe to do anytime — resets duty cycle to 0% on boot either way |

There is no way to switch boost's manual/automatic mode without re-uploading — this is a deliberate simplification, not an oversight. The buck stage has no equivalent mode switch at all; it always regulates.
