// Arduino.h - host stub for the equivalence tests. Just enough of the ESP32
// Arduino core for the session logic: a simulated clock, Print, Serial and the
// maths helpers the core exports.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <algorithm>
#include <cmath>
using std::max;
using std::min;
using std::isnan;

#define PI 3.1415926535897932384626433832795
#define HIGH 1
#define LOW 0
#define INPUT_PULLUP 2
#define OUTPUT 1
#define constrain(amt, low, high) ((amt) < (low) ? (low) : ((amt) > (high) ? (high) : (amt)))

extern uint64_t g_simUs;                 // simulated time, microseconds
inline uint32_t millis() { return (uint32_t)(g_simUs / 1000); }
inline uint32_t micros() { return (uint32_t)g_simUs; }
void delay(uint32_t ms);
inline void pinMode(int, int) {}
inline void digitalWrite(int, int) {}
int  digitalRead(int pin);
long random(long lo, long hi);
void randomSeed(unsigned long s);
uint32_t esp_random();

class Print {
 public:
  virtual ~Print() {}
  virtual size_t write(uint8_t c) = 0;
  virtual size_t write(const uint8_t *buf, size_t n) {
    for (size_t i = 0; i < n; i++) write(buf[i]);
    return n;
  }
  size_t write(const char *s) { return write((const uint8_t *)s, strlen(s)); }
  size_t print(const char *s) { return write(s); }
  size_t println(const char *s) { size_t n = write(s); return n + write("\r\n"); }
  size_t println() { return write("\r\n"); }
  size_t printf(const char *fmt, ...) __attribute__((format(printf, 2, 3))) {
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (n < 0) return 0;
    if (n >= (int)sizeof b) n = sizeof b - 1;
    return write((const uint8_t *)b, (size_t)n);
  }
};

class HostSerial : public Print {
 public:
  void begin(unsigned long) {}
  explicit operator bool() const { return true; }
  int available();
  int read();
  size_t write(uint8_t c) override;
  using Print::write;
};
extern HostSerial Serial;
