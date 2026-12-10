// light_schedule.h: daily light schedule and lamp controller.
// This file has no Arduino calls, so the tests can run it on a PC.
//
// For a local time, it gives the target room level (lux) and the maximum lamp
// output (cap, 0..1).
//
//   wake -> sunrise -> DAY -> real sunset -> EVENING -> sunset fade -> bedtime -> NIGHT (off)
//
#pragma once
#include <math.h>

enum Phase { PH_NIGHT, PH_WAKE_RAMP, PH_DAY, PH_EVENING, PH_WIND_DOWN };

static const char* phaseName(Phase p) {
  switch (p) {
    case PH_NIGHT:     return "NIGHT";
    case PH_WAKE_RAMP: return "SUNRISE";
    case PH_DAY:       return "DAY";
    case PH_EVENING:   return "EVENING";
    case PH_WIND_DOWN: return "SUNSET";
  }
  return "?";
}

struct ScheduleConfig {
  float latitude;      // degrees, north positive
  float longitude;     // degrees, east positive (London = -0.13)
  int   bedtimeMin;    // minutes after local midnight (22:00 = 1320)
  int   wakeMin;       // minutes after local midnight (07:00 = 420)
  int   windDownMin;   // sunset fade before bedtime (minutes)
  int   wakeRampMin;   // sunrise after wake time (minutes, 0 = no sunrise)
  int   eveningEaseMin;// time to go from dayLux to eveningLux after sunset (minutes)
  float dayLux;        // room level in the day
  float eveningLux;    // room level between sunset and the sunset fade
};

struct ScheduleOut {
  Phase phase;
  float targetLux;   // target room level
  float cap;         // maximum lamp output, 0..1
};

// ---------- helpers ----------
static inline int wrap1440(int m) { m %= 1440; return m < 0 ? m + 1440 : m; }

// Smooth 0..1 -> 0..1 (cosine ease in/out).
static inline float easeInOut(float p) {
  if (p <= 0) return 0;
  if (p >= 1) return 1;
  return 0.5f - 0.5f * cosf((float)M_PI * p);
}

// Sunset curve from 1 to 0. The curve is exponential, because the eye sees
// brightness on a log scale. A linear fade looks bright for too long.
static inline float sunsetCurve(float p) {
  if (p <= 0) return 1;
  if (p >= 1) return 0;
  const float k = 4.6f;                       // the curve ends at approx. 1 %
  return (expf(-k * p) - expf(-k)) / (1.0f - expf(-k));
}

// ---------- real sunset (NOAA method, accuracy approx. 2 min) ----------
// dayOfYear: 1..366. Returns sunset in minutes after UTC midnight.
static float sunsetUtcMinutes(int dayOfYear, float latDeg, float lonDeg) {
  const float d2r = (float)M_PI / 180.0f;
  float g = 2.0f * (float)M_PI / 365.0f * (dayOfYear - 1);   // fraction of the year
  float eqTime = 229.18f * (0.000075f + 0.001868f * cosf(g) - 0.032077f * sinf(g)
                           - 0.014615f * cosf(2 * g) - 0.040849f * sinf(2 * g));
  float decl = 0.006918f - 0.399912f * cosf(g) + 0.070257f * sinf(g)
             - 0.006758f * cosf(2 * g) + 0.000907f * sinf(2 * g)
             - 0.002697f * cosf(3 * g) + 0.00148f * sinf(3 * g);
  float lat = latDeg * d2r;
  float c = cosf(90.833f * d2r) / (cosf(lat) * cosf(decl)) - tanf(lat) * tanf(decl);
  if (c > 1) c = 1;     // polar night
  if (c < -1) c = -1;   // midnight sun
  float haDeg = acosf(c) / d2r;
  return 720.0f - 4.0f * (lonDeg - haDeg) - eqTime;
}

// ---------- the schedule ----------
// nowMin: local minutes after midnight. sunsetLocalMin: today's real sunset, local minutes.
static ScheduleOut computeSchedule(const ScheduleConfig& c, float nowMin, int sunsetLocalMin) {
  ScheduleOut o;
  int m = (int)nowMin;

  // 1) Night: from bedtime to wake time (also for bedtimes after midnight).
  int sinceBed = wrap1440(m - c.bedtimeMin);
  int nightLen = wrap1440(c.wakeMin - c.bedtimeMin);
  if (sinceBed < nightLen) { o.phase = PH_NIGHT; o.targetLux = 0; o.cap = 0; return o; }

  // Level without the sunrise and the sunset fade.
  float base = c.dayLux;
  Phase basePhase = PH_DAY;
  int sinceSunset = wrap1440(m - sunsetLocalMin);
  int sunsetToBed = wrap1440(c.bedtimeMin - sunsetLocalMin);
  if (sinceSunset < sunsetToBed) {                 // after sunset, before bedtime
    float p = c.eveningEaseMin > 0 ? sinceSunset / (float)c.eveningEaseMin : 1.0f;
    base = c.dayLux + (c.eveningLux - c.dayLux) * easeInOut(p);
    basePhase = PH_EVENING;
  }

  // 2) Sunset fade: the last windDownMin minutes before bedtime.
  float untilBed = (float)wrap1440(c.bedtimeMin - m) - (nowMin - m);  // includes seconds
  if (untilBed <= c.windDownMin) {
    float p = 1.0f - untilBed / (float)c.windDownMin;
    float f = sunsetCurve(p);
    o.phase = PH_WIND_DOWN; o.targetLux = base * f; o.cap = f; return o;
  }

  // 3) Sunrise: the first wakeRampMin minutes after wake time.
  float sinceWake = (float)wrap1440(m - c.wakeMin) + (nowMin - m);
  if (c.wakeRampMin > 0 && sinceWake < c.wakeRampMin) {
    float f = easeInOut(sinceWake / (float)c.wakeRampMin);
    o.phase = PH_WAKE_RAMP; o.targetLux = base * f; o.cap = f; return o;
  }

  o.phase = basePhase; o.targetLux = base; o.cap = 1.0f;
  return o;
}

// ---------- closed-loop lamp controller ----------
// Increase the lamp output when the room is darker than the target. Decrease it
// when the room is brighter. The controller uses the ratio target/measured, so it
// operates the same at 3 lux and at 300 lux. Call it once for each sensor reading.
struct LampController {
  float out = 0;            // 0..1
  float gain = 0.25f;       // step size for each reading
  float deadband = 0.10f;   // ignore errors less than 10 %
  float minOn = 0.01f;      // below this output, the lamp is off

  // fadeOnly = true during the sunset fade. The lamp can only become dimmer.
  float update(float measuredLux, float targetLux, float cap, bool fadeOnly = false) {
    if (targetLux <= 0.05f || cap <= 0) { out = 0; return out; }
    float prev = out;
    float e = logf((targetLux + 0.5f) / (measuredLux + 0.5f));   // +0.5 prevents log(0)
    if (e >  1) e =  1;
    if (e < -1) e = -1;
    if (fabsf(e) > deadband) {
      if (out <= 0) {
        if (e > 0 && !fadeOnly) out = minOn;   // start at the lowest level
      } else {
        out *= expf(gain * e);
        if (out < minOn && !fadeOnly) out = 0; // daylight is sufficient
      }
    }
    if (out > cap) out = cap;
    if (out > 1) out = 1;
    if (fadeOnly && out > prev) out = prev;
    return out;
  }
};

