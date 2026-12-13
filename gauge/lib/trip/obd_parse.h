#pragma once
// Decodes raw ELM327 answers (as stored by the logger, spaces removed, lines joined with '|')
// and feeds them to the TripEngine. Shared by the firmware, the on-board replay mode and test_host.

#include "trip.h"

// Positive answer for a request: "22111A" -> finds "62111A..." and returns the data bytes.
// Returns the number of bytes, or -1 if there is no positive answer.
int obdPayload(const char* cmd, const char* raw, uint8_t* out, int maxLen);

// Known signals (checked on a 2020 Karoq 2.0 TDI).
// Returns true if cmd was a signal the engine uses and the answer was valid.
bool obdFeed(TripEngine& e, double t, const char* cmd, const char* raw);
