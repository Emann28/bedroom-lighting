#pragma once
#include "Arduino.h"
struct BLEUUID{ uint16_t u; BLEUUID(uint16_t x=0):u(x){} bool equals(const BLEUUID&o)const{return u==o.u;} };
struct BLEAddress{ std::string a; String toString(){return String(a);} };
struct BLEAdvertisedDevice{ std::string name, mfr, addr; int rssi=-60;
  bool haveName(){return !name.empty();} String getName(){return String(name);}
  bool haveAppearance(){return false;} uint16_t getAppearance(){return 0;}
  bool haveManufacturerData(){return !mfr.empty();} String getManufacturerData(){return String(mfr);}
  bool haveServiceUUID(){return false;} int getServiceUUIDCount(){return 0;} BLEUUID getServiceUUID(int){return BLEUUID();}
  bool haveServiceData(){return false;} int getServiceDataCount(){return 0;} BLEUUID getServiceDataUUID(int){return BLEUUID();}
  BLEAddress getAddress(){return BLEAddress{addr};} int getRSSI(){return rssi;} };
struct BLEAdvertisedDeviceCallbacks{ virtual ~BLEAdvertisedDeviceCallbacks(){} virtual void onResult(BLEAdvertisedDevice)=0; };
struct BLEScan{ BLEAdvertisedDeviceCallbacks* cb=nullptr; void setAdvertisedDeviceCallbacks(BLEAdvertisedDeviceCallbacks*c,bool){cb=c;}
  void setActiveScan(bool){} void setInterval(int){} void setWindow(int){} void* start(int,bool){return nullptr;} void clearResults(){} };
extern BLEScan g_scan;
struct BLEDevice{ static void init(const char*){} static BLEScan* getScan(){return &g_scan;} };
