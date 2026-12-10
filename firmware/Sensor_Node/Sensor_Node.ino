// Sensor_Node.ino: sensor node at the bed (ESP32-S3).
//
//   MLX90640 thermal camera -> posture classifier on the ESP32 (ir_model.h):
//                              lying, sitting or empty
//   HLK-LD2450 radar        -> number of people, a person in the bed zone, movement
//   BLE scan                -> phone RSSI (the "bed" side of the phone check)
//
// The node sends its state to the server every 1 s (bedroom/sensor/state).
// It sends the thermal frame every 2 s (bedroom/sensor/frame) for the dashboard.
// It also prints each thermal frame on Serial for tools/Sleep_Detection.py.
//
// Wiring:
//   MLX90640  SDA -> GPIO 8, SCL -> GPIO 9, VIN -> 3V3, GND -> GND
//   LD2450    TX  -> GPIO 18, RX -> GPIO 17, 5V -> 5V, GND -> GND
//
// Board: ESP32S3 Dev Module, partition scheme "Huge APP (3MB No OTA)",
// USB CDC On Boot disabled. Serial Monitor: 921600 baud.
// Libraries: Adafruit MLX90640, HLK-LD2450.

#include <Wire.h>
#include <Adafruit_MLX90640.h>
#include <LD2450.h>
#include "bedroom_net.h"
#include "ir_features.h"
#include "ir_model.h"

// ===================== SETTINGS =====================
// Wi-Fi and MQTT logins are in secrets.h. Git does not track this file.
// Copy secrets.example.h to secrets.h and fill it in.
#include "secrets.h"
const char* MQTT_USER = "sensor";

#define SDA_PIN 8
#define SCL_PIN 9
#define RADAR_RX   18          // LD2450 TX
#define RADAR_TX   17          // LD2450 RX
#define RADAR_BAUD 256000      // must be the same as in the HLKRadarTool app

// Bed zone in radar coordinates (mm). x: left/right of the radar, y: distance in front.
// To find the values, lie at each edge of the bed and read "x=.. y=.." on Serial.
const int BED_X_MIN = -1800, BED_X_MAX = -450;   // includes a 150 mm margin
const int BED_Y_MIN = 300,   BED_Y_MAX = 1850;
const int NEAR_BED_MM = 500;   // a target this near the bed counts as "at the bed"

const uint32_t EMPTY_DELAY_MS = 10000;   // no target for this time -> 0 people
const uint32_t PUBLISH_MS     = 1000;   // state message interval
const uint32_t FRAME_MS       = 2000;   // thermal frame interval (dashboard)
#define STREAM_FRAMES 1                  // 1 = print frames for Sleep_Detection.py
#define SMOOTH_N 8                       // majority vote over the last 8 frames
// ====================================================

Adafruit_MLX90640 mlx;
LD2450 radar;
float frame[32 * 24];
double grid[32 * 24];
bool irOk = false;

int irClass = -1, irSmoothed = -1;       // -1 = no camera data
float irProbs[3] = {0, 0, 0};
int history[SMOOTH_N];
int histCount = 0, histPos = 0;

int radarPeople = 0, radarSeen = 0;
bool nearBed = false;
// Radar health: the LD2450 sends 10 frames each second, also when nobody is in view.
// No data for 2 s means that the radar has no power or is disconnected. When the radar is
// off or has a fault, radarOk is false and the camera alone decides.
const uint32_t RADAR_SILENT_MS = 2000;
bool radarEnabled = true, radarOk = true;
uint32_t lastRadarByteMs = 0;            // time of the last radar data
uint32_t lastSeenMs = 0, lastBedMs = 0;
int bedX = 0, bedY = 0, peakSpeed = 0;
char targetsJson[96] = "[]";             // all radar targets: [[x,y,speed],...]
bool newFrame = false;

int majority() {
  int votes[3] = {0, 0, 0};
  for (int i = 0; i < histCount; i++) votes[history[i]]++;
  int best = 0;                          // a tie goes to the lower class (same as Python)
  for (int c = 1; c < 3; c++) if (votes[c] > votes[best]) best = c;
  return best;
}

// Position of radar target i in mm (x: sideways, y: forward) and its speed in cm/s.
// Some versions of the LD2450 library do not decode the values. In the raw value, the top
// bit set = positive and the other 15 bits = size. If y has the top bit set, decode here.
bool radarTarget(int i, int& x, int& y, int& v) {
  auto t = radar.getTarget(i);                 // the type name is different in each library version
  if (!t.valid) return false;
  x = (int)t.x; y = (int)t.y; v = (int)t.speed;
  if ((uint16_t)y & 0x8000) {
    auto dec = [](int raw) { uint16_t u = (uint16_t)raw; return (u & 0x8000) ? (int)(u & 0x7FFF) : -(int)u; };
    x = dec(x); y = dec(y); v = dec(v);
  }
  return true;
}

void readRadar() {
  if (!radarEnabled) {
    while (Serial2.available()) Serial2.read();
    radarOk = false; radarSeen = radarPeople = 0; nearBed = false; peakSpeed = 0;
    strlcpy(targetsJson, "[]", sizeof(targetsJson));
    return;
  }
  if (Serial2.available() > 0) lastRadarByteMs = millis();
  radarOk = millis() - lastRadarByteMs < RADAR_SILENT_MS;
  radar.read();
  int seen = 0;
  nearBed = false;
  size_t len = strlcpy(targetsJson, "[", sizeof(targetsJson));
  for (int i = 0; i < radar.getSensorSupportedTargetCount(); i++) {
    int x, y, v;
    if (!radarTarget(i, x, y, v)) continue;
    len += snprintf(targetsJson + len, sizeof(targetsJson) - len, "%s[%d,%d,%d]", seen ? "," : "", x, y, v);
    seen++;
    if (abs(v) > peakSpeed) peakSpeed = abs(v);
    if (x >= BED_X_MIN && x <= BED_X_MAX && y >= BED_Y_MIN && y <= BED_Y_MAX) {
      lastBedMs = millis(); bedX = x; bedY = y;
    }
    if (x >= BED_X_MIN - NEAR_BED_MM && x <= BED_X_MAX + NEAR_BED_MM &&
        y >= BED_Y_MIN - NEAR_BED_MM && y <= BED_Y_MAX + NEAR_BED_MM) nearBed = true;
  }
  strlcat(targetsJson, "]", sizeof(targetsJson));
  radarSeen = seen;
  // Report people immediately. Report "empty" only after EMPTY_DELAY_MS.
  if (seen > 0) { lastSeenMs = millis(); radarPeople = seen; }
  else if (millis() - lastSeenMs >= EMPTY_DELAY_MS) radarPeople = 0;
}

// If the camera is off, or has no good frame for 5 s, report no posture (-1).
// The radar then decides alone.
bool cameraEnabled = true;
uint32_t lastIrMs = 0;

void readThermal() {
  if (!cameraEnabled || !irOk || mlx.getFrame(frame) != 0) {   // getFrame takes approx. 250 ms
    if (!cameraEnabled || millis() - lastIrMs > 5000) {
      irClass = irSmoothed = -1; irProbs[0] = irProbs[1] = irProbs[2] = 0; histCount = 0; newFrame = false;
    }
    return;
  }
  lastIrMs = millis();
  irRotate(frame, grid);
  float f[9];
  uint32_t t0 = micros();
  irFeatures(grid, f);
  uint32_t t1 = micros();
  irClass = irPredict(f, irProbs);
  uint32_t t2 = micros();
  static uint32_t featUs = 0, forestUs = 0, nTimed = 0;   // inference time, mean of 100 frames
  featUs += t1 - t0; forestUs += t2 - t1;
  if (++nTimed == 100) {
    Serial.printf("IR timing: features %lu us, forest %lu us (mean of 100 frames)\n",
                  (unsigned long)(featUs / 100), (unsigned long)(forestUs / 100));
    featUs = forestUs = nTimed = 0;
  }
  history[histPos] = irClass;
  histPos = (histPos + 1) % SMOOTH_N;
  if (histCount < SMOOTH_N) histCount++;
  irSmoothed = majority();
  newFrame = true;
#if STREAM_FRAMES
  for (int i = 0; i < 768; i++) {                  // one frame per line, for Sleep_Detection.py
    Serial.print(frame[i], 2);
    if (i < 767) Serial.print(",");
  }
  Serial.println();
#endif
}

void publishState() {
  static char ble[400], msg[700];
  phonesJson(ble, sizeof(ble));
  // Radar sees people, but none at the bed -> the bed is empty.
  // Radar sees nobody -> use the camera. The radar cannot always see a person who is still.
  // Radar off or has a fault -> the camera alone decides.
  int irS = (irSmoothed >= 0 && radarOk && radarSeen > 0 && !nearBed) ? 2 : irSmoothed;
  int people = max(radarOk ? radarPeople : 0, (irS == 0 || irS == 1) ? 1 : 0);
  long bedAgo = lastBedMs ? (long)((millis() - lastBedMs) / 1000) : -1;
  snprintf(msg, sizeof(msg),
    "{\"people\":%d,\"radarN\":%d,\"bedAgo\":%ld,\"x\":%d,\"y\":%d,\"pk\":%d,"
    "\"tg\":%s,\"radarOk\":%d,\"ir\":%d,\"irS\":%d,\"p\":[%.2f,%.2f,%.2f],\"ble\":%s,\"wifi\":%d,\"heap\":%u,\"up\":%lu}",
    people, radarSeen, bedAgo, bedX, bedY, peakSpeed, targetsJson, radarOk ? 1 : 0, irClass, irS,
    irProbs[0], irProbs[1], irProbs[2], ble, (int)WiFi.RSSI(), ESP.getFreeHeap(), millis() / 1000);
  peakSpeed = 0;
  mqttPublish("bedroom/sensor/state", msg);
#if !STREAM_FRAMES
  Serial.println(msg);
#endif
}

// Send the rotated thermal grid and the bed zone. The dashboard shows them.
void publishFrame() {
  static char msg[768 * 6 + 80];
  size_t len = strlcpy(msg, "{\"t\":[", sizeof(msg));
  for (int i = 0; i < 768; i++)
    len += snprintf(msg + len, sizeof(msg) - len, i ? ",%.1f" : "%.1f", grid[i]);
  snprintf(msg + len, sizeof(msg) - len, "],\"zone\":[%d,%d,%d,%d]}", BED_X_MIN, BED_X_MAX, BED_Y_MIN, BED_Y_MAX);
  mqttPublish("bedroom/sensor/frame", msg);
}

void setup() {
  Serial.begin(921600);                 // same as Sleep_Detection.py
  delay(500);
  Serial.println("Sensor node starting");

  Wire.begin(SDA_PIN, SCL_PIN);
  Wire.setClock(400000);
  irOk = mlx.begin(MLX90640_I2CADDR_DEFAULT, &Wire);
  if (irOk) mlx.setRefreshRate(MLX90640_8_HZ);
  else Serial.println("ERROR: MLX90640 not found - carrying on with radar + BLE only");

  Serial2.setRxBufferSize(1024);        // keeps radar data while the node reads a thermal frame
  Serial2.begin(RADAR_BAUD, SERIAL_8N1, RADAR_RX, RADAR_TX);
  radar.begin(Serial2, true);

  WiFi.mode(WIFI_STA);
  WiFi.setHostname("bedroom-sensor");
  WiFi.begin(WIFI_SSID, WIFI_PASS);     // connects again automatically
  static const char* const SUBS[] = {"bedroom/sensor/cmd"};
  mqttStart(MQTT_URI, MQTT_USER, MQTT_PASS, "bedroom-sensor", "bedroom/sensor/online", SUBS, 1);
  bleStart();
}

// Manual mode in the app ("sense":0): no radar, camera or phone scan.
// The node sends only a heartbeat.
bool sensing = true, phoneEnabled = true;
void handleCmd() {
  MqttMsg m; double v;
  while (mqttReceive(m))
    if (strcmp(m.topic, "bedroom/sensor/cmd") == 0) {
      if (jsonNum(m.data, "sense", v) && sensing != (v != 0)) {
        sensing = v != 0;
        Serial.printf("Server: sensing %s\n", sensing ? "on" : "paused (manual mode)");
      }
      if (jsonNum(m.data, "radar", v) && radarEnabled != (v != 0)) {
        radarEnabled = v != 0;
        Serial.printf("Server: radar %s\n", radarEnabled ? "on" : "off (camera alone decides)");
      }
      if (jsonNum(m.data, "camera", v) && cameraEnabled != (v != 0)) {
        cameraEnabled = v != 0;
        Serial.printf("Server: camera %s\n", cameraEnabled ? "on" : "off (radar alone decides)");
      }
      if (jsonNum(m.data, "phone", v) && phoneEnabled != (v != 0)) {
        phoneEnabled = v != 0;
        Serial.printf("Server: phone tracking %s\n", phoneEnabled ? "on" : "off");
      }
      blePaused = !sensing || !phoneEnabled;
    }
}

void loop() {
  handleCmd();
  if (!sensing) {
    while (Serial2.available()) Serial2.read();      // discard the radar data
    static uint32_t lastPaused = 0;
    if (millis() - lastPaused >= PUBLISH_MS) {
      lastPaused = millis();
      char msg[96];
      snprintf(msg, sizeof(msg), "{\"paused\":1,\"wifi\":%d,\"heap\":%u,\"up\":%lu}",
               (int)WiFi.RSSI(), ESP.getFreeHeap(), millis() / 1000);
      mqttPublish("bedroom/sensor/state", msg);
    }
    delay(20);
    return;
  }
  readRadar();
  readThermal();
  readRadar();

  static uint32_t lastPub = 0;
  if (millis() - lastPub >= PUBLISH_MS) { lastPub = millis(); publishState(); }
  static uint32_t lastFrame = 0;
  if (newFrame && millis() - lastFrame >= FRAME_MS) { lastFrame = millis(); newFrame = false; publishFrame(); }
#if !STREAM_FRAMES
  static uint32_t lastLog = 0;
  if (millis() - lastLog >= 1000 && radarSeen) {   // use these lines to find the bed zone
    lastLog = millis();
    for (int i = 0; i < radar.getSensorSupportedTargetCount(); i++) {
      int x, y, v;
      if (radarTarget(i, x, y, v)) Serial.printf("target %d: x=%d y=%d speed=%d\n", i, x, y, v);
    }
  }
#endif
}
