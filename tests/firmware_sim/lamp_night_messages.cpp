#include "common.cpp"
#include "Adafruit_VEML7700.h"
#include "ESP32Servo.h"
#include "Preferences.h"
float g_ambient=2; int g_angle=-1; std::vector<int> g_moves;
#include "../../firmware/Lamp_Node/Lamp_Node.ino"
void send(const char*t,const char*d){ esp_mqtt_event_t e{t,(int)strlen(t),d,(int)strlen(d),(int)strlen(d)}; mqttEvent(nullptr,nullptr,MQTT_EVENT_DATA,&e); }
void type(const char*s){ while(*s) Serial.in.push_back(*s++); Serial.in.push_back('\n'); }
void run(int sec){ for(int i=0;i<sec*100;i++){ loop(); g_ms+=10; } }
void show(const char* what){ printf("%-46s angle %3d  pwr %d  mode %-8s manual %d  lux %5.1f  phase %s\n", what, g_angle, lampPowered, activeSleepMode(), manualMode, lastLux, phaseName(lastOut.phase)); }
int main(){
  Serial.quiet=true; setup();
  esp_mqtt_event_t c{}; mqttEvent(nullptr,nullptr,MQTT_EVENT_CONNECTED,&c);
  send("bedroom/lamp/sleep","{\"mode\":\"auto\",\"until\":0}");
  send("bedroom/sensor/state","{\"people\":1,\"bedAgo\":3,\"irS\":1,\"ble\":[]}");
  type("t 21:20"); run(120); show("21:20 evening sunset fade, server connected");
  type("t 21:59"); run(60);  show("21:59 end of fade: floors at DIM_LUX (10)");
  type("t 22:30"); run(60);  show("22:30 NIGHT, server connected: stays dim");
  g_moves.clear(); Serial.quiet=false;
  send("bedroom/lamp/sleep","{\"mode\":\"off\",\"until\":4102444800}"); run(3);
  Serial.quiet=true; show("engine says OFF");
  printf("   servo moves during OFF: "); for(int a:g_moves) printf("%d ",a); printf("\n");
  send("bedroom/lamp/cmd","{\"level\":150}"); run(2); show("bad level 150 ignored");
  send("bedroom/lamp/sleep","{\"mode\":\"boom\"}"); run(2); show("bad mode ignored");
  g_moves.clear(); Serial.quiet=false;
  send("bedroom/lamp/cmd","{\"level\":40}"); run(3);
  Serial.quiet=true; show("app dial 40% at night");
  printf("   servo moves during ON: "); for(int a:g_moves) printf("%d ",a); printf("\n");
  send("bedroom/lamp/sleep","{\"mode\":\"winddown\",\"until\":4102444800}"); run(120); show("engine says WINDDOWN: manual stays, dial wins");
  send("bedroom/lamp/cmd","{\"auto\":1}"); run(2); show("app: automatic brightness back on");
  send("bedroom/lamp/set","{\"bed\":\"23:00\",\"wake\":\"06:45\",\"fade\":90,\"radarOn\":1}"); run(2);
  printf("set -> bed %d wake %d fade %d, flash bed %.0f fade %.0f\n", cfg.bedtimeMin, cfg.wakeMin, cfg.windDownMin, g_flash["bed"], g_flash["fade"]);
  send("bedroom/lamp/sleep","{\"mode\":\"auto\",\"until\":0}"); type("t 23:30"); run(30);
  mqttUp=false; run(60); show("server lost at 23:30: old behaviour, off at night");
  mqttUp=true; type("t 12:00"); g_ambient=40; run(60); show("noon, server back");
  send("bedroom/sensor/state","{\"people\":0}"); run(5); show("radar: room empty");
  send("bedroom/lamp/cmd","{\"level\":30}"); run(5); show("manual 30% with room empty: dial still wins");
  printf("   phone scanning paused in manual: %s\n", blePaused ? "yes" : "no");
  std::string big(800,'x'); send("bedroom/lamp/cmd",big.c_str()); run(1); show("oversized message dropped");
  printf("published state sample: %.200s...\n", g_pub.back().second.c_str());
}
