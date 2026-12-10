#include "common.cpp"
#include "Adafruit_VEML7700.h"
#include "ESP32Servo.h"
#include "Preferences.h"
float g_ambient=2; int g_angle=-1; std::vector<int> g_moves;
#include "../../firmware/Lamp_Node/Lamp_Node.ino"
void send(const char*t,const char*d){ esp_mqtt_event_t e{t,(int)strlen(t),d,(int)strlen(d),(int)strlen(d)}; mqttEvent(nullptr,nullptr,MQTT_EVENT_DATA,&e); }
void type(const char*s){ while(*s) Serial.in.push_back(*s++); Serial.in.push_back('\n'); }
int main(int argc,char**){
  bool connected = argc==1;
  Serial.quiet=true; setup();
  if(connected){ esp_mqtt_event_t c{}; mqttEvent(nullptr,nullptr,MQTT_EVENT_CONNECTED,&c); send("bedroom/lamp/sleep","{\"mode\":\"auto\",\"until\":0}"); }
  type("t 20:40"); for(int i=0;i<6000;i++){loop();g_ms+=10;}
  type("x 30"); int offs=0; bool was=lampPowered;
  for(int s=0;s<200;s++){                       // 200 s real = 100 fake min: 20:41 -> 22:21
    for(int i=0;i<100;i++){loop();g_ms+=10;}
    if(was && !lampPowered) offs++;
    was=lampPowered;
    time_t t=(time_t)nowEpoch(); struct tm lt; localtime_r(&t,&lt);
    if(lt.tm_min%10==0 && (s%20==0)) printf("%02d:%02d %-7s lux %5.1f  lamp %4.1f%%  angle %3d\n",lt.tm_hour,lt.tm_min,phaseName(lastOut.phase),lastLux,lamp.out*100,g_angle);
  }
  printf("%s: times the lamp switched OFF during the evening: %d, final lux %.1f\n", connected?"SERVER CONNECTED":"NO SERVER", offs, lastLux);
}
