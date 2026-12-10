#include "common.cpp"
#include "Adafruit_VEML7700.h"
#include "ESP32Servo.h"
#include "Preferences.h"
float g_ambient=2; int g_angle=-1; std::vector<int> g_moves;
#include "../../firmware/Lamp_Node/Lamp_Node.ino"
void send(const char*t,const char*d){ esp_mqtt_event_t e{t,(int)strlen(t),d,(int)strlen(d),(int)strlen(d)}; mqttEvent(nullptr,nullptr,MQTT_EVENT_DATA,&e); }
int main(){ Serial.quiet=true; setup(); esp_mqtt_event_t c{}; mqttEvent(nullptr,nullptr,MQTT_EVENT_CONNECTED,&c);
  send("bedroom/lamp/sleep","{\"mode\":\"auto\",\"until\":0,\"engine\":1}"); for(int i=0;i<10;i++){loop();g_ms+=10;}
  printf("automation on  -> server in charge: %d\n", engineInCharge());
  send("bedroom/lamp/sleep","{\"mode\":\"auto\",\"until\":0,\"engine\":0}"); for(int i=0;i<10;i++){loop();g_ms+=10;}
  printf("automation off -> server in charge: %d (lamp runs on its own)\n", engineInCharge()); }
