#include "Arduino.h"
#include "Wire.h"
#include "WiFi.h"
#include <map>
#include "mqtt_client.h"
#include "BLEDevice.h"
uint32_t g_ms=0; SerialT Serial, Serial2; EspT ESP; TwoWire Wire; WiFiC WiFi; BLEScan g_scan;
int g_qsize=sizeof(char[40])+sizeof(char[700]);
std::vector<std::pair<std::string,std::string>> g_pub; std::map<std::string,double> g_flash;
void configTzTime(const char*,const char*,const char*){}
// The LD2450 sends data also when nobody is in view. These bytes make the radar look powered.
// To simulate a radar with no power, a test clears Serial2.in.
static struct RadarPowered { RadarPowered() { for (int i = 0; i < 300; i++) Serial2.in.push_back(0); } } g_radarPowered;
