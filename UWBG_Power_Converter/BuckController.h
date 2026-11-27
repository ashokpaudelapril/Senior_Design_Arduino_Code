#ifndef BUCKCONTROLLER_H
#define BUCKCONTROLLER_H

// ---------------------------------------------------------------------------
// BUCK CONTROLLER MODULE (public interface)
//
// WHAT: The control logic that decides what duty cycle the buck converter
//       should run at. Pure CV: always holds BUCK_TARGET_VOLTAGE_V (5.0V)
//       as the moment-to-moment target on the load bus, whatever current
//       that takes, determined entirely by whatever's plugged into the 4
//       demo loads. UPDATED 2026-11-23: this used to be "CV-with-a-
//       ceiling" (backed off voltage early to cap current at a software
//       limit below the real loads' actual rating) -- removed at the
//       user's request once the real loads were confirmed rated for 5V
//       and the higher current that implies, so regulation now always
//       targets the full 5.0V instead of settling short of it. The only
//       remaining current protection is the independent hard-limit fault
//       below -- there is no graceful soft cap anymore. See Config.h
//       BLOCK 30 for the full reasoning.
//
// HOW:  buckController_init() resets to a safe starting state.
//       buckController_update() runs one control step -- read the load
//       sensor, decide whether to raise or lower duty cycle, apply it via
//       BuckConverter. The voltage-regulation half uses the same
//       coarse-step/fine-step/deadband scheme already bench-validated on
//       Buck_Converter_Test.ino (same 5.0V target), not a fresh,
//       untested algorithm -- see Config.h BLOCK 33 for those tuning
//       constants and why they transfer directly.
//       buckController_getDutyCycle() reports the current commanded duty
//       cycle, for debug printing.
//
// WHY A SEPARATE MODULE FROM BuckConverter: same mechanism/policy split
//       as BoostConverter vs. ChargeController -- this module decides
//       WHAT duty cycle to use, BuckConverter just safely applies
//       whatever it's told. Keeps the "mechanism" (raw PWM) testable
//       independently of whether the control logic is correct, and
//       keeps the door open to swapping this simple step-based algorithm
//       for something more sophisticated later without touching
//       BuckConverter.cpp at all.
// ---------------------------------------------------------------------------

void buckController_init();
void buckController_update();
float buckController_getDutyCycle();

// ---------------------------------------------------------------------------
// WHAT: Forces the commanded duty back to a clean 0% -- same hardware
//       effect as a fault (buck_setDutyCycle(0.0)) but does NOT touch the
//       fault latch (faulted/faultReason stay exactly as they were).
//
// WHY:  BuckController runs continuously from boot, independent of
//       ChargeController -- it has no idea whether boost/charging is
//       actually running or stopped. If charging is stopped (or
//       faulted), ChargeController guarantees D25 is open and boost duty
//       is 0%, so there's genuinely no real power possible on the shared
//       boost-output/buck-input node -- but buckController_update() has
//       no way to know that, and will happily keep nudging duty up while
//       chasing whatever floating/noise voltage happens to be on that
//       disconnected node. Confirmed on the bench: duty crept up to
//       6.3% while charging was still stopped and nothing was really
//       connected. Left unaddressed, that non-zero duty would still be
//       sitting there the instant charging actually resumes and real
//       power arrives -- a sudden partial-duty jump instead of a clean
//       ramp from 0%, exactly the kind of inrush/spike risk this project
//       has been careful to avoid everywhere else.
//
// HOW:  The caller (UWBG_Power_Converter.ino's loop()) is the one place
//       that actually knows both ChargeController's and BuckController's
//       state, so IT decides when to call this instead of
//       buckController_update() -- see loop()'s own comment for the
//       exact condition. This function deliberately stays here in
//       BuckController.cpp, not as a dependency on ChargeController.h
//       inside this module, so Buck_Converter_Giga_Test.ino (which
//       never includes ChargeController at all) is unaffected.
// ---------------------------------------------------------------------------
void buckController_resetDuty();

// ---------------------------------------------------------------------------
// BLOCK 33a: fault latching -- same philosophy as
// ChargeController.h's BLOCK 10/16: a fault forces 0% duty and does NOT
// recover on its own. buckController_isFaulted()/getFaultReason() let
// other code (Serial printing, later the display) show this state to
// whoever's watching.
//
// buckController_checkHardLimits() is the independent absolute-limit
// check -- reads the load sensor directly and faults immediately if
// voltage exceeds BUCK_HARD_LIMIT_MAX_VOLTAGE_V, regardless of what
// buckController_update() just decided. Call it once per loop() pass,
// unconditionally, same as chargeController_checkHardLimits() -- it
// always has the final say.
//
// UPDATED 2026-11-24: current is deliberately NOT checked here any
// more -- removed at the user's explicit request once more loads were
// added and their combined draw was expected to exceed the old
// BUCK_HARD_LIMIT_MAX_CURRENT_A ceiling. There is now no current-based
// fault on the buck stage at all, soft (long since removed, see
// BuckController.cpp's module comment) or hard. Thermal protection
// (buck GaN switch overtemperature) is unaffected and still runs.
// ---------------------------------------------------------------------------

bool buckController_isFaulted();
const char* buckController_getFaultReason();
void buckController_checkHardLimits();

// ---------------------------------------------------------------------------
// WHAT: buckController_clearFault() clears the latched fault (faulted=
//       false, faultReason="") and zeroes duty -- added 2026-11-24
//       alongside chargeController_clearFault() (see its own, fuller
//       comment in ChargeController.h for why this is a real weakening
//       of the original physical-reset-only guarantee, not just a new
//       feature, and for the website confirmation dialog this is
//       gated behind).
//
// WHY NO remoteStopped-STYLE FORCING HERE: this module has no
//       remoteStop/remoteResume concept of its own -- it piggybacks on
//       ChargeController's via the main .ino's loop() (buckController_
//       resetDuty() runs instead of update() whenever ChargeController
//       is stopped or faulted). Clearing BOTH controllers' faults
//       together (see WebApi.cpp's /api/reset route) means
//       chargeController_clearFault() forcing remoteStopped=true
//       already keeps buck held at 0% too, with no separate flag needed
//       here.
// ---------------------------------------------------------------------------
void buckController_clearFault();

#endif
