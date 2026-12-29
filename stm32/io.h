#pragma once
#include "mt_io_wire.h"
#include "mastertronic_pi_positions.h"

// v2.4 timed jogs. Request/echo in b. Reply a bit 14 blocks starts while
// the drive is off and the MCU is checking the stationary syringe signal.
#define MT_JOG_CAP 0x1000u
#define MT_SETTLING 0x4000u

// MTIO v2.3. HELLO.b = 0xA000, check (reply.b & 0xA000) == 0xA000.
// START 0x05 channel 9: a=timeout 1..60000 ms, b=1 decreasing/2 increasing,
// c=absolute ADC target, d=lower mark, e=upper mark. Keep STATUS polling.
// c=d=e=0 still selects a timed jog (max 500 ms). No calibration is stored here.
// Read the low 5 input bits separately. For axis reports:
// elapsed_ms = ((reply.d >> 17) & 511) | ((reply.b & 0x0FE0) << 4).
// Reason 5 with no fault = first filtered crossing. Reason 1 with fault 0x20
// = target timeout. An explicit stop or loss of the link cancels the command.
#define MT_POSITION_CAP 0x2000u
#define MT_POSITION_MS_HI 0x0fe0u
// Detail in reply.d only for a refused position START in a v2.3 session.
enum MtPositionError {
  MT_POS_OK, MT_POS_DURATION, MT_POS_BOUNDS, MT_POS_TARGET, MT_POS_ADC,
  MT_POS_DIRECTION, MT_POS_UNSTABLE, MT_POS_ALREADY_THERE
};

uint32_t hw_inputs(void);
uint32_t hw_encoder(unsigned ch);
uint16_t hw_adc(void);
uint32_t hw_emitted(void);
void hw_drive(unsigned ch, uint32_t value, uint32_t count, uint32_t hz);
void hw_off(unsigned ch);
int hw_light(uint32_t *out);
int hw_line(unsigned row, const uint8_t *text);
void mt_tick(uint32_t now);
void mt_position_poll(uint32_t now);
void mt_setup_position(const volatile int32_t *words, void (*brake)(unsigned));
void mt_corrupt(void);
void mt_reply_status(MtFrame *rep, uint32_t now);
// Zero defers the response while the stationary syringe is sampled.
// Keep receiving STOP, DISARM and KILL during this interval.
int mt_request(const MtFrame *req, MtFrame *rep, uint32_t now);
int mt_finish_syringe(MtFrame *rep, uint32_t now);
