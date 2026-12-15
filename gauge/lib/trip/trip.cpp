#include "trip.h"

#include <math.h>

static void addTo(Totals& a, const Totals& b) {
  a.fuelL += b.fuelL; a.km += b.km; a.freeKm += b.freeKm; a.idleSec += b.idleSec; a.idleL += b.idleL;
}

void TripEngine::begin(const TripState& st, double t) {
  st_ = st;
  if (st_.magic != TripState().magic) st_ = TripState();
  decided_ = continued_ = false;
  tankSeenThisSession_ = false;
  tFlow_ = tSpeed_ = tRpm_ = -1;
  tLast_ = t;
  flow_ = speed_ = rpm_ = 0;
  ringHead_ = ringCount_ = 0;
  trendHead_ = trendCount_ = 0;
  tTrend_ = -1;
  driving_ = false;
  cutUntil_ = -1;
  stopSince_ = -1;
  tone_ = Tone::White;
  toneSince_ = -1;
  pending_ = Totals();
}

// Adds what happened since the previous sample, holding the previous values (step).
void TripEngine::integrate(double t) {
  double dt = t - tLast_;
  if (tLast_ < 0 || dt <= 0) { if (tLast_ < 0 || dt < 0) tLast_ = t; return; }
  tLast_ = t;
  bool linkOk = tFlow_ >= 0 && t - tFlow_ <= cfg_.linkTimeoutSec;
  if (dt > cfg_.maxGapSec || !linkOk) return;

  Totals d;
  d.fuelL = flow_ * dt / 3600.0;
  d.km = speed_ * dt / 3600.0;
  if (speed_ > cfg_.driveMinKmh && flow_ <= cfg_.cutMaxLh) d.freeKm = d.km;
  if (speed_ < 0.5f && rpm_ > cfg_.idleMinRpm) { d.idleSec = dt; d.idleL = d.fuelL; }

  addTo(st_.tank, d);
  addTo(decided_ ? st_.trip : pending_, d);
}

void TripEngine::onFlow(double t, float lh) {
  integrate(t);
  if (lh < 0) lh = 0;
  flow_ = lh;
  tFlow_ = t;
  ring_[ringHead_] = {t, flow_, speed_};
  ringHead_ = (ringHead_ + 1) % RING;
  if (ringCount_ < RING) ringCount_++;
  if (speed_ > cfg_.driveMinKmh && flow_ <= cfg_.cutMaxLh) cutUntil_ = t + cfg_.cutExitSec;
  updateTone(t);
  updateTrend(t);
}

void TripEngine::onSpeed(double t, float kmh) {
  integrate(t);
  if (kmh < 0) kmh = 0;
  if (kmh >= 0.5f) stopSince_ = -1;
  else if (speed_ >= 0.5f || stopSince_ < 0) stopSince_ = t;
  speed_ = kmh;
  tSpeed_ = t;
  if (!driving_ && kmh >= cfg_.driveMinKmh) driving_ = true;
  if (driving_ && kmh < cfg_.driveExitKmh) driving_ = false;
}

void TripEngine::onRpm(double t, float rpm) {
  integrate(t);
  rpm_ = rpm;
  tRpm_ = t;
}

void TripEngine::onCoolant(double t, float c) {
  integrate(t);
  if (decided_) return;
  decided_ = true;
  continued_ = c >= cfg_.warmCoolantC;
  if (!continued_) {
    if (st_.trip.km >= cfg_.minTripKm) {
      st_.lastTrip = st_.trip;
      st_.tripNo++;
    }
    st_.trip = Totals();
    trendHead_ = trendCount_ = 0;
  }
  addTo(st_.trip, pending_);
  pending_ = Totals();
}

void TripEngine::onTank(double t, float litres) {
  integrate(t);
  if (litres <= 0) return;
  bool standing = speed_ < 0.5f;
  if (st_.tankLevel >= 0 && litres - st_.tankLevel >= cfg_.refuelMinL && (!tankSeenThisSession_ || standing)) {
    if (st_.tank.km > 20) st_.prevTankAvg = (float)st_.tank.avg();
    st_.lastTank = st_.tank;
    st_.tank = Totals();
    st_.refuels++;
  }
  st_.tankLevel = litres;
  tankSeenThisSession_ = true;
}

// Mean flow and speed over the last instWindowSec seconds.
float TripEngine::instant() const {
  if (!ringCount_) return 0;
  double now = ring_[(ringHead_ - 1 + RING) % RING].t, sf = 0, ss = 0;
  int n = 0;
  for (int i = 0; i < ringCount_; i++) {
    const S& r = ring_[(ringHead_ - 1 - i + RING) % RING];
    if (now - r.t > cfg_.instWindowSec) break;
    sf += r.flow; ss += r.speed; n++;
  }
  float f = (float)(sf / n), sp = (float)(ss / n);
  if (!driving_) return f;                   // L/h
  return sp >= 1 ? f / sp * 100.0f : 0;      // L/100 km
}

float TripEngine::reference(bool* isTank) const {
  *isTank = false;
  float tripAvg = (float)st_.trip.avg();
  if (st_.trip.km >= cfg_.tankRefKm && tripAvg > 0) return tripAvg;
  *isTank = true;
  if (st_.tank.km >= cfg_.tankRefKm && st_.tank.avg() > 0) return (float)st_.tank.avg();
  if (st_.prevTankAvg > 0) return st_.prevTankAvg;
  *isTank = false;
  return tripAvg;  // may be 0 = no reference yet
}

void TripEngine::updateTone(double t) {
  if (!driving_) return;
  if (toneSince_ >= 0 && t - toneSince_ < cfg_.toneHoldSec) return;
  Tone before = tone_;
  bool isTank;
  float ref = reference(&isTank);
  if (ref <= 0) { tone_ = Tone::White; return; }
  float r = instant() / ref;
  float lo = 1 - cfg_.toneBand, hi = 1 + cfg_.toneBand, h = cfg_.toneHyst;
  switch (tone_) {
    case Tone::Green:  if (r > lo + h) tone_ = r >= hi ? Tone::Orange : Tone::White; break;
    case Tone::Orange: if (r < hi - h) tone_ = r <= lo ? Tone::Green : Tone::White; break;
    case Tone::White:
      if (r <= lo - h) tone_ = Tone::Green;
      else if (r >= hi + h) tone_ = Tone::Orange;
      break;
  }
  if (tone_ != before) toneSince_ = t;
}

void TripEngine::updateTrend(double t) {
  if (tTrend_ >= 0 && t - tTrend_ < 5) return;
  tTrend_ = t;
  trend_[trendHead_] = {t, (float)st_.trip.avg()};
  trendHead_ = (trendHead_ + 1) % TREND;
  if (trendCount_ < TREND) trendCount_++;
}

View TripEngine::view(double t, bool bootScreen) const {
  View v;
  bool tankRef;
  v.ref = reference(&tankRef);
  v.refIsTank = tankRef;
  v.tripAvg = (float)st_.trip.avg();
  v.tripKm = (float)st_.trip.km;
  v.tankAvg = (float)(st_.tank.km >= cfg_.tankRefKm ? st_.tank.avg() : st_.prevTankAvg);
  v.freeKm = (float)st_.trip.freeKm;
  v.tripIdleSec = (uint32_t)st_.trip.idleSec;
  v.tripIdleL = (float)st_.trip.idleL;
  v.speed = (int)lroundf(speed_);

  if (bootScreen) {
    v.screen = Screen::Boot;
    v.tripDecided = decided_;
    v.tripContinues = continued_;
    // the stored trip, or the one before it when that is over or too short to count
    bool current = st_.trip.km >= cfg_.minTripKm && (!decided_ || continued_);
    const Totals& shown = current ? st_.trip : st_.lastTrip;
    v.tripSoFar = current && decided_;
    v.lastAvg = (float)shown.avg();
    v.lastKm = (float)shown.km;
    v.lastFreeKm = (float)shown.freeKm;
    return v;
  }

  if (tFlow_ < 0 || t - tFlow_ > cfg_.linkTimeoutSec) { v.screen = Screen::NoLink; return v; }

  v.instant = instant();
  if (t < cutUntil_ && speed_ > cfg_.driveExitKmh) {
    v.screen = Screen::Coast;
  } else if (speed_ < 0.5f) {
    v.screen = Screen::Idle;
    v.stopSec = stopSince_ >= 0 ? (uint32_t)(t - stopSince_) : 0;
  } else if (!driving_) {
    v.screen = Screen::Slow;
  } else {
    v.screen = Screen::Drive;
    v.tone = v.ref > 0 ? tone_ : Tone::White;
    // trend: trip average now vs ~trendWindowSec ago (only once the trip average is the reference)
    if (st_.trip.km >= cfg_.tankRefKm && trendCount_ > 1) {
      const A& now = trend_[(trendHead_ - 1 + TREND) % TREND];
      for (int i = trendCount_ - 1; i >= 1; i--) {
        const A& old = trend_[(trendHead_ - 1 - i + TREND) % TREND];
        if (now.t - old.t <= cfg_.trendWindowSec + 1) {
          float d = now.avg - old.avg;
          if (now.t - old.t >= cfg_.trendWindowSec * 0.8 && fabsf(d) >= cfg_.trendMin) v.trend = d < 0 ? -1 : 1;
          break;
        }
      }
    }
  }
  return v;
}
