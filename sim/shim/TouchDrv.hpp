// Host stand-in for the SensorLib API used by eye_gallery.cpp. Touches come
// from the mouse; coordinates are panel-native, after the driver's mirroring.
#pragma once
#include <Arduino.h>
#include <Wire.h>

struct TouchPoint {
  int16_t x, y;
};

class TouchPoints {
 public:
  uint8_t           getPointCount() const { return count_; }
  const TouchPoint& getPoint(uint8_t i) const { return point_[i & 1]; }

 private:
  friend class TouchDrvCST92xx;
  TouchPoint point_[2] = {};
  uint8_t    count_ = 0;
};

class TouchDrvCST92xx {
 public:
  void setPins(int rst, int irq);
  bool begin(TwoWire&, uint8_t /*addr*/, int /*sda*/, int /*scl*/) { return true; }
  void setMaxCoordinates(uint16_t, uint16_t) {}
  void setMirrorXY(bool, bool) {}
  const char* getModelName() { return "SIM"; }
  bool isPressed();
  const TouchPoints& getTouchPoints();

 private:
  TouchPoints points_;
};
