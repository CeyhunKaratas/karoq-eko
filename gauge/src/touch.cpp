// XPT2046 resistive touch, bit-banged (CYD has no third free SPI bus).
#include "touch.h"

#include <Arduino.h>

static const int T_CLK = 25, T_MOSI = 32, T_MISO = 39, T_CS = 33;
static const int T_X0 = 200, T_X1 = 3700, T_Y0 = 240, T_Y1 = 3800;
static const int T_Z_MIN = 400;

static uint16_t tpRead(uint8_t cmd) {
  for (int i = 7; i >= 0; i--) {
    digitalWrite(T_MOSI, (cmd >> i) & 1);
    digitalWrite(T_CLK, HIGH); delayMicroseconds(1);
    digitalWrite(T_CLK, LOW);  delayMicroseconds(1);
  }
  uint16_t v = 0;
  for (int i = 11; i >= 0; i--) {
    digitalWrite(T_CLK, HIGH); delayMicroseconds(1);
    digitalWrite(T_CLK, LOW);  delayMicroseconds(1);
    v |= digitalRead(T_MISO) << i;
  }
  return v;
}

void touchBegin() {
  pinMode(T_CLK, OUTPUT);
  pinMode(T_MOSI, OUTPUT);
  pinMode(T_CS, OUTPUT);
  pinMode(T_MISO, INPUT);
  digitalWrite(T_CS, HIGH);
  digitalWrite(T_CLK, LOW);
}

static bool sample(int* x, int* y) {
  digitalWrite(T_CS, LOW);
  int z = tpRead(0xB0) + 4095 - tpRead(0xC0);
  bool down = z > T_Z_MIN;
  int rx = 0, ry = 0;
  if (down) {
    for (int i = 0; i < 4; i++) { rx += tpRead(0x90); ry += tpRead(0xD0); }
    rx /= 4; ry /= 4;
  }
  tpRead(0x80);
  digitalWrite(T_CS, HIGH);
  if (!down) return false;
  *x = constrain(map(rx, T_X0, T_X1, 0, 319), 0, 319);
  *y = constrain(map(ry, T_Y0, T_Y1, 0, 239), 0, 239);
  return true;
}

static bool wasDown = false;
static uint32_t lastChange = 0, downSince = 0;
static bool longFired = false;

TouchEvent touchPoll(int* x, int* y) {
  int sx = 0, sy = 0;
  bool down = sample(&sx, &sy);
  TouchEvent ev = TouchEvent::None;
  if (down != wasDown && millis() - lastChange > 80) {
    wasDown = down;
    lastChange = millis();
    if (down) {
      downSince = millis();
      longFired = false;
      if (x) *x = sx;
      if (y) *y = sy;
    } else if (!longFired) {
      ev = TouchEvent::Tap;
    }
  }
  if (wasDown && !longFired && millis() - downSince > 1200) {
    longFired = true;
    ev = TouchEvent::LongPress;
  }
  return ev;
}
