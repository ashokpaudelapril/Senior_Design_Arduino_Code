// ---------------------------------------------------------------------------
// BUCK CONVERTER MODULE (implementation)
//
// *** READ THIS BEFORE TRUSTING THIS NEAR A REAL GATE DRIVER ***
//
// What IS confirmed (official Arduino source, ArduinoCore-mbed's GIGA
// variant.cpp): Arduino pin D1 is STM32 pin PA9. This project's firmware
// doesn't use Serial1 (USART1, PA9's default peripheral) anywhere, so
// reconfiguring PA9 for TIM1 instead doesn't conflict with anything else
// here.
//
// What is NOT independently confirmed: the GPIO_AF_TIM1 alternate-function
// number used below to route PA9 to TIM1 Channel 2. AF1 is used here
// because it's the standard, extremely consistent STM32F4/F7/H7-family
// convention for TIM1 on pins PA8-PA11 -- the same kind of well-known
// pattern as TIM8's AF3 on PJ10, used (and scope-confirmed) in
// BoostConverter.cpp. But unlike that PJ10/AF3 mapping, this specific
// PA9/AF1/TIM1_CH2 combination could not be verified against ST's actual
// STM32H747XI datasheet (DS12110) or reference manual (RM0433) before
// this was written. CONFIRM AGAINST THOSE DOCUMENTS, OR JUST FLASH THIS
// AND CHECK D1 ON A SCOPE FOR A CLEAN 100kHz SQUARE WAVE, before trusting
// it anywhere near the real gate driver -- exactly the same two-step
// validation (try it, then scope-confirm) that BoostConverter.cpp's own
// TIM8 code went through before it was trusted.
//
// WHAT: Drives the gate-driver PWM pin for the buck stage. buck_init()
//       sets a safe starting state; buck_setDutyCycle() is the only way
//       to change it. Structurally identical to BoostConverter.cpp --
//       same HAL calls, same gotchas (the MOE bit below), just a
//       different timer/pin/GPIO port.
//
// HOW:  See BoostConverter.cpp's own header comment for the full
//       explanation of why direct STM32 HAL register config is used
//       instead of Mbed's PwmOut (confirmed too coarse -- ~10% duty
//       steps -- for this project's resolution needs). Everything said
//       there applies here too; this module exists as its own file
//       (rather than a second channel inside BoostConverter.cpp) because
//       TIM1 is a genuinely separate hardware peripheral from TIM8, not
//       a second channel of the same one -- see BuckConverter.h for why
//       that separation matters.
// ---------------------------------------------------------------------------

#include <Arduino.h>
#include "BuckConverter.h"
#include "Config.h"

extern "C" {
#include "stm32h7xx_hal.h"   // Direct timer/GPIO register access -- not available through Arduino's own API
}

static TIM_HandleTypeDef htim1;   // Kept private to this module -- nothing outside needs to know a timer handle exists

void buck_init() {
  // Buck driver's hardware enable pin -- see Config.h BLOCK 29a for why
  // this is a GPIO held high rather than a direct wire to the driver's
  // VDD. Set once, here, and never changed elsewhere.
  pinMode(BUCK_ENABLE_PIN, OUTPUT);
  digitalWrite(BUCK_ENABLE_PIN, HIGH);

  // --- Enable the clocks for the GPIO port and the timer itself ---
  __HAL_RCC_GPIOA_CLK_ENABLE();   // Pin D1 is physically pin PA9 on the STM32H747 (confirmed -- see header comment)
  __HAL_RCC_TIM1_CLK_ENABLE();    // Peripherals are clock-gated off by default on STM32 -- must enable before use

  // --- Configure PA9 as TIM1_CH2's alternate-function output ---
  GPIO_InitTypeDef gpio = {0};
  gpio.Pin = GPIO_PIN_9;
  gpio.Mode = GPIO_MODE_AF_PP;              // Alternate function, push-pull (the pin is driven by the timer, not by us directly)
  gpio.Pull = GPIO_NOPULL;
  gpio.Speed = GPIO_SPEED_FREQ_VERY_HIGH;   // Needed so the pin can cleanly switch at 100kHz
  gpio.Alternate = GPIO_AF1_TIM1;           // *** UNVERIFIED against the datasheet -- see header comment ***
  HAL_GPIO_Init(GPIOA, &gpio);

  // --- Configure TIM1's base timing: same 240MHz-derived period math as TIM8 (see Config.h BLOCK 29) ---
  htim1.Instance = TIM1;
  htim1.Init.Prescaler = 0;                              // No division -- use the full (inferred) 240MHz
  htim1.Init.CounterMode = TIM_COUNTERMODE_UP;
  htim1.Init.Period = BUCK_PWM_ARR_VALUE;                // 2399 -- sets the 100kHz frequency
  htim1.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
  htim1.Init.RepetitionCounter = 0;                      // Required field for advanced timers (TIM1/TIM8), unused here
  htim1.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;
  HAL_TIM_PWM_Init(&htim1);

  // --- Configure Channel 2 for standard PWM (high while counter < compare value) ---
  TIM_OC_InitTypeDef channelConfig = {0};
  channelConfig.OCMode = TIM_OCMODE_PWM1;
  channelConfig.Pulse = 0;                               // Start at 0% duty -- safe default, switch off
  channelConfig.OCPolarity = TIM_OCPOLARITY_HIGH;
  channelConfig.OCNPolarity = TIM_OCNPOLARITY_HIGH;      // Required field even though the complementary output is unused
  channelConfig.OCFastMode = TIM_OCFAST_DISABLE;
  channelConfig.OCIdleState = TIM_OCIDLESTATE_RESET;
  channelConfig.OCNIdleState = TIM_OCNIDLESTATE_RESET;
  HAL_TIM_PWM_ConfigChannel(&htim1, &channelConfig, TIM_CHANNEL_2);

  HAL_TIM_PWM_Start(&htim1, TIM_CHANNEL_2);

  // TIM1/TIM8 are "advanced control" timers -- unlike general-purpose timers, they have a
  // master output-enable bit (BDTR.MOE) that must be set, or no signal reaches the pin at
  // all even though everything above is configured correctly. HAL_TIM_PWM_Start() normally
  // sets this automatically; it's explicitly re-asserted here as a safety net against this
  // specific, well-known gotcha for these two timers -- same reasoning as BoostConverter.cpp.
  __HAL_TIM_MOE_ENABLE(&htim1);

  buck_setDutyCycle(0.0);   // Redundant with Pulse=0 above, but explicit: confirm 0% as the starting state
}

void buck_setDutyCycle(float dutyPercent) {
  if (dutyPercent < 0.0)   dutyPercent = 0.0;    // Clamp: never allow negative duty cycle
  if (dutyPercent > 100.0) dutyPercent = 100.0;  // Clamp: never allow more than 100% duty cycle

  uint32_t compareValue = (uint32_t)(dutyPercent / 100.0 * BUCK_PWM_PERIOD_TICKS);  // Convert 0-100% into a 0-2400 tick count
  __HAL_TIM_SET_COMPARE(&htim1, TIM_CHANNEL_2, compareValue);                        // Timer compares its count to this value each cycle
}
