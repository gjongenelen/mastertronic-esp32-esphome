#pragma once
#include <stdint.h>

// Negotiated independently from jog and legacy position feedback.
// HELLO.c carries the request and its echo. MOVE.a selects the target.
// MOVE.b must repeat the cookie. Only an empty syringe move sets MOVE.c.
#define MT_MOVE 12u
#define MT_MOVE_COOKIE 0x31564f4du
// HELLO.e requests a HELLO.c echo for an empty stroke with B alone.
// Older boards ignore HELLO.e.
#define MT_RINSE_COOKIE 0x324e4952u
// HELLO.b requests filtered recipe strokes along with HELLO.e=RIN2.
// Only an explicit HELLO.c echo permits this alternate syringe MOVE.b.
// Manual moves and old peers continue to use MT_MOVE_COOKIE.
#define MT_RECIPE_REQUEST 0x0400u
#define MT_RECIPE_COOKIE 0x31525953u
// Bind a stroke to its intended direction even if a newer ADC sample
// crosses the target between the ESP32 decision and the STM32 command.
#define MT_RECIPE_PUSH 0x32525953u
// Only a SYR3 HELLO.c reply permits SYR3 in MOVE.b for a relative
// dispense at Chamber. A SYR1 reply keeps the original push profile.
#define MT_TITRATE_REQUEST 0x0200u
#define MT_TITRATE_COOKIE 0x33525953u
// Positioning sessions without the v2.3 elapsed-time extension only.
// Reply b keeps the five raw contact bits, including the real PB13 level.
#define MT_DOWN_CAP 0x0020u
#define MT_Y_LOCK 0x0040u
#define MT_STATION_SHIFT 7u
#define MT_INDEXED 0x0200u
#define MT_DOWN_REACHED 0x0400u
// HELLO.d opts in. Reply c (except HELLO) holds 20 stepper bits (at
// most 600,000 pulses/run) and 12 Y encoder bits. No change for old peers.
// Y Down MOVE.d is the taught edge count, MOVE.e binds it to X station 1..3.
#define MT_DEPTH_COOKIE 0x31504544u
#define MT_DEPTH_CAP 0x0800u
// Only in a depth-capable HELLO reply. Legacy elapsed-time sessions use
// the same bit and cannot negotiate depth. Empty MOVE.d/e time B/C in ms.
#define MT_DRAIN_CAP 0x2000u
#define MT_DRAIN_MASK (MT_BIT(MT_B)|MT_BIT(MT_C))
#define MT_STEP_BITS 20u
#define MT_STEP_MASK ((1u<<MT_STEP_BITS)-1u)
#define MT_DEPTH_UNKNOWN 4095u
#define MT_NEEDLE_FLAGS (MT_DOWN_CAP|MT_Y_LOCK|(3u<<MT_STATION_SHIFT)|MT_INDEXED|MT_DOWN_REACHED|MT_DEPTH_CAP)
enum MtMoveResult {
  MT_MOVING, MT_ARRIVED, MT_CANCELLED, MT_NO_EDGE, MT_NO_TRAVEL, MT_UNEXPECTED_CONTACT,
  MT_RAISE_Y, MT_BAD_CALIBRATION, MT_ADC_INVALID, MT_OUTSIDE_TARGET, MT_TIME_LIMIT,
  MT_SELECT_STATION, MT_SELECT_VIAL
};
static inline uint32_t mt_move_report(unsigned ch,unsigned target,unsigned result) {
  return 0x8e000000u|(ch<<20)|(result<<16)|target;
}
