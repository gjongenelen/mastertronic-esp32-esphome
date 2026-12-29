#pragma once
#include <stdint.h>
#include <stddef.h>
#include "mastertronic_pi_positions.h"

// Pi replacement, MTIO v2 with optional v2.1 and v2.2 reports. Both endpoints are little endian.
enum MtOp { MT_HELLO=1, MT_STATUS, MT_ARM, MT_CLEAR, MT_START, MT_STOP, MT_KILL, MT_LIGHT_READ, MT_LINE, MT_DISARM, MT_PUMPS };
enum MtChannel { MT_STEP, MT_A, MT_B, MT_C, MT_MIX, MT_LED, MT_X, MT_Y, MT_TRAY, MT_SYR, MT_COUNT };
enum MtResult { MT_OK, MT_REJECT, MT_BUSY, MT_SESSION, MT_RANGE, MT_IO_ERR };
enum MtFault { MT_LEAK=1, MT_LOST=2, MT_CORRUPT=4, MT_TIMEOUT=16, MT_LIMIT=32 };
enum MtInput { MT_WET=1, MT_X_SW=2, MT_Y_SW=4, MT_HOME=8, MT_INDEX=16 };
// v2.1 status extension. Legacy v2 leaves d zero on STATUS and ARM.
enum MtAxisReason { MT_AXIS_NONE, MT_AXIS_TIME, MT_AXIS_EDGE, MT_AXIS_OTHER,
                    MT_AXIS_ADC_RANGE, MT_AXIS_ADC_DELTA, MT_AXIS_STALL, MT_AXIS_CANCEL };
#define MT_AXIS_CAP 0x80000000u
#define MT_AXIS_MAX_MS 500u
#define MT_CONTACTS (MT_X_SW|MT_Y_SW|MT_INDEX|MT_HOME)
// HELLO.b requests the v2.2 feedback flags. They are separate from the input pins.
#define MT_SYR_FEEDBACK 0x8000u
#define MT_ADC_STABLE 0x4000u
// v2.4 timed jogs. Capability in b, stationary syringe check in reply a.
#define MT_JOG_CAP 0x1000u
#define MT_SETTLING 0x4000u
#define MT_SIGNATURE 0x324F494Du
#define MT_ARMED 0x8000u
#define MT_BIT(i) (1u << (i))

typedef struct {
  uint8_t m0, m1, op, channel;
  uint32_t session, seq;
  uint32_t a,b,c,d,e;
  uint16_t result, crc;
} MtFrame;
typedef char MtCheckSize[sizeof(MtFrame)==36 ? 1 : -1];

#define MT_PUMP_MASK 0x0fu
#define MT_MAX_MS 60000u

// One record per output. A zero pulse count selects a timed stepper run.
typedef struct {
  uint32_t duration_ms, value, pulses, hz;
} MtDrive;

static inline int mt_valid_drive(unsigned ch, MtDrive v) {
  if (ch>=MT_COUNT || !v.duration_ms || v.duration_ms>MT_MAX_MS || !v.value) return 0;
  if (ch==MT_STEP)
    return v.value<=2 && v.hz>=500 && v.hz<=10000 && v.pulses<=120000 &&
           v.duration_ms>=3 && (!v.pulses || v.duration_ms*v.hz>=v.pulses*1000u+5u*v.hz);
  if (v.pulses || v.hz) return 0;
  if (ch<=MT_C) return v.value<=(ch==MT_A ? 2u : 1u);
  if (ch==MT_MIX) return v.value<=33 && v.duration_ms<=30000;
  if (ch==MT_LED) return v.value<=3 && v.duration_ms<=30000;
  return v.value<=2 && v.duration_ms<=MT_AXIS_MAX_MS;
}

// MT_PUMPS: selected bits 0..3, reverse bits 4..7, four separate durations.
// The step field has room for Hz in its high half. Unselected fields must be zero.
static inline int mt_unpack_pumps(const MtFrame *q, MtDrive v[4]) {
  const unsigned select=q->channel & MT_PUMP_MASK, reverse=q->channel>>4;
  const uint32_t ms[4]={q->a&65535u,q->b,q->c,q->d};
  if (!select || (reverse & ~select) || (!(select&1) && (q->a || q->e))) return 0;
  for (unsigned i=0;i<4;i++) {
    if (!(select & MT_BIT(i))) {
      if (ms[i]) return 0;
      continue;
    }
    v[i].duration_ms=ms[i];
    v[i].value=(reverse & MT_BIT(i)) ? 2u : 1u;
    v[i].pulses=i ? 0u : q->e;
    v[i].hz=i ? 0u : q->a>>16;
    if (!mt_valid_drive(i,v[i])) return 0;
  }
  return 1;
}

static inline uint16_t mt_crc(const MtFrame *p) {
  const uint8_t *bytes=(const uint8_t *)p;
  uint16_t crc=0xffff;
  for (size_t i=0; i<offsetof(MtFrame,crc); ++i) {
    crc ^= (uint16_t)bytes[i]<<8;
    for (unsigned j=0; j<8; ++j)
      crc=(uint16_t)((crc<<1)^((crc&0x8000) ? 0x1021 : 0));
  }
  return crc;
}
static inline void mt_pack(MtFrame *p) {
  p->m0=0xa5;
  p->m1=0x5a;
  p->crc=mt_crc(p);
}
typedef struct { MtFrame value; uint8_t n; } MtRx;
static inline int mt_byte(MtRx *rx, uint8_t v) {
  if (!rx->n && v!=0xa5) return 0;
  if (rx->n==1 && v!=0x5a) { rx->n=(v==0xa5); return 0; }
  ((uint8_t *)&rx->value)[rx->n++]=v;
  if (rx->n!=sizeof(MtFrame)) return 0;
  rx->n=0;
  return mt_crc(&rx->value)==rx->value.crc ? 1 : -1;
}
