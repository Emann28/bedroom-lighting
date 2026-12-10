// Your radar library's raw values (from the dashboard) must decode to real positions,
// and already-decoded values (other library versions) must pass through unchanged.
#include "common.cpp"
#include "Adafruit_MLX90640.h"
#include "LD2450.h"
float g_frame[768]; RadarTarget g_targets[3];
#include "../../firmware/Sensor_Node/Sensor_Node.ino"
int main(){
  Serial.quiet=true; setup(); int x,y,v, fails=0;
  struct { int16_t rx, ry, rv; int ex, ey, ev; } cases[] = {
    {-32755, -29330, 0,   13, 3438, 0},      // raw from your board: something 3.4 m ahead
    {8,      -31523, 8,   -8, 1245, -8},     // raw from your board: you, 1.2 m ahead
    {-200,   1500,   -30, -200, 1500, -30},  // already decoded (RBEGamer library): unchanged
    {350,    900,    12,  350, 900, 12} };
  for (auto& c : cases) {
    g_targets[0] = {1, c.rx, c.ry, c.rv, 0, 0, true};
    radarTarget(0, x, y, v);
    bool ok = x==c.ex && y==c.ey && v==c.ev; fails += !ok;
    printf("raw [%6d,%6d,%3d] -> x=%5d mm  y=%5d mm  speed=%3d cm/s  %s\n", c.rx, c.ry, c.rv, x, y, v, ok ? "ok" : "WRONG");
  }
  return fails;
}
