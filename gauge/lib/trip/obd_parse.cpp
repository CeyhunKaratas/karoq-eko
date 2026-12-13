#include "obd_parse.h"

#include <stdio.h>
#include <string.h>

static int hexv(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

int obdPayload(const char* cmd, const char* raw, uint8_t* out, int maxLen) {
  int h = hexv(cmd[0]), l = hexv(cmd[1]);
  if (h < 0 || l < 0) return -1;
  char prefix[16];
  snprintf(prefix, sizeof(prefix), "%02X%s", h * 16 + l + 0x40, cmd + 2);
  const char* p = strstr(raw, prefix);
  if (!p) return -1;
  p += strlen(prefix);
  int n = 0;
  while (n < maxLen) {
    int a = hexv(p[0]), b = a >= 0 ? hexv(p[1]) : -1;
    if (a < 0 || b < 0) break;
    out[n++] = (uint8_t)(a * 16 + b);
    p += 2;
  }
  return n;
}

bool obdFeed(TripEngine& e, double t, const char* cmd, const char* raw) {
  uint8_t b[8];
  int n = obdPayload(cmd, raw, b, sizeof(b));
  if (n < 0) return false;
  if (!strcmp(cmd, "22111A") && n >= 2) {          // fuel flow, s16 / 100 L/h
    e.onFlow(t, (int16_t)(b[0] << 8 | b[1]) / 100.0f);
  } else if (!strcmp(cmd, "010D") && n >= 1) {     // speed km/h
    e.onSpeed(t, b[0]);
  } else if (!strcmp(cmd, "010C") && n >= 2) {     // rpm
    e.onRpm(t, (b[0] << 8 | b[1]) / 4.0f);
  } else if (!strcmp(cmd, "0105") && n >= 1) {     // coolant °C
    e.onCoolant(t, b[0] - 40.0f);
  } else if (!strcmp(cmd, "22100C") && n >= 2) {   // tank level, u16 / 100 L
    e.onTank(t, (b[0] << 8 | b[1]) / 100.0f);
  } else {
    return false;
  }
  return true;
}
