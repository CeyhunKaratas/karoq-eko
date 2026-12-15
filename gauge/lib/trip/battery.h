#pragma once
// Battery voltage around an engine run, from the adapter voltage and the engine speed.
// Plain C++ like the trip engine. Every value is reported as soon as it is known, so a power cut
// at ignition off loses the last one at most.
//   before  engine not running yet (only when the start was seen)
//   crank   lowest value from 3 s before to 2 s after the start (only when the start was seen)
//   charge  average 60-120 s after the engine was first seen running
//   after   ~1 s after the ignition went off (surface charge and consumers: not a rest voltage)

#include <stdint.h>

struct BatteryValue { const char* kind; float volts; };

class BatteryWatch {
 public:
  static constexpr float ENGINE_OFF_MAX_V = 13.2f;  // above this the alternator is working

  void volts(uint32_t ms, float v);
  void rpm(uint32_t ms, int rpm);
  void rpmRefused(uint32_t ms);     // the ECU answers but has no engine speed: ignition is off
  void ignitionOff(uint32_t ms);    // the ECU stopped answering
  bool next(BatteryValue* out);     // values to store, oldest first

 private:
  struct Sample { uint32_t ms; float v; };
  static const int RING = 24, OUT = 6;
  Sample ring_[RING];               // samples before the start
  int head_ = 0, count_ = 0;
  BatteryValue out_[OUT];
  int outN_ = 0;

  int rpm_ = -1;
  bool running_ = false, startSeen_ = false, crankDone_ = false, chargeDone_ = false, afterDone_ = false;
  uint32_t startMs_ = 0, afterMs_ = 0, refusedMs_ = 0;
  float crank_ = 0, chargeSum_ = 0, after_ = 0;
  int chargeN_ = 0;

  void add(const char* kind, float v);
  void finishCrank();
  void finishCharge();
};
