#pragma once
#include "Arduino.h"
#define WIFI_STA 1
struct WiFiC{void mode(int){} void setHostname(const char*){} void begin(const char*,const char*){} int RSSI(){return -60;}}; extern WiFiC WiFi;
