// Camera says "lying" and the radar sees the user at the desk -> the node sends "empty".
// Radar sees the user at the bed, or sees nobody -> the node keeps "lying".
#include "common.cpp"
#include "Adafruit_MLX90640.h"
#include "LD2450.h"
float g_frame[768]; RadarTarget g_targets[3];
#include "../../firmware/Sensor_Node/Sensor_Node.ino"
#include <cassert>
int published(const char* key) {
  for (int i = g_pub.size() - 1; i >= 0; i--) if (g_pub[i].first == "bedroom/sensor/state") {
    auto s = g_pub[i].second; return atoi(s.c_str() + s.find(key) + strlen(key)); }
  return -99;
}
int check(const char* what, bool valid, int x, int y) {
  g_targets[0] = {1, (int16_t)x, (int16_t)y, 0, 0, 0, valid};
  readRadar(); irSmoothed = 1; publishState();          // camera insists: lying
  int irS = published("\"irS\":"), people = published("\"people\":");
  printf("%-34s camera=lying  published irS=%d (%s)  people=%d\n", what, irS, irS == 2 ? "empty" : "lying", people);
  return irS;
}
int main() { Serial.quiet = true; setup(); esp_mqtt_event_t e{}; mqttEvent(nullptr, nullptr, MQTT_EVENT_CONNECTED, &e);
  assert(check("radar: you at the desk",   true, 300, 2900)   == 2);
  assert(check("radar: you in the bed",    true, -1000, 1200) == 1);
  assert(check("radar: on the edge, just outside", true, -300, 250) == 1);
  assert(check("radar: nobody (lying still)", false, 0, 0)    == 1);
  puts("OK");
}
