#pragma once
#include "Wire.h"
enum luxMethod{VEML_LUX_NORMAL,VEML_LUX_AUTO};
extern float g_ambient; extern int g_angle;
struct Adafruit_VEML7700{bool begin(TwoWire*){return true;} float readLux(luxMethod){ return g_ambient + 160.0f*(g_angle<0?0:g_angle)/180.0f; }};
