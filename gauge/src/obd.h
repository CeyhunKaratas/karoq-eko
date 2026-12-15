#pragma once
// Live connection to the car: Bluetooth to the ELM327 adapter, query loop.
// Runs as its own FreeRTOS task on core 0 so the screen (core 1) never waits for the adapter.
// Answers are handed over through a queue; the main loop feeds them to the trip engine and the raw log.

#include <Arduino.h>
#include <stdint.h>

enum class LinkState : uint8_t {
  SearchingAdapter,  // Bluetooth not connected
  WaitingEcu,        // adapter connected, engine ECU silent (ignition off?)
  Running,           // answers coming
};

struct ObdAnswer {
  uint32_t ms;       // millis() when the answer arrived
  char cmd[8];       // request without the count suffix, e.g. "22111A"
  char raw[72];      // ELM answer, spaces removed, lines joined with '|'
};

void obdBegin();  // starts the task
void obdSetAdapter(const String& addr, const String& name);  // empty addr: back to the default
LinkState obdState();
bool obdNext(ObdAnswer* out);         // next answer from the queue (non-blocking)
const char* obdAdapterName();
void obdPause(bool paused);           // true: disconnect and stay off (WiFi time)
