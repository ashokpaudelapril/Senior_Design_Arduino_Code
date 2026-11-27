# 6. Display Guide

The 3.5" touchscreen is a **2-level** interface: a Home screen with 4 big buttons, and two tab groups (Measurement, Control) reached from it. There is no longer one flat row of 9 tabs.

## 6.1 Home Screen (boot default)

Four full-width buttons, stacked:

| Button | Color | Action |
|---|---|---|
| **STOP** | Red | Forces every one of the 8 operator relays off AND stops charging (same as `STOP CHARGING`) — the single most-reachable "stop everything" control |
| **START** | Green | Forces every one of the 8 operator relays on (subject to the load relays' own automatic power-available veto) AND resumes charging |
| **MEASUREMENT** | Blue | Opens the Measurement tab group (§6.2) |
| **CONTROL** | Teal | Opens the Control tab group (§6.3) |

Below the buttons, a status line (`Status: OK` / `Status: STOPPED` / `Status: FAULT`) reflects live charge-controller state, colored to match.

STOP/START are deliberately one tap from Home with no sub-navigation — they're meant to be reachable instantly regardless of what else is on screen. Both route through the exact same `loadControl_setDesired()`/`chargeController_remoteStop()`/`remoteResume()` calls every other control surface (web, Serial) uses — nothing here bypasses the load relays' power-available veto or either stage's fault latch.

## 6.2 Measurement Group

Tap **MEASUREMENT** from Home. Its own tab bar is **two rows** (the group has 6 tabs — one row felt cramped, split into Home + 3 tabs on top, 3 tabs below):

- Row 1: **Home** (returns to Home screen) · **Solar** · **Wind** · **Ext Batt**
- Row 2: **Battery** · **Loads** · **Temp**

| Tab | Shows |
|---|---|
| **Solar** | Solar array voltage, current, power |
| **Wind** | Wind branch voltage, current, power |
| **Ext Batt** | External battery branch voltage, current, power |
| **Battery** | Battery / boost-output voltage, current, power |
| **Loads** | Aggregate load bus reading, plus each of the 4 individual loads (Data Center, EV, LED Lamp, Other) |
| **Temp** | Boost GaN and buck GaN switch temperatures |

The page background in this group is a pale blue tint, matching the MEASUREMENT button's color — a visual cue for which group you're in.

## 6.3 Control Group

Tap **CONTROL** from Home. Its tab bar is a single row: **Home** · **Control** · **Relays** · **Status**.

| Tab | Shows |
|---|---|
| **Control** | Boost duty cycle, buck duty cycle, and efficiency, as percentages |
| **Relays** | 8 buttons (one per operator relay) plus an **ALL ON** / **ALL OFF** row — see §6.3a |
| **Status** | Charge-controller state, with **Stop**/**Resume** buttons — see §6.3b |

The page background in this group is a pale green/teal tint, matching the CONTROL button's color.

### 6.3a The Relays Tab

Eight buttons: **Solar**, **Wind**, **Ext Batt**, **Wind Mtr**, **Data Ctr**, **EV Chg**, **LED Lamp**, **Other** — one per operator-controllable relay (the battery/boost-output relay is not here; `ChargeController` manages it automatically). Tapping a button toggles what you're asking for, not necessarily what happens immediately — color tells you which:

| Color | Shown text | Means |
|---|---|---|
| Light / inactive | `OFF` | You haven't asked for this one to be on |
| Green | `ON` | You asked for it, and it's actually energized |
| Amber/yellow | `WAIT` | You asked for it, but it's being held off — **load relays only** (Data Ctr, EV Chg, LED Lamp, Other) |

**Why a load button can show WAIT:** the 4 load relays have an automatic check on top of your button press — `LoadControl.cpp` only actually energizes one if the battery/boost-output sensor shows enough power available (`LOAD_ENABLE_MIN_BATTERY_POWER_W` in `Config.h`). Tapping the button sets your intent; it doesn't override this check. Solar/Wind/Ext Batt/Wind Mtr have no such check — they go straight to ON or OFF.

**ALL ON / ALL OFF** sets all 8 at once, same single actuation path as every individual button.

### 6.3b The Status Tab

Shows one of three states, each with its own color and message:

| State | Color | Meaning |
|---|---|---|
| **OK** | Green | Running normally |
| **STOPPED** | Amber | An operator deliberately paused charging (not a fault) — resumable with no investigation needed |
| **FAULT** | Red | A latched fault — see below |

When faulted, the reason line now shows the **actual reading that tripped it** (e.g. `Hard limit: battery voltage 15.3V exceeds 15.0V max (I=1.42A)`), wrapped across up to 2 lines if it's long — the same text the Serial Monitor and both web UIs show.

Below the status, **Stop** / **Resume** buttons mirror the web dashboard's — greyed out and non-interactive whenever they wouldn't apply (e.g. Resume is inert while actually faulted; clear the fault first).

## 6.4 Navigating

- Tap **Home** (leftmost segment of either group's tab bar) to return to the Home screen
- Tap any other tab in a group's bar to switch to it within that group
- Taps are **edge-triggered** — each physical press fires its action exactly once, regardless of how long you hold it (this was a real bug previously: holding a toggle button across more than one touch-poll cycle could double-fire it back to its starting state)

## 6.5 How Values Update

- Values refresh about **twice a second**, redrawn incrementally (only what changed) rather than clearing and repainting the whole screen each time — avoids visible flicker
- Each number is shown with a fixed number of decimal places: two for voltage/current/power, one for duty cycle and efficiency
- Efficiency shows **0.0%** whenever solar+wind input is below 0.1W — expected, not a fault
- Temperatures show **"--"** until the first DS18B20 reading completes (~800ms after power-up) or if a probe isn't connected — expected, not a fault

## 6.6 Troubleshooting the Display

See [05-Troubleshooting.md](05-Troubleshooting.md) §5.4 (display) and §5.6 (touch) for symptoms and fixes — both sections include specific gotchas already learned the hard way on this exact panel (notably: don't reach for `tft.invertDisplay()` as a color fix).
