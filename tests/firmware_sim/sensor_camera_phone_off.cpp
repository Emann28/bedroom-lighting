// Camera off: no thermal frames, and posture = -1 (the radar decides).
// Phone tracking off: the BLE scan stops. Both start again when switched on.
#include "common.cpp"
#include "Adafruit_MLX90640.h"
#include "LD2450.h"
float g_frame[768]; RadarTarget g_targets[3];
#include "../../firmware/Sensor_Node/Sensor_Node.ino"
#include <cassert>
void send(const char* t, const char* d) { esp_mqtt_event_t e{t, (int)strlen(t), d, (int)strlen(d), (int)strlen(d)}; mqttEvent(nullptr, nullptr, MQTT_EVENT_DATA, &e); }
void run(int sec) { for (int i = 0; i < sec * 10; i++) { loop(); g_ms += 100; } }
int field(const char* key) {
  for (int i = g_pub.size() - 1; i >= 0; i--) if (g_pub[i].first == "bedroom/sensor/state") {
    auto s = g_pub[i].second; return atoi(s.c_str() + s.find(key) + strlen(key)); }
  return -99;
}
int frames() { int n = 0; for (auto& p : g_pub) n += p.first == "bedroom/sensor/frame"; return n; }
int main() { Serial.quiet = true; for (float& t : g_frame) t = 22; setup();
  esp_mqtt_event_t e{}; mqttEvent(nullptr, nullptr, MQTT_EVENT_CONNECTED, &e);
  run(3);
  printf("all on        : irS=%d  frames sent=%d  phone scanning paused=%d\n", field("\"irS\":"), frames(), (int)blePaused);
  assert(field("\"irS\":") >= 0 && frames() > 0 && !blePaused);
  send("bedroom/sensor/cmd", "{\"sense\":1,\"radar\":1,\"camera\":0,\"phone\":0}");
  run(1); g_pub.clear(); run(3);
  printf("camera+phone off: irS=%d  frames sent=%d  phone scanning paused=%d\n", field("\"irS\":"), frames(), (int)blePaused);
  assert(field("\"irS\":") == -1 && frames() == 0 && blePaused);
  send("bedroom/sensor/cmd", "{\"sense\":1,\"radar\":1,\"camera\":1,\"phone\":1}");
  run(3);
  printf("back on       : irS=%d  frames sent=%d  phone scanning paused=%d\n", field("\"irS\":"), frames(), (int)blePaused);
  assert(field("\"irS\":") >= 0 && frames() > 0 && !blePaused);
  puts("OK");
}
