// Manual mode: the server sends {"sense":0}. The node must stop and send only a heartbeat
// (no people, posture, positions, phones or thermal frames). {"sense":1} starts it again.
#include "common.cpp"
#include "Adafruit_MLX90640.h"
#include "LD2450.h"
float g_frame[768]; RadarTarget g_targets[3];
#include "../../firmware/Sensor_Node/Sensor_Node.ino"
#include <cassert>
void send(const char* t, const char* d) { esp_mqtt_event_t e{t, (int)strlen(t), d, (int)strlen(d), (int)strlen(d)}; mqttEvent(nullptr, nullptr, MQTT_EVENT_DATA, &e); }
void run(int sec) { for (int i = 0; i < sec * 10; i++) { loop(); g_ms += 100; } }
int count(const char* topic) { int n = 0; for (auto& p : g_pub) n += p.first == topic; return n; }
std::string last(const char* topic) { for (int i = g_pub.size() - 1; i >= 0; i--) if (g_pub[i].first == topic) return g_pub[i].second; return ""; }
int main() { Serial.quiet = true; setup(); esp_mqtt_event_t e{}; mqttEvent(nullptr, nullptr, MQTT_EVENT_CONNECTED, &e);
  g_targets[0] = {1, -1000, 1200, 0, 0, 0, true};
  run(5);
  printf("sensing on : state %.60s...\n", last("bedroom/sensor/state").c_str());
  assert(last("bedroom/sensor/state").find("\"people\"") != std::string::npos);
  send("bedroom/sensor/cmd", "{\"sense\":0}"); run(1);
  g_pub.clear(); run(5);
  printf("manual mode: state %s, frames sent %d, phone scanning paused %s\n",
         last("bedroom/sensor/state").c_str(), count("bedroom/sensor/frame"), blePaused ? "yes" : "no");
  assert(last("bedroom/sensor/state").find("\"paused\":1") != std::string::npos);
  assert(last("bedroom/sensor/state").find("people") == std::string::npos && count("bedroom/sensor/frame") == 0 && blePaused);
  send("bedroom/sensor/cmd", "{\"sense\":1}"); run(5);
  printf("back to auto: state %.60s...\n", last("bedroom/sensor/state").c_str());
  assert(last("bedroom/sensor/state").find("\"people\"") != std::string::npos && !blePaused);
  puts("OK");
}
