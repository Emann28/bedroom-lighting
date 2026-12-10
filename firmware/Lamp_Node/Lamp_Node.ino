// Lamp_Node.ino: lighting node (ESP32-S3).
//
// This node controls the ceiling lights through the wall dimmer. A servo turns the
// dimmer knob. A solenoid pushes the dimmer button to switch the lights on or off.
// A VEML7700 sensor measures the room light. The node adds light only when the room
// is too dark.
//
// Daily schedule (see light_schedule.h):
//   wake time -> sunrise -> DAY -> real sunset -> EVENING -> sunset fade -> bedtime -> NIGHT
//
// Sleep modes from the server (topic bedroom/lamp/sleep):
//   auto        Follow the schedule. When the server is connected, the fade stops at
//               DIM_LUX and the server decides when to switch off. Without the server,
//               the lights go off at bedtime.
//   winddown    Dim to DIM_LUX.
//   nightlight  Go to NIGHT_LIGHT_LEVEL immediately.
//   off         Switch the lights off until the "until" time.
//
// The node also scans for the phone over BLE. It is the "desk" side of the phone check.
//
// Libraries: Adafruit VEML7700, ESP32Servo.
// Board: ESP32S3 Dev Module, partition scheme "Huge APP (3MB No OTA)",
// USB CDC On Boot disabled.
//
// Serial commands (115200 baud, "Newline" line ending):
//   s            Show the status.
//   c            Calibrate: step the lamp from 0 to 100 % and show the lux at each step.
//   m 50         Set the lamp to 50 % (manual mode).
//   a            Go back to automatic mode.
//   z off        Simulate a sleep mode from the server (auto, winddown, off, nightlight).
//   t 21:00      Set the clock to 21:00.  t: use the real clock again.
//   x 30         Make the clock run 30 times faster.
//   b 22:30      Set the bedtime.
//   w 07:00      Set the wake time.
//   r 0 / r 1    Switch the radar feature off / on.
//   p 0          Simulate 0 people in the room.  p: use the real radar again.
//   k / k 400    Push the solenoid once (150 ms, or 400 ms).
//
// Test mode: set TEST_MODE to 1. The node does not use Wi-Fi. The clock starts at 20:55
// and runs 30 times faster.

#include <Wire.h>
#include <WiFi.h>
#include <time.h>
#include "Adafruit_VEML7700.h"
#include "light_schedule.h"
#include "bedroom_net.h"

// ===================== SETTINGS =====================
#define TEST_MODE 0        // 1 = test clock without Wi-Fi. 0 = normal use.

const char* TZ_INFO   = "GMT0BST,M3.5.0/1,M10.5.0";   // UK time, with BST
const char* HOSTNAME  = "bedroom-lamp";
// Wi-Fi and MQTT logins are in secrets.h. Git does not track this file.
// Copy secrets.example.h to secrets.h and fill it in.
#include "secrets.h"
const char* MQTT_USER = "lamp";

// Default settings. The app can change bedtime, wake time and fade length.
// The node saves these in flash. Saved values replace the values below.
ScheduleConfig cfg = {
  51.51f,     // latitude (city level is sufficient for sunset times)
  -0.13f,     // longitude (east positive)
  22 * 60,    // bedtime      22:00
  7 * 60,     // wake time    07:00
  60,         // sunset fade before bedtime (minutes)
  30,         // sunrise after wake time (minutes, 0 = off)
  90,         // time to go from day level to evening level after sunset (minutes)
  50.0f,      // dayLux: room level in the day
  25.0f,      // eveningLux: room level after dark, before the sunset fade
};

#define SDA_PIN 8
#define SCL_PIN 9

// Servo on the dimmer knob. Use 'm 0' and 'm 100' to check the angles.
// 0 deg must be the minimum end of the dimmer, because the solenoid pushes the button
// at 0 deg (PUSH_ANGLE). If the knob turns the wrong way, turn the servo around.
// Do not swap these values.
const int SERVO_PIN        = 4;
const int SERVO_OFF_ANGLE  = 0;     // minimum brightness
const int SERVO_FULL_ANGLE = 180;   // full brightness

// Push solenoid on the dimmer button. A MOSFET switches the coil, with a flyback diode
// across it. HIGH = coil on. Do not connect the coil directly to the pin.
const int      SOLENOID_PIN      = 5;
const uint32_t SOLENOID_PULSE_MS = 150;  // push duration

// The node saves the servo angle in flash. After a restart, the lamp goes back to the
// same angle. A save occurs when the angle has not changed for SAVE_AFTER_STILL_MS,
// and not more than once every SAVE_MIN_GAP_MS.
const uint32_t SAVE_AFTER_STILL_MS = 5000;
const uint32_t SAVE_MIN_GAP_MS     = 60000;

// To switch on or off: move to PUSH_ANGLE, wait, push the button, wait.
const int      PUSH_ANGLE      = 0;
const uint32_t PUSH_SETTLE_MS  = 900;    // time for the servo to move 180 deg
const uint32_t PUSH_AFTER_MS   = 300;

// Room level for wind-down. Also the lowest fade level when the server is connected.
const float DIM_LUX = 10.0f;
// Night light level (0..1). The lamp goes to this level immediately.
const float NIGHT_LIGHT_LEVEL = 0.15f;

// People count from the sensor node (MQTT).
#define USE_RADAR 1                       // 0 = ignore the people count
const uint32_t RADAR_TIMEOUT_MS = 30000;  // ignore the radar after this time without data

#if TEST_MODE
const uint32_t READ_INTERVAL_MS   = 500;    // faster, for the fast test clock
const uint32_t STATUS_INTERVAL_MS = 2000;   // 1 test minute at x30
const int      TEST_START_MIN     = 20 * 60 + 55;
const float    TEST_SPEED         = 30.0f;
#else
const uint32_t READ_INTERVAL_MS   = 1000;
const uint32_t STATUS_INTERVAL_MS = 10000;
#endif
// ====================================================

#include <ESP32Servo.h>
#include <Preferences.h>
Servo dimmerServo;
int lastAngle = -1;

Preferences prefs;               // flash storage
int      savedAngle      = -1;   // angle in flash
uint32_t angleChangedMs  = 0;    // when the servo last moved
uint32_t lastSaveMs      = 0;

Adafruit_VEML7700 veml;
LampController lamp;

// Manual mode (app dial or 'm' command). Saved in flash.
bool     manualMode      = false;
float    manualLevel     = 0.5f;
float    savedManual     = -1;
uint32_t manualChangedMs = 0;

// Radar feature on/off (app switch or 'r' command). Saved in flash.
bool radarEnabled = true;

// ---------- radar (people count from the sensor node) ----------
volatile int      radarPeople  = -1;   // last count, -1 = no data
volatile uint32_t lastRadarMs  = 0;    // time of the last sensor message
int   testPeople     = -1;             // 'p' command value, -1 = real radar
bool  wasEmpty       = false;          // true = lamp is off because the room is empty
float outBeforeEmpty = 0;              // level to use when a person comes back

bool radarLinkOk() {
  uint32_t last = lastRadarMs;
  return last != 0 && millis() - last < RADAR_TIMEOUT_MS;
}

// Number of people: the 'p' test value, then the radar, else -1 (unknown).
int currentPeople() {
  if (testPeople >= 0) return testPeople;
#if USE_RADAR
  if (radarLinkOk()) return radarPeople;
#endif
  return -1;
}

// The room is empty only if the radar is on and counts 0 people.
// An unknown count is not empty.
bool roomEmpty() { return radarEnabled && currentPeople() == 0; }

// ---------- sleep mode from the server's decision engine ----------
bool     bleOn = true;                 // phone tracking switch in the app
char     sleepMode[12] = "auto";       // auto | winddown | off | nightlight
uint32_t sleepUntil    = 0;            // epoch seconds. After this time, use auto
bool     gotSleepMsg   = false;        // true = a sleep mode came from the server

// When the server is connected, only the server switches the lights off.
bool engineInCharge() { return mqttUp && gotSleepMsg; }
void applySleepMode(const char* mode, uint32_t until);

const char* activeSleepMode() {
  if (strcmp(sleepMode, "auto") == 0) return "auto";
  if (sleepUntil && time(nullptr) > 1700000000 && (uint32_t)time(nullptr) >= sleepUntil) return "auto";
  return sleepMode;
}

// ---------- clock (NTP time, or a test clock) ----------
bool     testClock = false;
double   testAnchorSec = 0;    // test time (epoch seconds) at testAnchorMs
uint32_t testAnchorMs = 0;
float    testSpeed = 1.0f;

double nowEpoch() {
  if (testClock) return testAnchorSec + (millis() - testAnchorMs) / 1000.0 * testSpeed;
  return (double)time(nullptr);
}
bool clockValid() { return testClock || time(nullptr) > 1700000000; }

void startTestClock(double epoch, float speed) {
  testAnchorSec = epoch; testAnchorMs = millis(); testSpeed = speed; testClock = true;
}

// Epoch seconds for a local date and time. Set the time zone first.
time_t localEpoch(int year, int month, int day, int minutes) {
  struct tm t = {};
  t.tm_year = year - 1900; t.tm_mon = month - 1; t.tm_mday = day;
  t.tm_hour = minutes / 60; t.tm_min = minutes % 60; t.tm_isdst = -1;
  return mktime(&t);
}

int utcOffsetMinutes(time_t t) {
  struct tm lt, gt;
  localtime_r(&t, &lt); gmtime_r(&t, &gt);
  int d = (lt.tm_hour * 60 + lt.tm_min) - (gt.tm_hour * 60 + gt.tm_min);
  if (d > 720) d -= 1440;
  if (d < -720) d += 1440;
  return d;
}

// ---------- output ----------
bool lampPowered = false;          // expected on/off state of the dimmer

// Push the dimmer button with the solenoid. The servo must be at PUSH_ANGLE.
void triggerSolenoidPush(uint32_t ms = SOLENOID_PULSE_MS) {
  ms = min(ms, (uint32_t)1000);           // limit the push time to protect the coil
  Serial.printf("Solenoid: %lu ms press\n", (unsigned long)ms);
  digitalWrite(SOLENOID_PIN, HIGH);
  delay(ms);
  digitalWrite(SOLENOID_PIN, LOW);
}

// Switch the lights on or off. This blocks for up to 1.2 s.
// MQTT and BLE run in their own tasks, so they continue.
void powerSequence(bool on) {
  Serial.printf("Power %s: servo to %d deg, then push\n", on ? "ON" : "OFF", PUSH_ANGLE);
  if (lastAngle != PUSH_ANGLE) {          // no wait if the servo is already there
    dimmerServo.write(PUSH_ANGLE);
    lastAngle = PUSH_ANGLE;
    angleChangedMs = millis();
    delay(PUSH_SETTLE_MS);
  }
  triggerSolenoidPush();
  delay(PUSH_AFTER_MS);
  lampPowered = on;
  prefs.putBool("pwr", on);
}

void driveLight(float level) {     // level 0..1
  if (level < 0) level = 0;
  if (level > 1) level = 1;
  int angle = lroundf(SERVO_OFF_ANGLE + level * (SERVO_FULL_ANGLE - SERVO_OFF_ANGLE));
  bool wantOn = angle != SERVO_OFF_ANGLE;
  if (wantOn != lampPowered) powerSequence(wantOn);
  if (wantOn && angle != lastAngle) {   // move only when the angle changes
    dimmerServo.write(angle);
    lastAngle = angle;
    angleChangedMs = millis();
  }
}

// Current lamp level, 0..1, from the servo angle.
float currentLampLevel() {
  if (lastAngle < 0) return 0;
  return (float)(lastAngle - SERVO_OFF_ANGLE) / (SERVO_FULL_ANGLE - SERVO_OFF_ANGLE);
}

// ---------- settings (from the app or serial commands) ----------
void setManual(float level) {            // level 0..1
  strlcpy(sleepMode, "auto", sizeof(sleepMode));   // a dial change means the user is awake
  manualLevel = constrain(level, 0.0f, 1.0f);
  manualChangedMs = millis();
  if (!manualMode) {
    manualMode = true;
    prefs.putBool("manual", true);
  }
  driveLight(manualLevel);                     // move immediately
}

void setAuto() {
  if (!manualMode) return;
  lamp.out = manualLevel;                // continue from the current level
  if (wasEmpty) outBeforeEmpty = manualLevel;
  manualMode = false;
  prefs.putBool("manual", false);
}

void setRadarEnabled(bool on) {
  if (on == radarEnabled) return;
  radarEnabled = on;
  prefs.putBool("radarOn", on);
  Serial.println(on ? "Radar feature ON" : "Radar feature OFF");
}

void setFade(int minutes) {
  cfg.windDownMin = minutes;
  prefs.putInt("fade", minutes);
  Serial.printf("Sunset fade %d min (saved)\n", minutes);
}

void setBedtime(int minutes) {
  cfg.bedtimeMin = minutes;
  prefs.putInt("bed", minutes);
  Serial.printf("Bedtime %02d:%02d (saved)\n", minutes / 60, minutes % 60);
}

void setWake(int minutes) {
  cfg.wakeMin = minutes;
  prefs.putInt("wake", minutes);
  Serial.printf("Wake time %02d:%02d (saved)\n", minutes / 60, minutes % 60);
}

// Save the manual level when it has not changed for 3 s.
// This prevents many flash writes while the dial turns.
void saveManualIfSettled() {
  if (manualLevel == savedManual) return;
  if (millis() - manualChangedMs < 3000) return;
  prefs.putFloat("manLvl", manualLevel);
  savedManual = manualLevel;
}

float readLuxAveraged(int n) {
  float sum = 0; int ok = 0;
  for (int i = 0; i < n; i++) {
    float v = veml.readLux(VEML_LUX_AUTO);
    if (v >= 0 && !isnan(v)) { sum += v; ok++; }
    delay(100);
  }
  return ok ? sum / ok : -1;
}

// Step the lamp from 0 to 100 % and show the lux at each step. Then make sure the lamp
// can reach dayLux and eveningLux. If not, lower them until the next restart.
void calibrate() {
  double pausedAt = nowEpoch();                  // stop the test clock during calibration
  Serial.println("\n--- Calibration: keep the room as it is, don't block the sensor ---");
  const float steps[] = {0.0f, 0.25f, 0.5f, 0.75f, 1.0f};
  float luxAt[5];
  for (int i = 0; i < 5; i++) {
    driveLight(steps[i]);
    delay(2000);                                 // let the servo and the lights settle
    luxAt[i] = readLuxAveraged(5);
    Serial.printf("  lamp %3.0f%%  ->  %7.1f lux\n", steps[i] * 100, luxAt[i]);
  }
  float lampAdds = luxAt[4] - luxAt[0];
  Serial.printf("Room without lamp: %.1f lux. Lamp adds up to %.1f lux.\n", luxAt[0], lampAdds);
  if (lampAdds < 5) {
    Serial.println("The lamp barely changes the reading: point the sensor at the room the lamp lights,");
    Serial.println("check the servo actually turns the dimmer ('m 0' / 'm 100'), or swap the servo angles.");
  } else {
    float reachable = luxAt[4] * 0.9f;           // 90 % of full output
    bool lowered = false;
    if (cfg.dayLux > reachable)     { cfg.dayLux = reachable; lowered = true; }
    if (cfg.eveningLux > reachable) { cfg.eveningLux = reachable; lowered = true; }
    if (lowered) {
      Serial.printf("Your lamp can't reach the set levels. Lowered to dayLux = %.0f, eveningLux = %.0f (until reboot).\n",
                    cfg.dayLux, cfg.eveningLux);
      Serial.println("To keep them, put these numbers in the SETTINGS block and re-upload.");
    } else {
      Serial.printf("OK: the lamp can reach dayLux = %.0f and eveningLux = %.0f.\n", cfg.dayLux, cfg.eveningLux);
    }
  }
  lamp.out = luxAt[0] < cfg.eveningLux ? 0.5f : 0.0f;   // start level for automatic mode
  if (testClock) startTestClock(pausedAt, testSpeed);
  Serial.println("--- Calibration done, back to automatic ---\n");
}

// ---------- status ----------
float lastLux = 0;
ScheduleOut lastOut = {PH_DAY, 0, 1};
int lastSunset = 0;

void printStatus(float lux, const ScheduleOut& o, int sunsetLocal, double epoch) {
  if (clockValid()) {
    time_t t = (time_t)epoch; struct tm lt; localtime_r(&t, &lt);
    Serial.printf("%02d:%02d%s  ", lt.tm_hour, lt.tm_min, testClock ? "*" : " ");
    Serial.printf("sunset %02d:%02d  ", sunsetLocal / 60, sunsetLocal % 60);
  } else {
    Serial.print("--:--  (no clock)    ");
  }

  int ppl = currentPeople();
  if (!radarEnabled) Serial.print("radar off  ");
  else if (ppl < 0)  Serial.print("ppl ?   ");                     // no radar data
  else               Serial.printf("ppl %d%s  ", ppl, testPeople >= 0 ? "*" : " ");

  if (strcmp(activeSleepMode(), "auto") != 0) Serial.printf("[%s] ", activeSleepMode());
  if (roomEmpty()) {
    Serial.printf("EMPTY    (%s)  room %7.1f lx  lamp off\n", phaseName(o.phase), lux);
  } else if (manualMode) {
    Serial.printf("MANUAL   room %7.1f lx  lamp %5.1f%%\n", lux, manualLevel * 100.0f);
  } else {
    Serial.printf("%-8s target %6.1f lx  room %7.1f lx  lamp %5.1f%%\n",
                  phaseName(o.phase), o.targetLux, lux, lamp.out * 100.0f);
  }
}

// ---------- serial commands ----------
bool parseHHMM(const String& s, int& minutes) {
  int colon = s.indexOf(':');
  if (colon < 1) return false;
  int h = s.substring(0, colon).toInt(), m = s.substring(colon + 1).toInt();
  if (h < 0 || h > 23 || m < 0 || m > 59) return false;
  minutes = h * 60 + m;
  return true;
}

void printHelp() {
  Serial.println("Commands: s | c | m 50 | a | z auto/winddown/off | t HH:MM | t | x N | b HH:MM | w HH:MM | r 0/1 | p N | p | k");
}

void handleSerial() {
  static String line;
  while (Serial.available()) {
    char ch = Serial.read();
    if (ch == '\r') continue;
    if (ch != '\n') { line += ch; continue; }
    line.trim();
    String cmd = line; line = "";
    if (cmd.length() == 0) continue;
    char c = cmd[0];
    String arg = cmd.substring(1); arg.trim();
    int mins;
    time_t fallback = localEpoch(2026, 11, 24, 12 * 60);   // used only when there is no clock

    if (c == 'k') {                      // push the solenoid once ('k 400' = 400 ms)
      triggerSolenoidPush(arg.length() ? (uint32_t)arg.toInt() : SOLENOID_PULSE_MS);
    } else if (c == 's') {
      printStatus(lastLux, lastOut, lastSunset, nowEpoch());
    } else if (c == 'c') {
      calibrate();
    } else if (c == 'm' && arg.length() > 0) {
      setManual(constrain(arg.toFloat(), 0, 100) / 100.0f);
      Serial.printf("Manual: lamp held at %.0f%%. Type 'a' for automatic.\n", manualLevel * 100);
    } else if (c == 'a') {
      setAuto();
      Serial.println("Automatic");
    } else if (c == 't' && arg.length() == 0) {
      testClock = false;
      Serial.println(clockValid() ? "Back to the real clock"
                                  : "Real clock not set (no WiFi) - holding daytime level");
    } else if (c == 't' && parseHHMM(arg, mins)) {
      time_t base = clockValid() ? (time_t)nowEpoch() : fallback;
      struct tm lt; localtime_r(&base, &lt);
      double jump = (mins - (lt.tm_hour * 60 + lt.tm_min)) * 60.0 - lt.tm_sec;
      startTestClock(base + jump, testClock ? testSpeed : 1.0f);
      Serial.printf("Clock set to %02d:%02d (speed x%.0f)\n", mins / 60, mins % 60, testSpeed);
    } else if (c == 'x' && arg.toFloat() > 0) {
      startTestClock(clockValid() ? nowEpoch() : fallback, arg.toFloat());
      Serial.printf("Clock speed x%.0f\n", testSpeed);
    } else if (c == 'b' && parseHHMM(arg, mins)) {
      setBedtime(mins);
    } else if (c == 'w' && parseHHMM(arg, mins)) {
      setWake(mins);
    } else if (c == 'r' && (arg == "0" || arg == "1")) {
      setRadarEnabled(arg == "1");
    } else if (c == 'z' && (arg == "auto" || arg == "winddown" || arg == "off" || arg == "nightlight")) {
      applySleepMode(arg.c_str(), 0);
    } else if (c == 'p' && arg.length() == 0) {
      testPeople = -1;
      Serial.println("People count: from the radar again");
    } else if (c == 'p') {
      testPeople = constrain(arg.toInt(), 0, 3);
      Serial.printf("Pretending %d people are in the room. Type 'p' to use the radar again.\n", testPeople);
    } else {
      printHelp();
    }
  }
}

// ---------- server link (MQTT) ----------
const char* const LAMP_SUBS[] = {"bedroom/lamp/set", "bedroom/lamp/cmd", "bedroom/lamp/sleep", "bedroom/sensor/state"};

String statusJson() {
  char timeStr[8] = "--:--", sunsetStr[8] = "--:--";
  if (clockValid()) {
    time_t now = (time_t)nowEpoch(); struct tm lt; localtime_r(&now, &lt);
    snprintf(timeStr, sizeof(timeStr), "%02d:%02d", lt.tm_hour, lt.tm_min);
    snprintf(sunsetStr, sizeof(sunsetStr), "%02d:%02d", lastSunset / 60, lastSunset % 60);
  }
  int ppl = currentPeople();
  char pplStr[8];
  if (ppl < 0) strcpy(pplStr, "null");
  else snprintf(pplStr, sizeof(pplStr), "%d", ppl);
  static char ble[400];
  phonesJson(ble, sizeof(ble));

  static char buf[900];
  char luxStr[16] = "null";                  // no lux value in manual mode
  if (!manualMode) snprintf(luxStr, sizeof(luxStr), "%.1f", lastLux);
  snprintf(buf, sizeof(buf),
    "{\"time\":\"%s\",\"sunset\":\"%s\",\"phase\":\"%s\",\"target\":%.1f,\"lux\":%s,"
    "\"lamp\":%.1f,\"angle\":%d,\"pwr\":%s,\"mode\":\"%s\",\"people\":%s,\"link\":%s,\"radarOn\":%s,"
    "\"auto\":%s,\"manual\":%.0f,\"empty\":%s,\"bed\":\"%02d:%02d\",\"wake\":\"%02d:%02d\","
    "\"ble\":%s,\"wifi\":%d,\"heap\":%u,\"up\":%lu}",
    timeStr, sunsetStr, phaseName(lastOut.phase), lastOut.targetLux, luxStr,
    currentLampLevel() * 100.0f, lastAngle, lampPowered ? "true" : "false", activeSleepMode(), pplStr,
    radarLinkOk() ? "true" : "false",
    radarEnabled ? "true" : "false",
    manualMode ? "false" : "true",
    manualLevel * 100.0f,
    roomEmpty() ? "true" : "false",
    cfg.bedtimeMin / 60, cfg.bedtimeMin % 60, cfg.wakeMin / 60, cfg.wakeMin % 60,
    ble, (int)WiFi.RSSI(), ESP.getFreeHeap(), millis() / 1000);
  return String(buf);
}

void applySleepMode(const char* mode, uint32_t until) {
  bool changed = strcmp(mode, sleepMode) != 0;
  strlcpy(sleepMode, mode, sizeof(sleepMode));
  sleepUntil = until;
  if (changed) Serial.printf("Server: sleep mode %s\n", mode);
}

// Process the received MQTT messages in loop(), one at a time.
void handleMqtt() {
  MqttMsg m;
  while (mqttReceive(m)) {
    double v; char str[12]; int mins;
    if (strcmp(m.topic, "bedroom/sensor/state") == 0) {
      double ok = 1;
      jsonNum(m.data, "radarOk", ok);            // ignore the count if the radar is off
      if (ok == 0) radarPeople = -1;
      else if (jsonNum(m.data, "people", v) && v >= 0 && v <= 10) { radarPeople = (int)v; lastRadarMs = millis(); }
    } else if (strcmp(m.topic, "bedroom/lamp/sleep") == 0) {
      if (jsonStr(m.data, "mode", str, sizeof(str)) &&
          (!strcmp(str, "auto") || !strcmp(str, "winddown") || !strcmp(str, "off") || !strcmp(str, "nightlight"))) {
        applySleepMode(str, jsonNum(m.data, "until", v) ? (uint32_t)v : 0);
        // "engine":0 = sleep automation is off. The node uses its own schedule.
        gotSleepMsg = !(jsonNum(m.data, "engine", v) && v == 0);
      }
    } else if (strcmp(m.topic, "bedroom/lamp/cmd") == 0) {
      if (jsonNum(m.data, "auto", v) && v == 1) { setAuto(); Serial.println("App: automatic"); }
      else if (jsonNum(m.data, "level", v) && v >= 0 && v <= 100) { setManual(v / 100.0f); Serial.printf("App: manual %.0f%%\n", v); }
    } else if (strcmp(m.topic, "bedroom/lamp/set") == 0) {
      if (jsonStr(m.data, "bed", str, sizeof(str)) && parseHHMM(String(str), mins) && mins != cfg.bedtimeMin) setBedtime(mins);
      if (jsonStr(m.data, "wake", str, sizeof(str)) && parseHHMM(String(str), mins) && mins != cfg.wakeMin) setWake(mins);
      if (jsonNum(m.data, "fade", v) && v >= 10 && v <= 180 && (int)v != cfg.windDownMin) setFade((int)v);
      if (jsonNum(m.data, "radarOn", v)) setRadarEnabled(v == 1);
      if (jsonNum(m.data, "bleOn", v)) bleOn = v == 1;
    }
  }
}

// ---------- setup / loop ----------
void setup() {
  pinMode(SOLENOID_PIN, OUTPUT);           // set first, so that the coil stays off at start
  digitalWrite(SOLENOID_PIN, LOW);
  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 3000) delay(10);   // wait max. 3 s for USB
  delay(500);
  Serial.println("\nLighting node starting");

  // Load the saved settings (or use the defaults above).
  prefs.begin("lamp", false);
  cfg.bedtimeMin = prefs.getInt("bed", cfg.bedtimeMin);
  cfg.wakeMin    = prefs.getInt("wake", cfg.wakeMin);
  cfg.windDownMin = prefs.getInt("fade", cfg.windDownMin);
  radarEnabled   = prefs.getBool("radarOn", true);
  manualMode     = prefs.getBool("manual", false);
  manualLevel    = prefs.getFloat("manLvl", 0.5f);
  savedManual    = manualLevel;
  Serial.printf("Bedtime %02d:%02d, wake %02d:%02d, radar %s, %s\n",
                cfg.bedtimeMin / 60, cfg.bedtimeMin % 60, cfg.wakeMin / 60, cfg.wakeMin % 60,
                radarEnabled ? "on" : "off",
                manualMode ? "MANUAL" : "automatic");

  // Start the servo first, at the saved angle.
  int lo = min(SERVO_OFF_ANGLE, SERVO_FULL_ANGLE), hi = max(SERVO_OFF_ANGLE, SERVO_FULL_ANGLE);
  bool haveSaved = prefs.isKey("angle");
  int startAngle = constrain(prefs.getInt("angle", SERVO_OFF_ANGLE), lo, hi);
  savedAngle = startAngle;

  dimmerServo.setPeriodHertz(50);
  dimmerServo.attach(SERVO_PIN, 500, 2400);
  dimmerServo.write(startAngle);
  lastAngle = startAngle;
  lamp.out = (float)(startAngle - SERVO_OFF_ANGLE) / (SERVO_FULL_ANGLE - SERVO_OFF_ANGLE);
  lampPowered = prefs.getBool("pwr", startAngle != SERVO_OFF_ANGLE);
  if (haveSaved) Serial.printf("Servo restored to saved angle %d deg (lamp %.0f%%)\n", startAngle, lamp.out * 100);
  else           Serial.printf("No saved angle yet - servo starting at OFF (%d deg)\n", startAngle);

  Wire.begin(SDA_PIN, SCL_PIN);
  if (!veml.begin(&Wire)) {
    Serial.println("VEML7700 not found - check wiring");
    while (1) delay(10);
  }
  Serial.println("VEML7700 ready");

  setenv("TZ", TZ_INFO, 1);
  tzset();

#if TEST_MODE
  startTestClock(localEpoch(2026, 11, 24, TEST_START_MIN), TEST_SPEED);
  Serial.printf("TEST MODE: fake clock starts %02d:%02d, running x%.0f. Bedtime %02d:%02d.\n",
                TEST_START_MIN / 60, TEST_START_MIN % 60, TEST_SPEED,
                cfg.bedtimeMin / 60, cfg.bedtimeMin % 60);
  Serial.println("Tip: type 'c' first to fit the light levels to your lamp. (No phone app in test mode.)");
#else
  // Get the time from the internet. Without the time, the lamp holds dayLux.
  Serial.printf("Connecting to %s", WIFI_SSID);
  WiFi.mode(WIFI_STA);
  WiFi.setHostname(HOSTNAME);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  configTzTime(TZ_INFO, "pool.ntp.org", "time.google.com");
  t0 = millis();
  while (!clockValid() && millis() - t0 < 20000) { delay(500); Serial.print("."); }
  Serial.println();
  if (clockValid()) {
    time_t now = time(nullptr); struct tm lt; localtime_r(&now, &lt);
    Serial.printf("Clock OK: %04d-%02d-%02d %02d:%02d\n",
                  lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday, lt.tm_hour, lt.tm_min);
  } else {
    Serial.println("No time yet - holding daytime level. Keeps trying; or type 't HH:MM'.");
  }
#endif

#if !TEST_MODE
  mqttStart(MQTT_URI, MQTT_USER, MQTT_PASS, "bedroom-lamp", "bedroom/lamp/online",
            LAMP_SUBS, sizeof(LAMP_SUBS) / sizeof(LAMP_SUBS[0]));
#endif
  bleStart();
  printHelp();
}

// Save the angle when the servo has stopped, to limit flash writes.
void saveAngleIfSettled() {
  if (lastAngle < 0 || lastAngle == savedAngle) return;
  if (millis() - angleChangedMs < SAVE_AFTER_STILL_MS) return;
  if (lastSaveMs != 0 && millis() - lastSaveMs < SAVE_MIN_GAP_MS) return;
  prefs.putInt("angle", lastAngle);
  savedAngle = lastAngle;
  lastSaveMs = millis();
}

// Show on Serial when the radar data stops or starts.
void reportRadarLink() {
#if USE_RADAR
  static bool linkWasOk = false;
  bool ok = radarLinkOk();
  if (ok != linkWasOk) {
    linkWasOk = ok;
    Serial.println(ok ? "Radar connected"
                      : "Radar lost - ignoring it, lamp works as normal");
  }
#endif
}

void loop() {
  handleMqtt();
  blePaused = manualMode || !bleOn;          // no phone scan in manual mode or when tracking is off
  handleSerial();
  saveAngleIfSettled();
  saveManualIfSettled();
  reportRadarLink();

  static uint32_t lastRead = 0, lastStatus = 0;
  if (millis() - lastRead < READ_INTERVAL_MS) return;
  lastRead = millis();

  // In manual mode, the node does not read the light sensor. The dial sets the level.
  float lux = manualMode ? 0 : veml.readLux(VEML_LUX_AUTO);   // auto gain
  if (lux < 0 || isnan(lux)) return;         // bad reading: do not change the light

  ScheduleOut o;
  int sunsetLocal = 0;
  double epoch = nowEpoch();
  if (clockValid()) {
    time_t t = (time_t)epoch;
    struct tm lt; localtime_r(&t, &lt);
    float nowMin = lt.tm_hour * 60 + lt.tm_min + (lt.tm_sec + (epoch - t)) / 60.0f;
    sunsetLocal = (int)lroundf(sunsetUtcMinutes(lt.tm_yday + 1, cfg.latitude, cfg.longitude)
                               + utcOffsetMinutes(t));
    o = computeSchedule(cfg, nowMin, sunsetLocal);
  } else {
    o = {PH_DAY, cfg.dayLux, 1.0f};          // no clock: hold the day level
  }

  // Select the lamp level:
  //   manual mode          -> dial level
  //   room empty           -> off
  //   server "off"         -> off
  //   server "nightlight"  -> NIGHT_LIGHT_LEVEL (also when the room is empty)
  //   automatic            -> light sensor and schedule
  const char* mode = activeSleepMode();
  float level;
  bool nightLight = !strcmp(mode, "nightlight");
  if (manualMode) {
    level = manualLevel;
  } else if (roomEmpty() && !nightLight) {   // the night light stays on when the room is empty
    if (!wasEmpty) {                         // room is now empty: keep the level, then switch off
      outBeforeEmpty = lamp.out;
      wasEmpty = true;
      Serial.println("Radar: room empty -> lamp off");
    }
    lamp.out = 0;
    level = 0;
  } else {
    if (wasEmpty) {                          // a person came back: use the previous level
      lamp.out = outBeforeEmpty;
      wasEmpty = false;
      Serial.println("Radar: someone's here -> lamp back on");
    }
    float target = o.targetLux, cap = o.cap;
    bool fadeOnly = o.phase == PH_WIND_DOWN;
    // Server connected: the fade stops at DIM_LUX. Only the server switches off.
    if (engineInCharge() && (o.phase == PH_WIND_DOWN || o.phase == PH_NIGHT) && target < DIM_LUX) {
      target = DIM_LUX; cap = 1.0f;
    }
    if (!strcmp(mode, "winddown")) { target = min(target, DIM_LUX); cap = 1.0f; fadeOnly = true; }

    if (!strcmp(mode, "off")) { lamp.out = 0; level = 0; }
    else if (nightLight)      level = lamp.out = NIGHT_LIGHT_LEVEL;
    else                      level = lamp.update(lux, target, cap, fadeOnly);
  }
  driveLight(level);

  lastLux = lux; lastOut = o; lastSunset = sunsetLocal;
  static uint32_t lastPub = 0;
  if (millis() - lastPub >= 2000) { lastPub = millis(); mqttPublish("bedroom/lamp/state", statusJson().c_str()); }
  if (millis() - lastStatus >= STATUS_INTERVAL_MS) {
    lastStatus = millis();
    printStatus(lux, o, sunsetLocal, epoch);
  }
}