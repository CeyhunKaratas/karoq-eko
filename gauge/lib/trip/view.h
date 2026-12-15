#pragma once
// Everything the screen shows. The UI only draws a View; it computes nothing.
// The trip engine fills it from live data; the demo fills it with sample values.

#include <stdint.h>

enum class Screen : uint8_t { Boot, Drive, Coast, Idle, Slow, NoLink };
enum class Tone : uint8_t { Green, White, Orange };

struct View {
  Screen screen = Screen::Drive;
  uint8_t link = 0;          // NoLink detail: 0 searching for the adapter, 1 adapter ok, ECU silent

  // drive / coast / idle / slow
  Tone  tone = Tone::White;
  float instant = 0;        // L/100 km (drive, coast) or L/h (idle, slow)
  int   speed = 0;          // km/h
  int8_t trend = 0;         // -1 trip average falling, +1 rising, 0 hidden
  float ref = 0;            // reference average, L/100 km
  bool  refIsTank = false;  // first ~3 km: reference is the tank average
  float freeKm = 0;         // distance driven with fuel cut this trip
  uint32_t stopSec = 0;     // current stop duration (idle)
  uint32_t tripIdleSec = 0; // idle time this trip
  float tripIdleL = 0;      // fuel burnt idling this trip

  // bottom strip
  float tripAvg = 0, tripKm = 0, tankAvg = 0;

  // boot summary
  float lastAvg = 0, lastKm = 0, lastFreeKm = 0;
  bool  tripDecided = false;  // coolant read yet?
  bool  tripContinues = false;
  bool  tripSoFar = false;      // boot screen: the numbers are the running trip, not the last one
  uint8_t newFaults = 0;
};
