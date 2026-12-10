#include "common.cpp"
#include "Adafruit_VEML7700.h"
#include "ESP32Servo.h"
#include "Preferences.h"
float g_ambient=0.5; int g_angle=-1; std::vector<int> g_moves;
#include "../../firmware/Lamp_Node/Lamp_Node.ino"
void send(const char*t,const char*d){ esp_mqtt_event_t e{t,(int)strlen(t),d,(int)strlen(d),(int)strlen(d)}; mqttEvent(nullptr,nullptr,MQTT_EVENT_DATA,&e); }
void type(const char*s){ while(*s) Serial.in.push_back(*s++); Serial.in.push_back('\n'); }
void run(int ms){ for(int i=0;i<ms/10;i++){ loop(); g_ms+=10; } }
void show(const char* w){ printf("%-44s angle %3d  power %-3s  mode %s\n", w, g_angle, lampPowered?"on":"off", activeSleepMode()); }
#include <cassert>
int main(){
  Serial.quiet=true; setup();
  esp_mqtt_event_t c{}; mqttEvent(nullptr,nullptr,MQTT_EVENT_CONNECTED,&c);
  send("bedroom/sensor/state","{\"people\":1}");
  type("t 03:00"); send("bedroom/lamp/sleep","{\"mode\":\"off\",\"until\":4102444800}"); run(3000); show("03:00 asleep, lights off");
  uint32_t t0=g_ms; g_moves.clear(); Serial.quiet=false;
  send("bedroom/lamp/sleep","{\"mode\":\"nightlight\",\"until\":4102444800}");
  while(g_angle==PUSH_ANGLE && g_ms-t0<5000){ loop(); g_ms+=10; }
  Serial.quiet=true;
  printf("   light reached %d deg %u ms after the message (servo moves:", g_angle, (unsigned)(g_ms-t0)); for(int a:g_moves) printf(" %d",a); printf(")\n");
  printf("   solenoid presses: %d (%lu ms), coil now %s\n", g_presses, g_pressMs, g_pinLevel[5] ? "ON" : "off");
  assert(g_presses == 1 && g_pressMs == 150 && !g_pinLevel[5]);
  show("got up: night light");
  send("bedroom/sensor/state","{\"people\":0}"); run(20000); show("in the bathroom (radar: room empty)");
  send("bedroom/sensor/state","{\"people\":1}"); run(2000);
  g_moves.clear(); Serial.quiet=false; send("bedroom/lamp/sleep","{\"mode\":\"off\",\"until\":4102444800}"); run(2000); Serial.quiet=true;
  show("back in bed: off again");
  printf("   solenoid presses: %d, coil now %s\n", g_presses, g_pinLevel[5] ? "ON" : "off");
  assert(g_presses == 2 && !g_pinLevel[5]);
  printf("   servo moves:"); for(int a:g_moves) printf(" %d",a); printf("\n");
  type("z nightlight"); run(500); show("serial 'z nightlight' accepted");
}
