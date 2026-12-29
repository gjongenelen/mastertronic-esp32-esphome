#pragma once

// LIGHT_READ.a opts in to a recovery report in reply.a[13:10]. Older
// controllers still receive the original frame, including d = addr/id/count.
#define MT_LIGHT_DIAG_COOKIE 0x31544c4du
#define MT_LIGHT_DIAG_SHIFT 10u
#define MT_LIGHT_DIAG_MASK (15u << MT_LIGHT_DIAG_SHIFT)
enum MtLightDiagnosis {
  MT_LIGHT_NORMAL, MT_LIGHT_ZERO, MT_LIGHT_DISABLED, MT_LIGHT_SETTINGS,
  MT_LIGHT_NOT_READY, MT_LIGHT_BUS, MT_LIGHT_SETUP_FAILED, MT_LIGHT_RETRY_FAILED,
  MT_LIGHT_DEFAULTS
};
