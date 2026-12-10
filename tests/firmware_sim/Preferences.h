#pragma once
#include <map>
extern std::map<std::string,double> g_flash;
struct Preferences { bool begin(const char*,bool){return true;}
  bool isKey(const char*k){return g_flash.count(k);}
  int getInt(const char*k,int d){return g_flash.count(k)?(int)g_flash[k]:d;} size_t putInt(const char*k,int v){g_flash[k]=v;return 4;}
  bool getBool(const char*k,bool d){return g_flash.count(k)?g_flash[k]!=0:d;} size_t putBool(const char*k,bool v){g_flash[k]=v;return 1;}
  float getFloat(const char*k,float d){return g_flash.count(k)?(float)g_flash[k]:d;} size_t putFloat(const char*k,float v){g_flash[k]=v;return 4;} };
