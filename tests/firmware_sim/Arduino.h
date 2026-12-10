#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <cmath>
#include <ctime>
#include <string>
#include <cstdlib>
#include <deque>
#include <vector>
#include <algorithm>
using std::min; using std::max;
extern uint32_t g_ms;
inline unsigned long millis(){return g_ms;} inline unsigned long micros(){return g_ms*1000UL;} inline void delay(int d){g_ms+=d;}
template<class T> T constrain(T x,T a,T b){return x<a?a:(x>b?b:x);}
inline float constrain(float x,int a,int b){return x<a?a:(x>b?b:x);}
inline size_t strlcpy(char*d,const char*s,size_t n){size_t l=strlen(s); if(n){size_t c=l<n-1?l:n-1; memcpy(d,s,c); d[c]=0;} return l;}
inline size_t strlcat(char*d,const char*s,size_t n){size_t dl=strlen(d); return dl+strlcpy(d+dl,s,n>dl?n-dl:0);}
struct String { std::string s; String(){} String(const char*c):s(c){} String(std::string x):s(x){}
  String& operator+=(char c){s+=c;return *this;} String& operator=(const char*c){s=c;return *this;}
  bool operator==(const char*c)const{return s==c;} const char* c_str()const{return s.c_str();}
  void trim(){size_t a=s.find_first_not_of(" \t");size_t b=s.find_last_not_of(" \t");s=(a==std::string::npos)?"":s.substr(a,b-a+1);}
  void toLowerCase(){for(auto&c:s)c=tolower(c);} int indexOf(const char*x)const{auto p=s.find(x);return p==std::string::npos?-1:(int)p;}
  unsigned length()const{return s.size();} char operator[](int i)const{return s[i];}
  String substring(int a)const{return String(s.substr(a));} String substring(int a,int b)const{return String(s.substr(a,b-a));}
  int indexOf(char c)const{auto p=s.find(c);return p==std::string::npos?-1:(int)p;}
  long toInt()const{return atol(s.c_str());} float toFloat()const{return atof(s.c_str());} };
struct SerialT { std::deque<char> in; bool quiet=false; void begin(long){} operator bool(){return true;} int available(){return in.size();} int read(){char c=in.front();in.pop_front();return c;}
  void setRxBufferSize(int){} void begin(long,int,int,int){}
  void print(const char*s){if(!quiet)fputs(s,stdout);} void print(float v,int d){if(!quiet)printf("%.*f",d,v);} void println(const char*s=""){if(!quiet)puts(s);}
  int printf(const char*f,...){if(quiet)return 0;va_list a;va_start(a,f);int r=vprintf(f,a);va_end(a);return r;} };
extern SerialT Serial, Serial2;
#define SERIAL_8N1 0
struct EspT{ uint32_t getFreeHeap(){return 123456;} }; extern EspT ESP;
// FreeRTOS
typedef std::deque<std::vector<char>>* QueueHandle_t;
inline QueueHandle_t xQueueCreate(int,int){return new std::deque<std::vector<char>>();}
extern int g_qsize;
inline int xQueueSend(QueueHandle_t q,const void*p,int){q->push_back(std::vector<char>((const char*)p,(const char*)p+g_qsize));return 1;}
inline int xQueueReceive(QueueHandle_t q,void*p,int){if(q->empty())return 0;memcpy(p,q->front().data(),q->front().size());q->pop_front();return 1;}
#define pdTRUE 1
#define pdMS_TO_TICKS(x) (x)
inline void vTaskDelay(int){}
inline int xTaskCreatePinnedToCore(void(*)(void*),const char*,int,void*,int,void*,int){return 1;}
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(x) (void)(x)
#define portEXIT_CRITICAL(x) (void)(x)
void configTzTime(const char*,const char*,const char*);
// GPIO: records solenoid presses (pin 5 going HIGH) and checks the coil is released after each
#define OUTPUT 1
#define HIGH 1
#define LOW 0
inline int g_pinLevel[64]; inline int g_presses = 0; inline unsigned long g_pressMs = 0;
inline void pinMode(int, int) {}
inline void digitalWrite(int pin, int v) {
  if (pin == 5 && v && !g_pinLevel[5]) { g_presses++; g_pressMs = g_ms; }
  if (pin == 5 && !v && g_pinLevel[5]) g_pressMs = g_ms - g_pressMs;   // now holds the pulse length
  g_pinLevel[pin] = v;
}
