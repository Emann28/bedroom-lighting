#pragma once
extern int g_angle; extern std::vector<int> g_moves;
struct Servo{void setPeriodHertz(int){} int attach(int,int,int){return 0;} void write(int a){g_angle=a; g_moves.push_back(a);}};
