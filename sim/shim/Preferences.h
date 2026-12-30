// Settings memory (NVS). Survives a board reset, not the end of the simulator.
#pragma once
#include <Arduino.h>
class Preferences {
 public:
  bool     begin(const char*, bool = false) { return true; }
  void     end() {}
  uint8_t  getUChar(const char* key, uint8_t fallback) { return (uint8_t)getUInt(key, fallback); }
  size_t   putUChar(const char* key, uint8_t v) { return putUInt(key, v) ? 1 : 0; }
  uint32_t getUInt(const char* key, uint32_t fallback);
  size_t   putUInt(const char* key, uint32_t v);
};
