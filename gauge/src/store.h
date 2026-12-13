#pragma once
// Persistent trip state on the SD card.
// Written to /state.tmp, then renamed over /state.bin, so a power cut mid-write
// leaves the previous copy intact.

#include <stddef.h>
#include <stdint.h>

#include "trip.h"

bool storeBegin();                    // mounts the SD card
bool storeLoad(TripState& st);        // false: no valid file (defaults used)
bool storeSave(const TripState& st);
bool storeReady();

// Raw drive log, same CSV format as the logger (t_ms,cmd,name,raw,value) so the
// replay tools work on it. One file per power-up: /drive_NNNN.csv
bool rawLogOpen();
void rawLogLine(uint32_t ms, const char* cmd, const char* raw);
void rawLogEvent(uint32_t ms, const char* text);
void rawLogFlush(bool force = false);
const char* rawLogName();

// History files (CSV, one line per finished trip / per refuel). Time comes from the phone
// (the web page sends it); empty while the clock has never been set since power-up.
void historyTrip(uint32_t tripNo, const Totals& t);
void historyTank(uint32_t refuelNo, const Totals& t, float levelAfter);
bool clockIsSet();
void clockIso(char* out, size_t n);   // "2026-12-13T21:05:00" or ""

// Appends one line to a CSV on the SD card, writing the header first if the file is new.
void storeAppendCsv(const char* path, const char* header, const char* line);
void rawLogClose();
