#ifndef CONFIG_H
#define CONFIG_H

// ---------------------------------------------------------------------------
// CONFIG: shared hardware addresses and calibration constants
//
// WHAT: One place for hardware values that multiple modules need (sensors,
//       boost converter, charge controller, display), instead of repeating
//       magic numbers in every file.
//
// HOW:  Plain #define constants. No RAM cost, and any .cpp file that
//       #includes "Config.h" can see them.
//
// WHY:  If a sensor address or the shunt resistor value changes, we edit it
//       here once instead of hunting through every module that uses it.
// ---------------------------------------------------------------------------

#define INA226_SHUNT_OHMS   0.010   // CJMCU-226 board shunt resistor value

// WHAT: INA226_MAX_AMPS feeds setResistorRange() for EVERY INA226 in the
//       system (all 9 channels behind the mux, Sensors.cpp) -- it sets
//       each chip's internal calibration register, which determines the
//       range of current its ADC can represent at all.
// WHY RAISED 2026-11-23 (2.0 -> 5.0): a real current reading will
//       silently clip/saturate at whatever this is set to -- it doesn't
//       fault or warn, it just stops changing. Confirmed on the bench:
//       the battery-side sensor pinned at exactly -2.00A, never moving,
//       while the buck stage's real input current (output current x
//       duty ratio, roughly 4.2A x 54% ~= 2.3A) was actually above the
//       old 2.0A ceiling this constant set. Now that BUCK_HARD_LIMIT_MAX_CURRENT_A
//       allows up to 4.5A on the load side, every channel needs headroom
//       above that too, not just the one that happened to clip first.
//       5.0A costs some resolution (each ADC count represents more
//       amps), but that's still far finer than this project's sensors
//       need to resolve meaningfully.
#define INA226_MAX_AMPS     5.0

// ---------------------------------------------------------------------------
// BLOCK 6-17 (superseded): all 8 sensors now behind the TCA9548A mux
//
// WHAT: Every INA226 in the system -- solar, wind, external battery,
//       boost output (what used to be called "battery/charge-output",
//       same physical point, just renamed to match the 8-point plan),
//       and 4 individual load sensors (data center, EV, LED lamp,
//       other) -- now sits behind a TCA9548A I2C multiplexer, one per
//       channel. None of them are directly on the main bus anymore.
//       There is no "common DC bus" sensor in this design -- it was
//       dropped; Efficiency.cpp now sums solar + wind power as its
//       input-power figure instead of reading a dedicated sensor for it.
//
// HOW:  TCA9548A_ADDR is the mux chip's OWN address (0x70, A0-A2 to
//       GND) -- what the Giga actually talks to first. Each
//       MUX_CHANNEL_* constant is which of the mux's 8 channels that
//       sensor is wired to. Sensors.cpp's selectMuxChannel(channel)
//       must be called before any I2C transaction aimed at a given
//       sensor, every time, since the mux only routes to whichever
//       channel was selected last -- there's no "select once at boot
//       and forget."
//
//       Since nothing sits directly on the main bus anymore (solar used
//       to be the one exception, at direct 0x40 -- not true anymore),
//       every sensor behind the mux can safely use the SAME factory-
//       default address (INA226_MUXED_ADDR, 0x40) -- the mux's
//       per-channel isolation is what keeps them from colliding, not
//       distinct addresses. This is simpler than the old scheme, where
//       four different addresses had to be jumper-set by hand.
//
// NOT YET CONFIRMED: whether every sensor's address jumper was actually
//       reset to the factory default (0x40) when it was moved behind
//       the mux, or whether some still carry their old jumper-set
//       address (0x41/0x42/0x43/0x44) from before. sensors_init() probes
//       each channel for a device at 0x40 AND at the old address that
//       used to belong there, printing what it actually finds -- this
//       gets confirmed from real hardware instead of assumed.
// ---------------------------------------------------------------------------
#define TCA9548A_ADDR       0x70
#define INA226_MUXED_ADDR   0x40   // Factory default -- used by every sensor behind the mux now

#define MUX_CHANNEL_SOLAR        0
#define MUX_CHANNEL_WIND         1
#define MUX_CHANNEL_EXT_BATTERY  2
#define MUX_CHANNEL_BOOST_OUTPUT 3   // aka "battery" -- same point ChargeController.cpp has always regulated against
#define MUX_CHANNEL_LOAD1        4   // Data center demo load
#define MUX_CHANNEL_LOAD2        5   // EV charging demo load
#define MUX_CHANNEL_LOAD3        6   // LED lamp demo load
#define MUX_CHANNEL_LOAD4        7   // Other demo load

// ---------------------------------------------------------------------------
// BLOCK 4: loop timing
//
// WHAT: How often (in milliseconds) we print a solar reading to Serial.
//
// WHY:  Named here instead of a bare "1000" in the .ino so it reads as
//       "print interval" wherever it's used, and so it's easy to speed up
//       later (e.g. for tighter debugging) without hunting through loop().
// ---------------------------------------------------------------------------
#define SENSOR_PRINT_INTERVAL_MS 1000

// ---------------------------------------------------------------------------
// BLOCK 5 (upgraded in Block 8, ported to Giga in Block 21): boost converter
// gate drive pin
//
// WHAT: The pin that carries the PWM signal into the TC4427 gate driver,
//       which switches the GaN device.
//
// WHY:  Pin 11 was originally chosen on the Mega because it's Timer1's OC1A
//       output -- a 16-bit hardware timer, needed to generate true ~100kHz
//       PWM. On the Giga, pin 11 (D11) happens to map to TIM8 Channel 2,
//       also independently suitable for this -- confirmed by direct scope
//       measurement in Block 21. Nothing about the physical wiring needed
//       to change when the board did.
// ---------------------------------------------------------------------------
#define GATE_DRIVE_PIN 11

// ---------------------------------------------------------------------------
// BLOCK 21: Giga TIM8 hardware-timer PWM (replaces the Mega's Timer1 code)
//
// WHAT: The boost-converter switching frequency (~100kHz, per the block
//       diagram) and the timer tick values that produce it on the Giga's
//       STM32H7 chip, via TIM8 Channel 2.
//
// HOW:  Unlike the Mega's AVR Timer1 (a simple 16MHz clock with a
//       straightforward TOP calculation), the Giga's TIM8 clock speed isn't
//       something to assume -- STM32 timers get a 2x multiplier over their
//       APB bus clock whenever that bus's prescaler divides by more than 1.
//       TIM8_CLOCK_HZ below is NOT calculated from a datasheet number; it
//       was measured directly on real hardware using a small diagnostic
//       sketch (HAL_RCC_GetPCLK2Freq() read 120MHz, and HAL_RCC_GetClockConfig()
//       confirmed the APB2 prescaler divides by more than 1, so the x2 rule
//       applies: 120MHz x 2 = 240MHz actual TIM8 kernel clock).
//
//       With no prescaling, the timer counts 0..PWM_PERIOD_TICKS-1 and
//       wraps -- that's one PWM period:
//         PWM_PERIOD_TICKS = TIM8_CLOCK_HZ / PWM_FREQUENCY_HZ
//                           = 240,000,000 / 100,000 = 2400
//
// WHY:  This was NOT the first thing tried. Mbed's standard PwmOut API
//       (both write() and pulsewidth()) was tested first, since it's the
//       normal Arduino-level way to do PWM -- but scope measurement showed
//       it only produces ~10% duty steps (values like 25-29% all rounded
//       down to 20%), regardless of which float-based entry point was
//       used. That meant the limitation was inside Mbed's own PWM
//       implementation for this timer, not fixable from the sketch side
//       with the standard API. Configuring TIM8 directly via STM32 HAL
//       (done in BoostConverter.cpp) was confirmed by scope measurement to
//       give correct duty cycles at values like 35%, 55%, and 58% -- a
//       resolution of 1/2400 = ~0.042% per step, far finer than the
//       0.5% step size ChargeController actually needs.
// ---------------------------------------------------------------------------
#define PWM_FREQUENCY_HZ   100000UL
#define TIM8_CLOCK_HZ      240000000UL                         // Measured, not assumed -- see HOW above
#define PWM_PERIOD_TICKS   (TIM8_CLOCK_HZ / PWM_FREQUENCY_HZ)  // 2400 ticks per period
#define PWM_ARR_VALUE      (PWM_PERIOD_TICKS - 1)              // Timer counts 0..ARR, so ARR = period - 1

// ---------------------------------------------------------------------------
// BLOCK 7: CC/CV charge control targets and tuning
//
// WHAT: The charging targets from the block diagram (1.0A constant current,
//       14.4V constant voltage cap), plus tuning values for how the control
//       loop steps the duty cycle toward them.
//
// HOW:  CHARGE_DUTY_STEP_PERCENT is how much the duty cycle changes on each
//       control tick -- small enough to avoid big current/voltage swings,
//       large enough to actually respond within a reasonable time.
//       CHARGE_MAX_DUTY_PERCENT is a safety ceiling well below 100%: a
//       boost converter approaching 100% duty cycle stops boosting
//       properly and can pull excessive input current, so we cap it here
//       independently of BoostConverter's own hard 0-100% clamp.
//       CONTROL_LOOP_INTERVAL_MS sets how often the control loop re-checks
//       sensors and adjusts duty cycle.
//
// WHY:  These are named constants (not magic numbers buried in
// ChargeController.cpp) so the charging behavior can be tuned/retuned in
//       one place, and so the 1.0A / 14.4V figures visibly match the
//       project spec from the block diagram rather than looking arbitrary.
// ---------------------------------------------------------------------------
#define CHARGE_TARGET_CURRENT_A   1.0    // CC target: 1.0 A into the battery
#define CHARGE_TARGET_VOLTAGE_V   14.4   // CV target: 14.4 V cap at the battery
#define CHARGE_DUTY_STEP_PERCENT  0.5    // Duty cycle change per control tick
#define CHARGE_MAX_DUTY_PERCENT   80.0   // Safety ceiling, well below 100%
#define CONTROL_LOOP_INTERVAL_MS  50     // Run the control loop 20 times/sec

// ---------------------------------------------------------------------------
// BLOCK 16: hard safety cutoff limits
//
// WHAT: Absolute voltage/current limits at the battery sensor that trigger
//       an immediate fault, completely independent of the CC/CV targets
//       above or which operating mode (manual or automatic) is active.
//
// HOW:  Modest headroom above the CC/CV targets: 15.0V vs. the 14.4V CV
//       cap, 1.5A vs. the 1.0A CC target. Enough margin that normal
//       operation (including the step-controller's small overshoot as it
//       approaches its targets) won't false-trip this, but tight enough to
//       catch a real malfunction quickly. Both limits sit well inside the
//       battery's own rated maximums (14.4V max charge voltage, 4A max
//       charge current per its datasheet), so tripping here protects the
//       battery even if the CC/CV logic itself is misbehaving.
//
// WHY:  The CC/CV targets and the open-circuit fault detector (Block 10)
//       only protect the AUTOMATIC mode's control loop. Manual PWM test
//       mode (Block 9) has no protection at all otherwise -- a person
//       typing an unsafe duty cycle value has nothing stopping them. This
//       hard limit check runs regardless of mode, specifically to close
//       that gap.
// ---------------------------------------------------------------------------
#define HARD_LIMIT_MAX_VOLTAGE_V 15.0
#define HARD_LIMIT_MAX_CURRENT_A 1.5

// ---------------------------------------------------------------------------
// BLOCK 22: temperature sensor pin
//
// WHAT: The Giga pin carrying the 1-Wire bus for the two DS18B20
//       temperature probes -- one at the boost GaN switch, one at the
//       buck GaN switch. No inductor probe exists in this design.
//
// HOW:  DS18B20 uses 1-Wire, not I2C -- unlike the INA226 sensors, both
//       probes share this ONE pin (plus GND and 3.3V), distinguished by
//       their own unique factory-burned IDs rather than a configurable
//       address. A single pull-up resistor (4.7k ohm, included with the
//       DROK sensor kit) goes between this pin and 3.3V -- NOT 5V, since
//       the Giga's logic is 3.3V and pulling the line to 5V would
//       overvoltage the GPIO when a sensor releases it high.
//
// WHY:  Pin 2 was chosen because it's free -- not used by any other module
//       in this project (gate drive is 11; display/touch use 3, 6, 7, 8,
//       9, 10; I2C is 20/21; SPI is the Giga's fixed hardware pins).
// ---------------------------------------------------------------------------
#define TEMP_SENSOR_PIN 2

// ---------------------------------------------------------------------------
// BLOCK 23: thermal safety limits
//
// WHAT: Maximum safe temperatures (Celsius) for the boost GaN switch and
//       the buck GaN switch before their respective controller trips a
//       fault, same pattern as the voltage/current hard limits above. No
//       inductor probe exists in this design, so there's no corresponding
//       limit for one.
//
// HOW:  These are conservative starting values, NOT taken from a specific
//       datasheet thermal-derating calculation -- the boost GaN switch
//       (TP65H150G4PS) and the buck GaN switch (EPC2204) both have
//       junction ratings well above 85C, but we're measuring board/case
//       temperature near each part with an external probe, not the actual
//       junction temperature, so a lower trip point gives real margin
//       against thermal damage. TUNE THESE once you have real bench data
//       on how hot each part actually runs at normal operating duty
//       cycles -- the same spirit as CHARGE_DUTY_STEP_PERCENT being an
//       untested starting guess until proven on hardware.
//       HARD_LIMIT_MAX_BUCK_GAN_TEMP_C reuses the same 85.0 starting
//       value as the boost GaN switch even though it's a different part
//       (EPC2204, not TP65H150G4PS) -- there's no part-specific bench
//       data yet to justify a different number.
//
// WHY:  This extends chargeController_checkHardLimits() (Block 16) and
//       buckController_checkHardLimits() (BuckController.h) to also cover
//       thermal faults, using the exact same fault-latch mechanism and the
//       same "runs in both manual and automatic mode" reasoning -- a person
//       in manual test mode has no other protection against driving either
//       GaN switch into an overtemperature condition either.
// ---------------------------------------------------------------------------
#define HARD_LIMIT_MAX_GAN_TEMP_C       85.0
#define HARD_LIMIT_MAX_BUCK_GAN_TEMP_C  85.0

// ---------------------------------------------------------------------------
// BLOCK 24: temperature sensor timing
//
// WHAT: Timing constants for the DS18B20 non-blocking read cycle.
//
// HOW:  TEMP_REQUEST_INTERVAL_MS is how often a new conversion is started.
//       TEMP_CONVERSION_TIME_MS is how long a DS18B20 needs to finish one
//       conversion at its default 12-bit resolution -- 750ms is the
//       datasheet's worst-case figure; waiting slightly longer (800ms)
//       leaves a small safety margin.
//
// WHY:  Temperature changes slowly compared to electrical faults (a GaN
//       switch doesn't go from cool to dangerous in milliseconds the way
//       voltage can), so reading once a second is more than fast enough --
//       no need to push these sensors as hard as the 50ms CC/CV control
//       loop runs.
// ---------------------------------------------------------------------------
#define TEMP_REQUEST_INTERVAL_MS  1000
#define TEMP_CONVERSION_TIME_MS   800

// ---------------------------------------------------------------------------
// BLOCK 10: fault detection timeout
//
// WHAT: How long (in milliseconds) duty cycle is allowed to sit pinned at
//       CHARGE_MAX_DUTY_PERCENT without reaching the CC target current
//       before ChargeController treats it as a fault and shuts the output
//       off.
//
// WHY:  A few seconds is enough time to rule out normal startup transients
//       (e.g. briefly ramping up from 0%) while still catching a genuine
//       open-circuit/no-load condition quickly, rather than leaving the
//       boost converter running near its duty-cycle ceiling indefinitely.
// ---------------------------------------------------------------------------
#define CHARGE_FAULT_TIMEOUT_MS   3000   // 3 seconds pinned at ceiling = fault

// ---------------------------------------------------------------------------
// BLOCK 9: manual PWM test mode switch
//
// WHAT: A compile-time switch between two ways of driving the boost
//       converter's duty cycle:
//         true  = MANUAL mode -- you type a duty-cycle percentage into the
//                 Serial Monitor and it's applied directly, ignoring
//                 sensors and the CC/CV algorithm entirely.
//         false = AUTOMATIC mode -- ChargeController's CC/CV loop drives
//                 duty cycle based on the battery sensor, as built in
//                 Block 7.
//
// HOW:  Since this is a plain #define (not a variable), the choice is made
//       at compile time -- flip it and re-upload to switch modes.
//
// WHY:  Lets us verify the ~100kHz PWM signal on the oscilloscope in
//       isolation -- confirming frequency and that duty cycle actually
//       changes -- WITHOUT needing the battery sensor wired up, and without
//       the CC/CV loop's tendency to ramp toward its safety ceiling when it
//       can never reach its current target (e.g. nothing connected to
//       charge). Set this back to false once ready to test the full closed
//       loop with real sensors.
// ---------------------------------------------------------------------------
#define MANUAL_PWM_TEST_MODE false

// ---------------------------------------------------------------------------
// BLOCK 12: display + touch pin assignments
//
// WHAT: Pin connections for the Hosyond 3.5" ST7796U display and its
//       FT6336U capacitive touch controller, per the module's own pin
//       function table (VCC, GND, LCD_CS, LCD_RST, LCD_RS, SDI/MOSI, SCK,
//       LED, SDO/MISO, CTP_SCL, CTP_RST, CTP_SDA, CTP_INT, SD_CS).
//
// HOW:  SDI(MOSI), SCK, and SDO(MISO) are NOT defined here -- the display
//       library uses the board's default SPI bus automatically. On the Mega
//       that bus is pins 51, 52, and 50. On the Giga R1 WiFi it is the main
//       SPI header (CIPO/COPI/SCK at D89/D90/D91), so the display's MOSI,
//       SCK, and MISO wires move to that header when switching boards.
//       CTP_SDA/CTP_SCL aren't defined here either -- they're the same I2C
//       bus (pins 20/21 on both boards) that Sensors.cpp uses for the
//       INA226s, via the same Wire library. SD_CS isn't used at all since
//       this project doesn't use the display's microSD slot.
//       The remaining signals (LCD_CS, LCD_RST, LCD_RS, LED, CTP_RST,
//       CTP_INT) each need their own free digital pin, chosen here to avoid
//       colliding with GATE_DRIVE_PIN (11) or the SPI/I2C pins. On the Giga,
//       pins 8 and 9 are the second I2C bus, which this project doesn't use.
//
// WHY:  Named here (not hardcoded in a Display.cpp file) for the same
//       reason as every other pin constant in this project -- one place to
//       check or change the wiring plan.
// ---------------------------------------------------------------------------
#define LCD_CS_PIN    10
#define LCD_RST_PIN   9
#define LCD_RS_PIN    8    // AKA "DC" (data/command select) in most display libraries
#define LCD_LED_PIN   7    // Backlight; PWM-capable pin in case dimming is added later
#define TOUCH_RST_PIN 6
#define TOUCH_INT_PIN 3    // Interrupt-capable pin

// ---------------------------------------------------------------------------
// BLOCK 18: display refresh interval
//
// WHAT: How often (in milliseconds) the live screen redraws its values.
//
// WHY:  Redrawing every loop() pass would waste SPI time and make the
//       screen flicker. Half a second is fast enough to follow the
//       readings while leaving time for the control loop and sensor reads.
// ---------------------------------------------------------------------------
#define DISPLAY_UPDATE_INTERVAL_MS 500

// ---------------------------------------------------------------------------
// BLOCK 19: touch polling interval
//
// A single FT6336U burst samples touch state and coordinates together.
#define DISPLAY_TOUCH_POLL_INTERVAL_MS 16

// ---------------------------------------------------------------------------
// BLOCK 19b: FT6336U touch detection threshold, written to register 0x80.
// Keep the existing threshold while tuning input timing and filtering.
#define TOUCH_SENSITIVITY_THRESHOLD 20

// ---------------------------------------------------------------------------
// BLOCK 14: efficiency calculation threshold
//
// WHAT: The minimum common DC bus input power (in watts) required before we
//       bother computing an efficiency percentage.
//
// WHY:  Efficiency = output power / input power. When input power is very
//       small (near 0W, e.g. at dawn/dusk or with no wind), sensor noise in
//       the denominator can produce wildly misleading percentages (even
//       >100% or huge swings) that don't reflect anything real about the
//       converter. Below this threshold we just report 0% instead of a
//       noisy, meaningless ratio.
// ---------------------------------------------------------------------------
#define EFFICIENCY_MIN_INPUT_POWER_W 0.1

// ---------------------------------------------------------------------------
// BLOCK 25: relay control pins (solar / wind / load / boost-output / ext-battery switching)
//
// WHAT: Nine digital output pins total -- but only 8 are physically wired
//       right now. RELAY_LOAD_OTHER_PIN (the 4th load slot) is a reserved
//       placeholder, same as the old Load INA226 slot was -- so today's
//       real channel count is solar(1) + wind(1) + 3 current loads(3) +
//       boost-output(1) + ext-battery-source(1) + ext-battery-windmotor(1)
//       = 8, which fits exactly on one ELEGOO 8-channel relay module. When
//       the 4th load is physically added later, that's a 9th channel --
//       it will need a second relay module (or a freed-up channel), not
//       this one, since this board is already full once all 8 of today's
//       channels are wired.
//
// HOW:  Each pin feeds one relay module channel's logic input (the "VCC"
//       side of the module, NOT "JD-VCC" -- the module's two power rails
//       are split so the Giga's 3.3V GPIO only ever talks to the
//       optocoupler, never the 5V relay coil current itself; see
//       01-Wiring-and-Assembly.md for the full jumper-removal wiring note).
//       Picked pins 4, 5, 12, 22, 23, 24, 25, 26, 27 -- plain digital pins,
//       no PWM or hardware-timer requirement, and none of them collide with
//       anything already in use: gate drive is 11, temp probes are 2, I2C
//       is 20/21, display/touch use 3, 6, 7, 8, 9, 10, and the display's
//       SPI uses the Giga's fixed main-header pins (D89-D91).
//
// WHY:  Named here, one per switching location, for the same reason as
//       every other pin constant in this file -- one place to check or
//       change the wiring plan. The grouping (solar / wind / 4 loads) was
//       the original decision: the full 14-switch manual-toggle plan (wind
//       drive motor + 4 individual generators + 8 other disconnect points)
//       was replaced by just those 6 Arduino-controlled points, leaving the
//       battery/boost-output connection as a manual physical switch -- the
//       reasoning at the time being that the charge controller needs it
//       connected to function.
//
//       RELAY_BOOST_OUTPUT_PIN reverses that specific call: with nothing
//       actively boosting (0% duty, faulted, or remote-stopped), the boost
//       stage's input and output are effectively the same node -- there's
//       no switching happening to hold them apart. Solar's own voltage adds
//       on top of that straight-through path, which can push the combined
//       voltage over 15V even though no single source is anywhere near that
//       on its own. A relay that physically opens the battery connection
//       whenever charging isn't actively running (see ChargeController.cpp)
//       is the only way to actually prevent that, the same way the UNO
//       bench rig's BOOST_RELAY_PIN already does on Boost_Converter_Test.ino.
//
//       RELAY_EXT_BATTERY_SOURCE_PIN / RELAY_EXT_BATTERY_WINDMOTOR_PIN are
//       new, direct-operator-control relays (no automatic override, same
//       as solar/wind): one connects the external battery to the common
//       bus as a power source, the other sends external-battery power to
//       a motor that spins the wind turbine to simulate wind input. Unlike
//       the 4 load relays, neither depends on LOAD_ENABLE_MIN_BATTERY_POWER_W
//       -- they're sources/drive circuits, not loads being shed.
// ---------------------------------------------------------------------------
#define RELAY_SOLAR_PIN              4    // Solar array -> common bus
#define RELAY_WIND_PIN               5    // Whole wind subsystem (drive motor + generators) -> common bus
#define RELAY_LOAD_DATACENTER_PIN    12   // Data center demo load
#define RELAY_LOAD_EV_PIN            22   // EV charging demo load
#define RELAY_LOAD_LED_LAMP_PIN      23   // LED lamp demo load
#define RELAY_LOAD_OTHER_PIN         24   // Other / general demonstration load -- 4th load slot; not physically wired yet, same placeholder status as the old Load INA226 slot
#define RELAY_BOOST_OUTPUT_PIN       25   // Battery/boost-output disconnect -- open unless charging is actively running (see WHY above)
#define RELAY_EXT_BATTERY_SOURCE_PIN     26   // External battery -> common bus, as a power source (direct operator control, same as solar/wind -- no automatic override)
#define RELAY_EXT_BATTERY_WINDMOTOR_PIN  27   // External battery -> wind-drive motor, to spin the turbine and simulate wind input (direct operator control)

// ---------------------------------------------------------------------------
// BLOCK 26: relay logic sense
//
// WHAT: Whether this specific relay module energizes its relay (closes the
//       real-world circuit) on a HIGH signal or a LOW signal.
//
// HOW:  Most of these common "blue board" opto-isolated relay modules are
//       ACTIVE-LOW by default -- pulling the channel's input LOW turns the
//       relay ON, HIGH turns it OFF -- which is the opposite of what most
//       people assume at a glance. CONFIRM THIS ON THE BENCH once the
//       module arrives (listen/watch for the relay's click while toggling
//       the pin both ways) before trusting it -- don't just assume the
//       datasheet default matches your specific board revision.
//
// WHY:  Keeping this as one named constant, used everywhere a relay is
//       switched, means if the bench test shows the opposite sense, fixing
//       it is a one-line change here instead of hunting through every
//       relay-driving call to flip its logic individually.
// ---------------------------------------------------------------------------
#define RELAY_ACTIVE_LOW true   // true = LOW turns the relay ON; verify on the bench

// ---------------------------------------------------------------------------
// BLOCK 27: load-shedding power threshold
//
// WHAT: The minimum battery/charge-output power (in watts) required before
//       any of the 4 demo load relays (data center, EV, LED lamp, other)
//       is allowed to actually energize, even if its touch button says ON.
//
// HOW:  Checked against sensors_readBattery().power_W -- the real, already-
//       wired sensor that represents power actually being delivered by the
//       solar+wind+boost-converter chain right now. This is a placeholder
//       choice, same spirit as CHARGE_DUTY_STEP_PERCENT and the thermal
//       limits above: a reasonable starting number, not a datasheet or
//       spec-derived figure, chosen to sit clearly above "just a trickle
//       from one source" and clearly below "both sources contributing" so
//       the demo (e.g. blocking the solar panel) visibly changes which
//       loads stay enabled. TUNE once you have real bench numbers for what
//       solar-only vs. solar+wind power actually looks like.
//
// WHY:  This is the "enough power available" rule for LoadControl.cpp's
//       load-shedding check -- the automatic check that has final say over
//       a load relay even when the operator has tapped it ON, same layered
//       pattern as the existing hard safety limits overriding manual duty
//       cycle input.
// ---------------------------------------------------------------------------
#define LOAD_ENABLE_MIN_BATTERY_POWER_W 3.0

// ---------------------------------------------------------------------------
// BLOCK 29: buck converter -- gate drive pin and switching frequency
//
// WHAT: The pin carrying the PWM signal into the buck stage's gate driver,
//       and the switching frequency -- taken directly from the validated
//       LTspice design (12V in -> ~4.7-4.8V out, EPC2204 switch, 47uH
//       inductor, 220uF output cap), not estimated.
//
// HOW:  Uses STM32's TIM1 Channel 2 (pin D1), NOT the boost converter's
//       TIM8 Channel 2 (pin 11) -- a genuinely separate hardware timer,
//       not just a different channel of the same one. Sharing TIM8
//       between two independent converter modules would mean both
//       BoostConverter.cpp and BuckConverter.cpp touching the same
//       underlying timer peripheral's init/config, risking one module's
//       code stepping on the other's channel. A separate timer keeps
//       them fully independent, same as every other module boundary in
//       this firmware.
//
// WHY THIS PIN/TIMER NEEDS BENCH VERIFICATION, NOT JUST TRUST: D1's TIM1
//       CH2 mapping comes from a third-party reference (OpenMV's Giga
//       pin docs), not Arduino's own pinout page, and that source's own
//       tables didn't fully agree with each other in places. This is
//       exactly the "looks right on paper" situation that burned us on
//       the boost converter's PWM resolution (Mbed's PwmOut looked fine
//       in the API docs too) -- confirm this pin actually drives TIM1 CH2
//       correctly with a standalone test sketch (same approach as
//       PWM_Giga_Test before BoostConverter.cpp was trusted) before this
//       goes anywhere near the real gate driver.
//
//       100kHz matches the frequency actually used in the LTspice sim
//       (PULSE period = 10us), and conveniently matches the boost
//       converter's frequency too, though that's not required -- it's
//       just what the validated design used.
// ---------------------------------------------------------------------------
#define BUCK_GATE_DRIVE_PIN   1
#define BUCK_PWM_FREQUENCY_HZ 100000UL

// ---------------------------------------------------------------------------
// BLOCK 29a: buck gate driver enable pin
//
// WHAT: The buck stage's gate driver has a hardware enable pin, separate
//       from the PWM signal above -- unlike the boost stage's TC4427,
//       which has no such pin at all (just INA/INB/VDD/GND/OUTA/OUTB).
//
// HOW:  Driven from a Giga GPIO (D13 -- the onboard-LED pin, otherwise
//       unused by this project) instead of a direct hardware tie to the
//       driver's own VDD. Firmware sets it HIGH once in buck_init() and
//       never changes it -- there's no logic anywhere that currently
//       drives this LOW. A direct wire to VDD would do the same job with
//       zero firmware involved; this project uses a GPIO instead so the
//       enable line is explicitly initialized (same "known safe starting
//       state at boot" philosophy as relays_init() forcing every relay
//       OFF, rather than trusting an unconfigured pin's power-up float
//       state) and so a future safety interlock could pull it low in
//       software without new wiring, if one's ever added -- none exists
//       yet; this is "always high," not an active safety check.
//
// WHY D13 SPECIFICALLY: confirmed free in 00-Pin-Map-Reference.md's
//       "What's still free" list before picking it -- it drives the
//       Giga's onboard LED when used as a plain GPIO, which is harmless
//       here (the LED will just light up, not a conflict with anything).
// ---------------------------------------------------------------------------
#define BUCK_ENABLE_PIN 13

// WHY THESE REUSE TIM8_CLOCK_HZ'S MEASURED VALUE, NOT A FRESH GUESS: TIM1
// and TIM8 are both "APB2 group" timers on the STM32H7 clock tree, which
// share the same timer-kernel-clock doubling rule described above for
// TIM8 -- so TIM1's actual kernel clock should also be 240MHz. This is a
// reasonable inference from the chip's documented clock architecture
// (not a per-pin fact that varies, unlike the AF number in
// BuckConverter.cpp), but it has NOT been independently measured on TIM1
// the way TIM8_CLOCK_HZ was. Confirm with the same kind of diagnostic
// sketch used for TIM8 before fully trusting the resulting frequency.
#define BUCK_PWM_PERIOD_TICKS (TIM8_CLOCK_HZ / BUCK_PWM_FREQUENCY_HZ)   // 2400 ticks per period, same math as the boost converter
#define BUCK_PWM_ARR_VALUE    (BUCK_PWM_PERIOD_TICKS - 1)               // Timer counts 0..ARR, so ARR = period - 1

// ---------------------------------------------------------------------------
// BLOCK 30: buck converter -- CV regulation target
//
// WHAT: The buck stage's control target -- NOT a symmetric CC-then-CV
//       charge profile like the boost converter's battery charging.
//       BuckController.cpp holds 5.0V as the moment-to-moment target,
//       whatever current that takes, determined entirely by what's
//       plugged into the load bus.
//
// HOW:  BUCK_TARGET_VOLTAGE_V = 5.0 matches the block diagram's 12.8V->5V
//       load bus (the LTspice sim's ~4.7-4.8V settled output reflects
//       diode/inductor losses at that specific operating point -- 5.0V is
//       the real target, not the lossy sim result).
//
// UPDATED 2026-11-23 -- NO MORE SOFT CURRENT CEILING: this used to also
//       define BUCK_CC_CEILING_A, a software cap that backed off duty
//       early once load current reached it, regardless of how far below
//       5.0V the voltage still was. Bench testing with the actual demo
//       loads showed that ceiling (first 2.0A, then raised to 3.0A)
//       binding before voltage ever reached 5.0V -- it settled short at
//       ~3.7V/2.0A, then ~4.3V/3.0A. The user confirmed the real loads
//       are rated for 5V and the higher current that implies, and asked
//       for the current to not be limited at all, so the soft ceiling
//       was removed entirely from BuckController.cpp -- see
//       BuckController.h/.cpp. BUCK_HARD_LIMIT_MAX_CURRENT_A below is now
//       the ONLY thing that can still stop this loop from reaching
//       5.0V, and it's a hard fault (full shutdown), not a graceful cap.
//
// WHY THIS MEANS A COMPONENT CHANGE, NOT JUST A FIRMWARE NUMBER: the
//       1N5819 diode in the current LTspice sim is only rated ~1A --
//       undersized even for BUCK_HARD_LIMIT_MAX_CURRENT_A (now back down
//       to 3.0A, see BLOCK 33 below). Swap it for an SB540 (5A/40V,
//       already used elsewhere in this project for the solar/wind
//       isolation diodes -- comfortably rated above 3.0A) before
//       trusting this on real hardware. This constant describes what
//       the FIRMWARE should target; it doesn't by itself make the
//       current hardware capable of delivering it.
// ---------------------------------------------------------------------------
#define BUCK_TARGET_VOLTAGE_V 5.0

// ---------------------------------------------------------------------------
// BLOCK 33: buck converter -- stabilizing control-loop tuning and hard
// safety limits, same layered pattern as the boost converter's CHARGE_*
// constants (Block 7) and HARD_LIMIT_* constants (Block 16).
//
// WHAT: BUCK_STEP_COARSE_PERCENT/BUCK_STEP_FINE_PERCENT/BUCK_FINE_THRESHOLD_V/
//       BUCK_DEADBAND_V tune HOW the control loop approaches
//       BUCK_TARGET_VOLTAGE_V: a bigger step while far from target (gets
//       there quickly), a smaller step once close (avoids overshoot), and
//       a deadband right at target where duty is left alone completely
//       (so it actually settles instead of perpetually correcting by at
//       least one step forever). BUCK_HARD_LIMIT_MAX_VOLTAGE_V/
//       BUCK_HARD_LIMIT_MAX_CURRENT_A are the absolute ceiling, independent
//       of the control loop, that trips a latched fault.
//
// HOW:  These exact step/deadband values were bench-validated on a
//       standalone Uno test rig (Buck_Converter_Test.ino) targeting the
//       same 5.0V this project's real buck stage targets -- confirmed on
//       real hardware to settle cleanly instead of oscillating, so they
//       transfer directly rather than being a fresh guess. The hard
//       limits are NOT bench-validated -- they're placeholders.
//       UPDATED 2026-11-23: there is no more software CC ceiling to size
//       these against (removed from BuckController.cpp at the user's
//       request -- see BLOCK 30 above), so BUCK_HARD_LIMIT_MAX_CURRENT_A
//       is now a standalone safety backstop rather than "ceiling + 50%".
//       UPDATED AGAIN 2026-11-23: lowered from 4.5A to 3.0A at the
//       user's explicit request, as a hard cutoff, not a graceful cap --
//       real bench current at the 5.0V target was already ~4.2A, so
//       this means normal operation at full target voltage under real
//       load WILL trip this fault and shut the buck stage down, rather
//       than settling at a lower voltage. That's the deliberate tradeoff
//       of a hard limit below what the real load actually draws: TUNE
//       this (or bring back a graceful ceiling in BuckController.cpp)
//       once the real load's actual current draw is something this
//       project wants to run at continuously, not just protect against.
//       5.0V target -> 6.0V hard limit on voltage is unchanged.
//
// WHY A SEPARATE DEADBAND/STEP SCHEME FROM THE BOOST CONVERTER'S: the
//       boost converter's CHARGE_DUTY_STEP_PERCENT is a single fixed
//       step with no deadband -- it has the same steady-state ripple
//       this scheme was specifically built to avoid. Rather than giving
//       boost the same upgrade here (a separate, deliberate choice, not
//       an oversight), this keeps the buck stage's refinement scoped to
//       where it was actually proven out on the bench first.
// ---------------------------------------------------------------------------
#define BUCK_STEP_COARSE_PERCENT   0.5
#define BUCK_STEP_FINE_PERCENT     0.1
#define BUCK_FINE_THRESHOLD_V      0.2
#define BUCK_DEADBAND_V            0.02

// WHAT: BUCK_STEP_INTERVAL_MS -- the minimum time between duty-cycle
//       steps, separate from the step SIZE above.
// WHY:  loop() runs far faster than this control loop needs -- without
//       a time-based floor, a full 0-80% ramp (160 steps at
//       BUCK_STEP_COARSE_PERCENT) completes within a tiny fraction of a
//       second on the Giga's much faster clock, which looks and behaves
//       like an instant jump to full output rather than a ramp (this
//       same unthrottled code looked fine on the much slower UNO, since
//       its own loop() speed happened to space the steps out). Set to
//       100ms to exactly match CONTROL_INTERVAL_MS from the
//       bench-validated UNO rig (Buck_Converter_Test.ino) -- same
//       real-world pacing that was already proven to settle cleanly on
//       real hardware, not a fresh guess.
// HOW:  Gates buckController_update()'s actual stepping logic, NOT
//       buckController_checkHardLimits() -- that still runs every single
//       loop() pass, completely unthrottled, same as always. Only the
//       cosmetic/comfort pacing of normal regulation is slowed down;
//       the independent safety net is not.
#define BUCK_STEP_INTERVAL_MS      100

#define BUCK_HARD_LIMIT_MAX_VOLTAGE_V 6.0
// BUCK_HARD_LIMIT_MAX_CURRENT_A -- REMOVED FROM ENFORCEMENT 2026-11-24:
// buckController_checkHardLimits() (BuckController.cpp) no longer checks
// current at all, at the user's explicit request, now that more loads
// have been added and their combined draw is expected to exceed this
// value. Left defined only as a record of the old number in case current
// limiting is ever reintroduced -- nothing in the firmware reads it any
// more.
#define BUCK_HARD_LIMIT_MAX_CURRENT_A 3.0
#define BUCK_MAX_DUTY_PERCENT         80.0   // Same safety ceiling and reasoning as the boost converter's CHARGE_MAX_DUTY_PERCENT

// ---------------------------------------------------------------------------
// BLOCK 31: WiFi dashboard -- network credentials, server port, and login
//
// WHAT: The WiFi network the Giga joins, the port its status dashboard
//       listens on, and the username/password gating access to it.
//
// HOW:  Fill in WIFI_SSID/WIFI_PASSWORD with your actual network before
//       uploading -- same as WiFi_Giga_Test.ino, which is where this
//       library (WiFi.h) and this exact connection approach were first
//       verified in isolation before being ported into the real firmware
//       here. WEB_DASHBOARD_PORT 80 is the default HTTP port, so the
//       dashboard is reachable by just typing the Giga's IP address into
//       a browser with nothing extra appended. DASHBOARD_USERNAME/
//       DASHBOARD_PASSWORD gate every request (viewing AND relay control)
//       behind the browser's own built-in HTTP Basic Auth login prompt --
//       WebDashboard.cpp checks these before serving anything.
//
// WHY:  This is a local-network-only feature (same room/lab during a
//       demo), so hardcoded credentials are an accepted simplification
//       here, not an oversight -- same reasoning already applied to the
//       relay module's wiring in 01-Wiring-and-Assembly.md. Don't commit
//       your real WiFi password or dashboard password if this project's
//       repo is ever made public.
//
// WHY REMOTE RELAY CONTROL, BEYOND THE PRODUCT SPECIFICATION'S SCOPE:
//       the Product Specification's Safety section only covers the
//       formally-documented system; this dashboard's relay control is an
//       explicit extra the team chose to add beyond that scope, accepted
//       with the understanding that it isn't a reviewed/documented
//       requirement. It reuses loadControl_setDesired() -- the exact same
//       call the touchscreen's own relay buttons make -- so a remote
//       toggle can't do anything the touchscreen couldn't already do, and
//       duty cycle remains untouched here, still touchscreen-only.
//
// THIS IS STILL UNVERIFIED ON REAL HARDWARE: the WiFi.h library's API
//       (WiFi.begin(), WiFiServer, WiFiClient) is assumed correct based on
//       Arduino's own documentation and the standalone WiFi_Giga_Test.ino
//       sketch, but that sketch itself has not yet been confirmed working
//       on the actual board (hardware wasn't available at the time it was
//       written). Treat this module the same way BoostConverter.cpp's
//       TIM8 code was treated before its own oscilloscope confirmation --
//       plausible, not yet proven.
// ---------------------------------------------------------------------------
// UPDATED 2026-11-24: now a short LIST of candidate networks instead of
// one fixed SSID/password -- attemptWifiConnect() (WebDashboard.cpp)
// tries each in order and stops at the first one that actually connects,
// then prints which one it joined over Serial. Useful when switching
// between e.g. a phone hotspot and a home router without reflashing: the
// board just picks whichever one is actually in range, and whoever's
// running the monitoring laptop/phone joins THAT network (check the
// Serial Monitor at boot to see which one won). Leave a slot's SSID as
// "" (empty) if you only want to configure one network -- it's skipped.
#define WIFI_SSID_1        "Redmi"
#define WIFI_PASSWORD_1    "ashok123"
#define WIFI_SSID_2        "Avash"
#define WIFI_PASSWORD_2    "87654321"
#define WIFI_HOSTNAME      "UWBG-PowerConverter"   // Shown as the connected device's name on the hotspot/router side (DHCP hostname) -- MbedSocketClass::setHostname(), called before WiFi.begin()

// UPDATED 2026-11-23: replaced the old bounded "give up after N attempts"
// scheme with an unbounded retry loop -- see
// webDashboard_init()/wifiConnect_update() in WebDashboard.cpp. A
// hotspot connection can be flaky for reasons outside this firmware's
// control (e.g. an iPhone hotspot band-steering between 2.4GHz/5GHz per
// attempt) -- giving up permanently after 3 tries meant a bad roll of
// that dice could strand the dashboard until a manual reset, for a
// feature that's explicitly a bonus view, not required operation.
//
// WIFI_TIMEOUT_MS feeds WiFi.setTimeout() -- this library's WiFi.begin()
// is NOT async (confirmed by reading WiFi.cpp: it calls the underlying
// wifi_if->connect(), which blocks until success/failure/this timeout).
// The library's own default is only 7000ms, which was too short for a
// real handshake against a phone hotspot (confirmed on the bench) -- it
// was first raised to 15000ms to fix that.
//
// LOWERED 2026-11-24 from 15000 to 10000: while WiFi.begin() blocks,
// EVERYTHING in loop() is frozen -- including the hard-limit safety
// checks, thermal protection, and the fault-driven relay shutdown. With
// 2 candidate networks (Config.h's WIFI_SSID_1/2), a worst-case
// reconnect attempt (both fail) used to freeze the entire control loop
// for up to 30 seconds with zero safety monitoring running at all. This
// is a deliberate, partial mitigation, not a fix -- the real fix would
// move the control loop to the GIGA's second CPU core so WiFi can never
// touch it at all (a much bigger restructuring, not done here). Picked
// 10000ms specifically because it's still comfortably above the
// 7000ms default already shown to be too short, while cutting the
// worst-case blind window to 20s (down from 30s) -- a real trade, not a
// free win: shortening this further risks reintroducing the original
// false "can't connect" failures this value was raised to fix in the
// first place.
#define WIFI_TIMEOUT_MS          10000   // How long ONE connection attempt (WiFi.begin() itself) is allowed to block before giving up
#define WIFI_RETRY_INTERVAL_MS   20000   // How long to wait after a failed attempt before trying again -- repeats forever, not a bounded count
#define WEB_DASHBOARD_PORT 80
#define DASHBOARD_USERNAME "admin"
#define DASHBOARD_PASSWORD "uwbg2026"

#endif
