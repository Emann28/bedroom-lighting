#include "common.cpp"
#include "Adafruit_MLX90640.h"
#include "LD2450.h"
float g_frame[768]; RadarTarget g_targets[3];
#include "../../firmware/Sensor_Node/Sensor_Node.ino"
void load(const char*f){FILE*fp=fopen(f,"rb"); if(fread(g_frame,4,768,fp)!=768) exit(1); fclose(fp);}
int main(){
  Serial.quiet=true; setup(); esp_mqtt_event_t e{}; mqttEvent(nullptr,nullptr,MQTT_EVENT_CONNECTED,&e);
  // a phone advertising (Apple Nearby Info)
  g_scan.cb = new PhoneScanCb();
  BLEAdvertisedDevice d; d.addr="5a:11:22:33:44:55"; d.rssi=-50; d.mfr=std::string("\x4c\x00\x10\x05\x01",5);
  for(int i=0;i<5;i++){ d.rssi=-50-(i%2)*6; g_scan.cb->onResult(d); }
  g_targets[0]={1,-1000,1200,12,0,0,true};          // someone in the bed zone
  const char* files[]={"frames/sitting.bin","frames/lying.bin","frames/empty.bin"};
  for(auto f:files){ load(f); for(int i=0;i<12;i++) loop();
    for(int i=g_pub.size()-1;i>=0;i--) if(g_pub[i].first=="bedroom/sensor/state"){ printf("%s -> %s\n", f, g_pub[i].second.c_str()); break; } }
  g_targets[0].valid=false; g_ms+=11000; loop();
  for(int i=g_pub.size()-1;i>=0;i--) if(g_pub[i].first=="bedroom/sensor/state"){ printf("radar empty 11s later -> %s\n", g_pub[i].second.substr(0,60).c_str()); break; }
}
