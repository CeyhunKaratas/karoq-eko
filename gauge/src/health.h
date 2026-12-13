#pragma once
// Engine fault codes and battery, from the answers of the obd task.
//   faults.csv   at,kind,code,event       one line when a code appears ("new") or disappears ("gone")
//   battery.csv  at,rest_v,crank_min_v,charge_v   one line per engine start (or ignition-only session)
// Fault codes are only read, never cleared.

#include <stdint.h>

void healthBegin();
void healthFeed(uint32_t ms, const char* cmd, const char* raw);
void healthIgnitionOff(uint32_t ms);   // ECU stopped answering: write what the battery tracker has
uint8_t healthNewFaults();             // codes not yet shown on a boot summary
void healthNewFaultsShown();           // boot summary showed them
const char* healthFaultsNow();         // "stored: P0562 | pending: - | permanent: -" (or "not read")
