#pragma once
// Decodes ELM327 answers to OBD services 03 / 07 / 0A (stored / pending / permanent fault codes).
// Plain C++ so it can be tested on the PC.
//
// raw: the ELM answer with spaces removed and lines joined by '|', e.g.
//   single frame  "43020562C101"           (CAN: count byte, then 2 bytes per code)
//   multi frame   "00A|0:43040562C1|1:01..." (length line, then numbered lines)
// Returns the number of codes written to out (each "P0562\0", 6 chars), or -1 if the answer
// is not a valid reply (NO DATA, error, timeout): then the stored list must not be changed.

int dtcDecode(const char* service, const char* raw, char out[][6], int maxCodes);
