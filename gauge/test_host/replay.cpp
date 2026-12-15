// PC test for the trip engine: synthetic checks + replay of real logger recordings.
//
// Build & run (from gauge/):
//   g++ -std=c++17 -O2 -Ilib/trip test_host/replay.cpp lib/trip/trip.cpp lib/trip/obd_parse.cpp -o test_host/replay.exe
//   test_host/replay.exe log_0001.csv log_0002.csv ...
// Each log file is one power-up; the stored state carries over from file to file.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>

#include "obd_parse.h"
#include "trip.h"

static int failures = 0;
#define CHECK(cond, ...)                                   \
  do {                                                     \
    if (!(cond)) {                                         \
      failures++;                                          \
      printf("  FAIL %s:%d  ", __FILE__, __LINE__);        \
      printf(__VA_ARGS__);                                 \
      printf("\n");                                        \
    }                                                      \
  } while (0)

static bool near(double a, double b, double tol) { return fabs(a - b) <= tol; }

static const char* screenName(Screen s) {
  switch (s) {
    case Screen::Boot: return "boot";
    case Screen::Drive: return "drive";
    case Screen::Coast: return "coast";
    case Screen::Idle: return "idle";
    case Screen::Slow: return "slow";
    case Screen::NoLink: return "nolink";
  }
  return "?";
}

// synthetic
// Feeds flow/speed/rpm at 3 Hz.
static void drive(TripEngine& e, double& t, double secs, float kmh, float lh, float rpm = 1500) {
  for (double end = t + secs; t < end; t += 1.0 / 3) {
    e.onSpeed(t, kmh);
    e.onRpm(t, rpm);
    e.onFlow(t, lh);
  }
}

static void synthetic() {
  printf("== synthetic checks\n");
  TripEngine e;
  TripState st;
  double t = 0;

  // cold start -> new trip; 6 minutes at 50 km/h, 3 L/h = 5 km, 0.3 L, 6.0 L/100
  e.begin(st, t);
  e.onCoolant(t, 20);
  e.onTank(t, 40);
  CHECK(e.tripDecided() && !e.tripContinued(), "cold start should start a new trip");
  drive(e, t, 360, 50, 3);
  CHECK(near(e.state().trip.km, 5, 0.02), "km %.3f", e.state().trip.km);
  CHECK(near(e.state().trip.fuelL, 0.3, 0.002), "fuel %.4f", e.state().trip.fuelL);
  CHECK(near(e.state().trip.avg(), 6.0, 0.05), "avg %.2f", e.state().trip.avg());
  View v = e.view(t, false);
  CHECK(v.screen == Screen::Drive, "screen %s", screenName(v.screen));
  CHECK(near(v.instant, 6.0, 0.05), "instant %.2f", v.instant);
  CHECK(v.tone == Tone::White, "tone should be white at the average");

  // economical stretch -> green, then hard -> orange
  drive(e, t, 10, 50, 2.0f);
  CHECK(e.view(t, false).tone == Tone::Green, "4 L/100 vs 6 avg should be green");
  drive(e, t, 10, 50, 5.0f);
  CHECK(e.view(t, false).tone == Tone::Orange, "10 L/100 vs 6 avg should be orange");

  // fuel cut: 60 s at 60 km/h, flow 0 -> 1 km free
  double free0 = e.state().trip.freeKm;
  drive(e, t, 60, 60, 0);
  v = e.view(t, false);
  CHECK(v.screen == Screen::Coast, "screen %s", screenName(v.screen));
  CHECK(near(e.state().trip.freeKm - free0, 1.0, 0.02), "free km %.3f", e.state().trip.freeKm - free0);
  drive(e, t, 1, 60, 3);
  CHECK(e.view(t, false).screen == Screen::Drive, "back to drive after the cut");

  // idle: 120 s at 0 km/h, 0.9 L/h
  double idle0 = e.state().trip.idleSec;
  drive(e, t, 120, 0, 0.9f, 780);
  v = e.view(t, false);
  CHECK(v.screen == Screen::Idle, "screen %s", screenName(v.screen));
  CHECK(near(v.instant, 0.9, 0.01), "idle L/h %.2f", v.instant);
  CHECK(near(e.state().trip.idleSec - idle0, 120, 1), "idle s %.1f", e.state().trip.idleSec - idle0);
  CHECK(v.stopSec >= 118 && v.stopSec <= 121, "stop s %u", (unsigned)v.stopSec);

  // slow
  drive(e, t, 5, 6, 2);
  CHECK(e.view(t, false).screen == Screen::Slow, "6 km/h should be slow");

  // link lost
  CHECK(e.view(t + 10, false).screen == Screen::NoLink, "no samples for 10 s should be no link");

  // power-off / warm restart -> same trip
  TripState saved = e.state();
  double km = saved.trip.km;
  t += 600;
  e.begin(saved, t);
  v = e.view(t, true);
  CHECK(v.screen == Screen::Boot && !v.tripDecided, "boot before coolant");
  e.onCoolant(t, 85);
  CHECK(e.tripContinued(), "warm engine should continue the trip");
  CHECK(near(e.state().trip.km, km, 1e-6), "trip km kept");
  v = e.view(t, true);
  CHECK(near(v.lastKm, km, 0.01) && v.tripSoFar, "boot shows the continuing trip");

  // cold restart -> new trip, old one becomes lastTrip
  saved = e.state();
  t += 7200;
  e.begin(saved, t);
  e.onCoolant(t, 15);
  CHECK(!e.tripContinued() && e.state().trip.km == 0, "cold engine should start a new trip");
  CHECK(near(e.state().lastTrip.km, km, 1e-6), "previous trip kept as lastTrip");
  CHECK(near(e.view(t, true).lastKm, km, 0.01), "boot shows the finished trip");

  // started and moved a little, then cold again: not a trip
  uint32_t no = e.state().tripNo;
  drive(e, t, 36, 30, 3);  // 0.3 km
  for (int i = 0; i < 2; i++) {
    saved = e.state();
    t += 7200;
    e.begin(saved, t);
    CHECK(near(e.view(t, true).lastKm, km, 0.01), "boot should skip the short trip");
    e.onCoolant(t, i ? 15 : 85);
    v = e.view(t, true);
    CHECK(near(v.lastKm, km, 0.01) && !v.tripSoFar, "boot should show the last real trip");
  }
  CHECK(e.state().tripNo == no && near(e.state().lastTrip.km, km, 1e-6), "short trip must not be kept");
  CHECK(e.state().trip.km == 0, "short trip dropped");

  // refuel: after a long tank (> 20 km) the tank jumps 40 -> 55 while standing
  drive(e, t, 1800, 50, 3);
  drive(e, t, 5, 0, 0.9f, 780);
  double tankKm = e.state().tank.km;
  e.onTank(t, 55);
  CHECK(e.state().tank.km == 0 && e.state().refuels == 1, "refuel should reset the tank");
  CHECK(e.state().prevTankAvg > 0 || tankKm <= 20, "previous tank average kept");

  // new trip right after refuelling: first 3 km use the previous tank's average
  saved = e.state();
  t += 7200;
  e.begin(saved, t);
  e.onCoolant(t, 15);
  drive(e, t, 60, 50, 3);
  v = e.view(t, false);
  CHECK(v.refIsTank, "first km: reference should be the tank average");
  CHECK(near(v.ref, e.state().prevTankAvg, 0.01), "ref %.2f vs previous tank %.2f", v.ref, e.state().prevTankAvg);

  printf("  %s\n", failures ? "synthetic checks FAILED" : "synthetic checks ok");
}

// replay
struct Stats {
  double secs[6] = {0};
  double tone[3] = {0};
  int transitions = 0;
  int toneChanges = 0;
};

static void replay(const char* path, TripEngine& e, TripState& st) {
  FILE* f = fopen(path, "rb");
  if (!f) { printf("%s: cannot open\n", path); return; }
  char line[1024];
  double t0 = -1, tPrev = -1, tView = -1;
  Stats s;
  Screen last = Screen::Boot;
  int lastTone = -1;
  int fed = 0;
  // reference integration like tools/analyze_log.py (111A step integral), for comparison
  double refFuel = 0, refFlow = -1, refT = -1;

  while (fgets(line, sizeof(line), f)) {
    if (line[0] < '0' || line[0] > '9') continue;          // header and '#' event lines
    char* p[5] = {0};
    int k = 0;
    p[k++] = line;
    for (char* c = line; *c && k < 5; c++)
      if (*c == ',') { *c = 0; p[k++] = c + 1; }
    if (k < 4) continue;
    char* nl = strpbrk(p[3], "\r\n");
    if (nl) *nl = 0;
    double t = atof(p[0]) / 1000.0;
    if (t0 < 0) { t0 = t; e.begin(st, t); tView = t; }

    if (!strcmp(p[1], "22111A")) {
      uint8_t b[4];
      if (obdPayload("22111A", p[3], b, 4) >= 2) {
        if (refFlow >= 0 && t - refT < 5) refFuel += refFlow * (t - refT) / 3600;
        refFlow = (int16_t)(b[0] << 8 | b[1]) / 100.0; refT = t;
      }
    }
    if (obdFeed(e, t, p[1], p[3])) fed++;

    // sample the screen every 0.25 s of log time
    for (; tView <= t; tView += 0.25) {
      View v = e.view(tView, tView - t0 < 3);
      s.secs[(int)v.screen] += 0.25;
      if (v.screen == Screen::Drive) {
        s.tone[(int)v.tone] += 0.25;
        if (lastTone >= 0 && lastTone != (int)v.tone) s.toneChanges++;
        lastTone = (int)v.tone;
      }
      if (v.screen != last) { s.transitions++; last = v.screen; }
    }
    tPrev = t;
  }
  fclose(f);
  st = e.state();
  if (t0 < 0) { printf("== %s: empty\n", path); return; }

  const Totals& tr = st.trip;
  printf("== %s  (%.1f min, %d samples)\n", path, (tPrev - t0) / 60, fed);
  printf("  trip #%u %s: %.2f km  %.3f L  avg %.1f  free %.2f km  idle %.0f s / %.3f L\n", (unsigned)st.tripNo,
         e.tripDecided() ? (e.tripContinued() ? "continued" : "new") : "undecided", tr.km, tr.fuelL, tr.avg(),
         tr.freeKm, tr.idleSec, tr.idleL);
  printf("  tank: %.2f km  %.3f L  avg %.1f  level %.0f L  refuels %u\n", st.tank.km, st.tank.fuelL, st.tank.avg(),
         st.tankLevel, (unsigned)st.refuels);
  printf("  111A integral (analyze_log style): %.3f L\n", refFuel);
  printf("  screens:");
  for (int i = 0; i < 6; i++) if (s.secs[i] > 0) printf(" %s %.0fs", screenName((Screen)i), s.secs[i]);
  printf("  | drive tone: green %.0fs white %.0fs orange %.0fs | screen changes %d, tone changes %d\n", s.tone[0],
         s.tone[1], s.tone[2], s.transitions, s.toneChanges);
}

int main(int argc, char** argv) {
  synthetic();
  TripConfig cfg;
  // optional tuning: TRIP_WIN=<instant window s> TRIP_HOLD=<tone hold s>
  if (getenv("TRIP_WIN")) cfg.instWindowSec = atof(getenv("TRIP_WIN"));
  if (getenv("TRIP_HOLD")) cfg.toneHoldSec = atof(getenv("TRIP_HOLD"));
  TripEngine e(cfg);
  TripState st;
  for (int i = 1; i < argc; i++) replay(argv[i], e, st);
  printf("\n%s (%d failures)\n", failures ? "FAILED" : "OK", failures);
  return failures ? 1 : 0;
}
