#pragma once
// Trip engine: turns ECU samples into totals, averages and the screen View.
// Plain C++ (no Arduino): the same code runs on the board and in test_host/ on the PC.
//
// Time is in seconds (double), from any monotonic clock.

#include <stdint.h>

#include "view.h"

struct Totals {
  double fuelL = 0;    // fuel used
  double km = 0;       // distance
  double freeKm = 0;   // distance with fuel cut (engine braking)
  double idleSec = 0;  // standing with engine running
  double idleL = 0;    // fuel used while idling
  double avg() const { return km > 0.05 ? fuelL / km * 100.0 : 0; }
};

// Everything that must survive power-off. Stored as-is (binary) by the firmware.
struct TripState {
  uint32_t magic = 0x4B415232;  // "KAR2"; change when the layout changes
  Totals trip;                  // current trip
  Totals lastTrip;              // previous finished trip (boot summary)
  Totals tank;                  // since last refuel
  Totals lastTank;              // the tank before the last refuel (history)
  float prevTankAvg = 0;        // average of the previous tank (reference fallback)
  float tankLevel = -1;         // last known tank level, L (-1 = unknown)
  uint32_t tripNo = 1;          // number of the current trip
  uint32_t refuels = 0;
};

struct TripConfig {
  float minTripKm = 1;         // shorter trips are not kept (engine started for a moment, parking moves)
  float warmCoolantC = 50;     // coolant at start >= this: same trip continues
  float driveMinKmh = 10;      // L/100 shown from this speed
  float driveExitKmh = 8;      // hysteresis
  float cutMaxLh = 0.05f;      // flow <= this while moving = fuel cut
  float cutExitSec = 0.6f;     // stay on the fuel cut screen this long after flow returns
  float idleMinRpm = 300;      // engine running
  float tankRefKm = 3;         // first km of a trip: reference is the tank average
  float toneBand = 0.10f;      // +-10 % around the reference
  float toneHyst = 0.02f;      // hysteresis on tone changes
  float toneHoldSec = 3;       // a tone stays at least this long (calmer screen in city traffic)
  float instWindowSec = 3;     // averaging window for the instant value
  float trendWindowSec = 60;   // trip average change measured over this
  float trendMin = 0.05f;      // L/100 change needed to show the trend arrow
  float refuelMinL = 5;        // tank level jump that counts as refuelling
  float linkTimeoutSec = 5;    // no fuel flow sample for this long: "no connection"
  float maxGapSec = 5;         // longer gaps are not integrated
};

class TripEngine {
 public:
  explicit TripEngine(const TripConfig& cfg = TripConfig()) : cfg_(cfg) {}
  void setConfig(const TripConfig& cfg) { cfg_ = cfg; }

  // Power-up with the stored state (or a default one).
  void begin(const TripState& st, double t);
  const TripState& state() const { return st_; }

  // ECU samples
  void onFlow(double t, float lh);
  void onSpeed(double t, float kmh);
  void onRpm(double t, float rpm);
  void onCoolant(double t, float c);
  void onTank(double t, float litres);

  // Screen for time t. bootScreen: still in the 3 s summary at power-up.
  View view(double t, bool bootScreen) const;

  // true once the coolant decided "continue" or "new trip"
  bool tripDecided() const { return decided_; }
  bool tripContinued() const { return continued_; }

 private:
  void integrate(double t);
  float instant() const;
  float reference(bool* isTank) const;

  TripConfig cfg_;
  TripState st_;
  bool decided_ = false, continued_ = false;
  bool tankSeenThisSession_ = false;

  // latest values
  double tFlow_ = -1, tSpeed_ = -1, tRpm_ = -1, tLast_ = -1;
  float flow_ = 0, speed_ = 0, rpm_ = 0;

  // instant average: ring buffer of (t, flow, speed)
  static const int RING = 64;
  struct S { double t; float flow, speed; };
  S ring_[RING];
  int ringHead_ = 0, ringCount_ = 0;

  // trend: trip average sampled every 5 s
  static const int TREND = 16;
  struct A { double t; float avg; };
  A trend_[TREND];
  int trendHead_ = 0, trendCount_ = 0;
  double tTrend_ = -1;

  // screen state (updated with each sample, read by view())
  bool driving_ = false;
  double cutUntil_ = -1;
  double stopSince_ = -1;
  Tone tone_ = Tone::White;
  Totals pending_;  // driven before the coolant decided the trip
  void updateTone(double t);
  double toneSince_ = -1;
  void updateTrend(double t);
};
