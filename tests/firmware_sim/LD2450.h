#pragma once
#include "Arduino.h"
struct RadarTarget{ uint16_t id; int16_t x,y,speed; uint16_t resolution, distance; bool valid; };
extern RadarTarget g_targets[3];
struct LD2450{ void begin(SerialT&,bool){} int read(){return 0;} int getSensorSupportedTargetCount(){return 3;} RadarTarget getTarget(int i){return g_targets[i];} };
