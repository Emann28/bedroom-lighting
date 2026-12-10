#pragma once
#include "Wire.h"
#define MLX90640_I2CADDR_DEFAULT 0x33
enum { MLX90640_8_HZ };
extern float g_frame[768];
struct Adafruit_MLX90640{ bool begin(int,TwoWire*){return true;} void setRefreshRate(int){} int getFrame(float*f){memcpy(f,g_frame,sizeof(g_frame));g_ms+=250;return 0;} };
