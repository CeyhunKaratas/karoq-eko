// PC test for the battery tracker: synthetic runs, then real logs given as arguments.
//   g++ -std=c++17 -O2 -Ilib/trip test_host/battery_test.cpp lib/trip/battery.cpp -o test_host/battery_test.exe
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>

#include "battery.h"

static int failures = 0;
static std::string take(BatteryWatch& b) {
  std::string s;
  BatteryValue v;
  char t[40];
  while (b.next(&v)) { snprintf(t, sizeof(t), "%s=%.2f ", v.kind, v.volts); s += t; }
  return s;
}
static void check(const char* what, const std::string& got, const char* want) {
  bool ok = got == want;
  printf("%s %-34s %s\n", ok ? "ok  " : "FAIL", what, got.c_str());
  if (!ok) { printf("     wanted %s\n", want); failures++; }
}
static void run(BatteryWatch& b, uint32_t from, uint32_t to, int rpm, float v, uint32_t step = 5000) {
  for (uint32_t t = from; t < to; t += step) { b.rpm(t, rpm); b.volts(t + 50, v); }
}

int main(int argc, char** argv) {
  { BatteryWatch b; run(b, 5000, 200000, 770, 14.5f); run(b, 200000, 204000, 0, 12.4f, 500);
    b.ignitionOff(209000); check("already running", take(b), "charge=14.50 after=12.40 "); }
  { BatteryWatch b; b.volts(3000, 14.7f); run(b, 5000, 30000, 770, 14.5f); run(b, 30000, 33000, 0, 12.4f, 500);
    b.ignitionOff(38000); check("short run, voltage before rpm", take(b), "after=12.40 "); }
  { BatteryWatch b; run(b, 1000, 8000, 0, 12.5f, 500); run(b, 8000, 9000, 200, 9.8f, 300);
    run(b, 9000, 140000, 800, 14.6f, 1000); check("start seen", take(b), "before=12.50 crank=9.80 charge=14.60 "); }
  { BatteryWatch b; run(b, 0, 100000, 770, 14.5f); b.ignitionOff(105000);
    check("link lost while running", take(b), ""); run(b, 106000, 130000, 770, 14.5f);
    check("...measures on", take(b), "charge=14.50 "); }
  { BatteryWatch b; run(b, 0, 130000, 770, 14.5f); run(b, 130000, 135000, 0, 12.1f, 500); run(b, 135000, 200000, 770, 14.5f);
    run(b, 200000, 200400, 0, 14.0f, 500); b.ignitionOff(206000);
    check("stop-start, then off", take(b), "charge=14.50 after=14.00 "); }
  { BatteryWatch b; run(b, 0, 130000, 770, 14.5f); run(b, 130000, 160000, 0, 12.1f, 500);
    check("traffic light: no value", take(b), "charge=14.50 ");
    for (uint32_t t = 160000; t < 163000; t += 300) { b.rpmRefused(t); b.volts(t + 50, 12.4f); }
    check("power cut after ignition off", take(b), "after=12.40 ");
    b.ignitionOff(168000); check("...not stored twice", take(b), ""); }
  { BatteryWatch b; run(b, 1000, 8000, 0, 12.5f, 500); b.ignitionOff(13000); check("ignition only", take(b), ""); }

  for (int i = 1; i < argc; i++) {
    FILE* f = fopen(argv[i], "r");
    if (!f) { printf("cannot open %s\n", argv[i]); failures++; continue; }
    BatteryWatch b;
    char l[256];
    std::string s;
    while (fgets(l, sizeof(l), f)) {
      if (l[0] == '#') { if (strstr(l, "ECU_LOST") || strstr(l, "BT_LOST")) b.ignitionOff(strtoul(l + 1, 0, 10)); }
      else {
        uint32_t ms = strtoul(l, 0, 10);
        char* p;
        if ((p = strstr(l, ",ATRV,ATRV,"))) b.volts(ms, atof(p + 11));
        else if (strstr(l, ",010C,010C,") && (p = strstr(l, "410C")) && strlen(p) >= 8) {
          char h[5] = {p[4], p[5], p[6], p[7], 0};
          b.rpm(ms, (int)strtol(h, 0, 16) / 4);
        } else if (strstr(l, ",010C,010C,7F01")) b.rpmRefused(ms);
      }
      s += take(b);
    }
    fclose(f);
    const char* n = strrchr(argv[i], '/');
    printf("     %-34s %s\n", n ? n + 1 : argv[i], s.c_str());
  }
  printf("%s\n", failures ? "FAILED" : "OK");
  return failures ? 1 : 0;
}
