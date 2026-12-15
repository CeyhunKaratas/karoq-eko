#include "battery.h"

static const int RUN_RPM = 400;

void BatteryWatch::add(const char* kind, float v) {
  if (outN_ < OUT) out_[outN_++] = {kind, v};
}

bool BatteryWatch::next(BatteryValue* out) {
  if (!outN_) return false;
  *out = out_[0];
  for (int i = 1; i < outN_; i++) out_[i - 1] = out_[i];
  outN_--;
  return true;
}

void BatteryWatch::finishCrank() {
  if (startSeen_ && !crankDone_ && crank_ > 0) add("crank", crank_);
  crankDone_ = true;
}

void BatteryWatch::finishCharge() {
  if (!chargeDone_ && chargeN_) add("charge", chargeSum_ / chargeN_);
  chargeDone_ = true;
}

void BatteryWatch::volts(uint32_t ms, float v) {
  if (v < 5 || v > 20) return;
  if (!running_) {
    if (v > ENGINE_OFF_MAX_V) return;  // engine already running, its speed just was not read yet
    ring_[head_] = {ms, v};
    head_ = (head_ + 1) % RING;
    if (count_ < RING) count_++;
    return;
  }
  if (rpm_ < RUN_RPM) {
    after_ = v;
    afterMs_ = ms;
    // stored right away: the power often goes a few seconds later
    if (refusedMs_ && ms - refusedMs_ >= 1000 && !afterDone_) {
      finishCrank();
      finishCharge();
      add("after", v);
      afterDone_ = true;
    }
  }
  uint32_t t = ms - startMs_;
  if (t <= 2000) {
    if (startSeen_ && (crank_ == 0 || v < crank_)) crank_ = v;
    return;
  }
  finishCrank();
  if (t < 60000) return;
  if (t > 120000) finishCharge();
  else if (rpm_ >= RUN_RPM) { chargeSum_ += v; chargeN_++; }
}

void BatteryWatch::rpmRefused(uint32_t ms) {
  if (running_ && rpm_ < RUN_RPM && !refusedMs_) refusedMs_ = ms;
}

void BatteryWatch::rpm(uint32_t ms, int r) {
  refusedMs_ = 0;  // at a traffic light the stopped engine still reports 0
  bool wasOff = rpm_ >= 0 && rpm_ < RUN_RPM;
  rpm_ = r;
  if (running_ || r < RUN_RPM) return;
  running_ = true;
  startMs_ = ms;
  startSeen_ = wasOff;
  if (!startSeen_) return;
  // the voltage dip comes just before the engine reaches 400 rpm
  float before = 0;
  for (int i = 0; i < count_; i++) {
    if (ms - ring_[i].ms > 3000) { if (ring_[i].v > before) before = ring_[i].v; }
    else if (crank_ == 0 || ring_[i].v < crank_) crank_ = ring_[i].v;
  }
  if (before > 0) add("before", before);
}

void BatteryWatch::ignitionOff(uint32_t ms) {
  if (rpm_ >= RUN_RPM) return;  // engine still running at the last answer: a link problem, keep measuring
  if (running_) {
    finishCrank();
    finishCharge();
    // a stop at a traffic light leaves an old value: only take a fresh one
    if (!afterDone_ && after_ > 0 && ms - afterMs_ < 15000) add("after", after_);
  }
  rpm_ = -1;
  running_ = startSeen_ = crankDone_ = chargeDone_ = afterDone_ = false;
  refusedMs_ = 0;
  crank_ = chargeSum_ = after_ = 0;
  chargeN_ = head_ = count_ = 0;
}
