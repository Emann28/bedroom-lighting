// Radar switched off in the app, or unpowered: the board reports radarOk 0 and the camera alone
// decides; a target seen at the desk no longer overrules the camera's "lying".
#include "common.cpp"
#include "Adafruit_MLX90640.h"
#include "LD2450.h"
float g_frame[768]; RadarTarget g_targets[3];
#include "../../firmware/Sensor_Node/Sensor_Node.ino"
#include <cassert>
void send(const char* t, const char* d) { esp_mqtt_event_t e{t, (int)strlen(t), d, (int)strlen(d), (int)strlen(d)}; mqttEvent(nullptr, nullptr, MQTT_EVENT_DATA, &e); }
int field(const char* key) {
  for (int i = g_pub.size() - 1; i >= 0; i--) if (g_pub[i].first == "bedroom/sensor/state") {
    auto s = g_pub[i].second; return atoi(s.c_str() + s.find(key) + strlen(key)); }
  return -99;
}
void tickFor(int ms) { for (int i = 0; i < ms / 50; i++) { readRadar(); g_ms += 50; } irSmoothed = 1; publishState(); }
void show(const char* what) { printf("%-34s radarOk=%d  irS=%d (%s)  people=%d\n", what, field("\"radarOk\":"), field("\"irS\":"),
                                     field("\"irS\":") == 2 ? "empty" : "lying", field("\"people\":")); }
int main() { Serial.quiet = true; setup(); esp_mqtt_event_t e{}; mqttEvent(nullptr, nullptr, MQTT_EVENT_CONNECTED, &e);
  g_targets[0] = {1, 300, 2900, 0, 0, 0, true};             // someone at the desk; camera insists "lying"
  tickFor(1500); show("radar on, powered");
  assert(field("\"radarOk\":") == 1 && field("\"irS\":") == 2);
  send("bedroom/sensor/cmd", "{\"sense\":1,\"radar\":0}"); handleCmd();
  tickFor(1500); show("radar switched off in the app");
  assert(field("\"radarOk\":") == 0 && field("\"irS\":") == 1);
  send("bedroom/sensor/cmd", "{\"sense\":1,\"radar\":1}"); handleCmd();
  Serial2.in.clear();                                        // pull the radar's power
  tickFor(2500); show("radar unpowered");
  assert(field("\"radarOk\":") == 0 && field("\"irS\":") == 1);
  for (int i = 0; i < 300; i++) Serial2.in.push_back(0);     // power back
  tickFor(2500); show("radar powered again");
  assert(field("\"radarOk\":") == 1 && field("\"irS\":") == 2);
  puts("OK");
}
