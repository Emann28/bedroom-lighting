#include "common.cpp"
#include "Adafruit_MLX90640.h"
#include "LD2450.h"
float g_frame[768]; RadarTarget g_targets[3];
#include "../../firmware/Sensor_Node/Sensor_Node.ino"
int main(){ Serial.quiet=true; setup(); esp_mqtt_event_t e{}; mqttEvent(nullptr,nullptr,MQTT_EVENT_CONNECTED,&e);
  g_targets[0]={1,200,1500,12,0,0,true}; g_targets[1]={2,-1500,800,-30,0,0,true};
  for(int i=0;i<12;i++) loop();
  for(int i=g_pub.size()-1;i>=0;i--) if(g_pub[i].first=="bedroom/sensor/state"){ auto s=g_pub[i].second; printf("%s\n", s.substr(s.find("\"tg\""),36).c_str()); break; }
  g_targets[0].valid=g_targets[1].valid=false; for(int i=0;i<12;i++) loop();
  for(int i=g_pub.size()-1;i>=0;i--) if(g_pub[i].first=="bedroom/sensor/state"){ auto s=g_pub[i].second; printf("%s\n", s.substr(s.find("\"tg\""),10).c_str()); break; } }
