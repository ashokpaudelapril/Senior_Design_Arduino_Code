#ifndef BUCKCONVERTER_H
#define BUCKCONVERTER_H

// ---------------------------------------------------------------------------
// BUCK CONVERTER MODULE (public interface)
//
// WHAT: Controls the PWM signal driving the buck stage's gate driver
//       (12.8V battery -> 5V load bus, EPC2204 switch, per the validated
//       LTspice design). This module only sets up the PWM output itself;
//       the CV-with-a-ceiling logic that decides WHAT duty cycle to use
//       lives in BuckController -- same mechanism/policy split as
//       BoostConverter / ChargeController.
//
// HOW:  buck_init() also drives BUCK_ENABLE_PIN (D13) high once -- the
//       driver's separate hardware enable pin, see Config.h BLOCK 29a --
//       then configures a hardware timer for ~100kHz PWM on
//       BUCK_GATE_DRIVE_PIN (D1), starting at 0% duty cycle. On the Giga
//       R1 WiFi this is STM32's TIM1 Channel 2, configured directly via
//       STM32 HAL -- the same approach BoostConverter.cpp already proved
//       out for TIM8, since Mbed's PwmOut was confirmed too coarse
//       (~10% duty steps) for this project's resolution needs.
//       buck_setDutyCycle() is the only way other code changes the duty
//       cycle, and it clamps the input so nothing outside the module can
//       accidentally command an out-of-range value.
//
// WHY A SEPARATE TIMER FROM BoostConverter.cpp, NOT JUST A SECOND
//       CHANNEL ON TIM8: TIM1 and TIM8 are genuinely separate hardware
//       peripherals (not two channels of the same timer, the way the
//       boost converter's own channel 2 is one of several on TIM8).
//       Sharing one timer between two independent converter modules
//       would mean both files touching the same underlying init/config,
//       risking one module's code stepping on the other's channel. A
//       separate timer keeps boost and buck fully independent, same as
//       every other module boundary in this firmware.
//
// *** D1 / TIM1_CH2 IS NOT YET BENCH-VERIFIED. *** See the top of
//       BuckConverter.cpp for exactly what is and isn't confirmed, and
//       what to check before trusting this near a real gate driver.
// ---------------------------------------------------------------------------

void buck_init();
void buck_setDutyCycle(float dutyPercent);

#endif
