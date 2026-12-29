// Host stand-in for the parts of the ESP32 Arduino core this sketch uses.
// Implemented in sim/board.cpp. If the firmware starts using another core
// function, the simulator build fails here: add it to this file.
#pragma once

#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <type_traits>

using std::max;
using std::min;

#define PROGMEM
#define IRAM_ATTR
#define DRAM_ATTR
#define F(s) (s)
#define pgm_read_byte(p)  (*(const uint8_t*)(p))
#define pgm_read_word(p)  (*(const uint16_t*)(p))
#define pgm_read_dword(p) (*(const uint32_t*)(p))
#define ps_malloc malloc
#define constrain(v, lo, hi) ((v) < (lo) ? (lo) : ((v) > (hi) ? (hi) : (v)))

#define LOW  0
#define HIGH 1
#define INPUT        0x01
#define OUTPUT       0x03
#define INPUT_PULLUP 0x05

#define DEC 10
#define HEX 16

typedef int esp_err_t;
#define ESP_OK   0
#define ESP_FAIL (-1)

// 32 bit like on the ESP32, so wrap-around arithmetic behaves the same.
uint32_t millis(void);
uint32_t micros(void);
void     delay(uint32_t ms);
void     delayMicroseconds(uint32_t us);

void pinMode(uint8_t pin, uint8_t mode);
void digitalWrite(uint8_t pin, uint8_t value);
int  digitalRead(uint8_t pin);

void randomSeed(unsigned long seed);
long random(long howbig);
long random(long howsmall, long howbig);
long map(long x, long in_min, long in_max, long out_min, long out_max);

class SimSerial {
 public:
  void begin(unsigned long) {}
  void flush() {}
  int  available();
  int  read();
  void write_text(const char* s);
  void printf(const char* fmt, ...) __attribute__((format(printf, 2, 3)));

  void print(const char* s) { write_text(s); }
  void print(char c) { printf("%c", c); }
  void print(double v, int digits = 2) { printf("%.*f", digits, v); }
  template <typename T, typename = std::enable_if_t<std::is_integral_v<T>>>
  void print(T v, int base = DEC) {
    if (base == HEX) printf("%llX", (unsigned long long)std::make_unsigned_t<T>(v));
    else if (std::is_signed_v<T>) printf("%lld", (long long)v);
    else printf("%llu", (unsigned long long)v);
  }
  void println() { write_text("\n"); }
  template <typename... A>
  void println(A... args) { print(args...); println(); }
};
extern SimSerial Serial;
