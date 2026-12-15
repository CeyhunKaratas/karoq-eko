#include "store.h"

#include <Arduino.h>
#include <SD.h>
#include <Preferences.h>
#include <SPI.h>
#include <time.h>

static const int SD_SCK = 18, SD_MISO = 19, SD_MOSI = 23, SD_CS = 5;
static SPIClass sdSpi(VSPI);
static bool ready = false;

static const char* PATH = "/state.bin";
static const char* TMP = "/state.tmp";

struct Header { uint32_t size; uint32_t crc; };

static uint32_t crc32(const uint8_t* d, size_t n) {
  uint32_t c = 0xFFFFFFFF;
  for (size_t i = 0; i < n; i++) {
    c ^= d[i];
    for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320 & -(c & 1));
  }
  return ~c;
}

bool storeBegin() {
  sdSpi.begin(SD_SCK, SD_MISO, SD_MOSI, SD_CS);
  // every open-file slot costs ~4.6 KB of heap (4 KB sector cache): raw log + one more is all we use
  // the card sometimes does not answer right after power-up: try again, slower from the third time on
  const int TRIES = 5;
  for (int i = 0; i < TRIES; i++) {
    uint32_t t0 = millis();
    ready = SD.begin(SD_CS, sdSpi, i < 2 ? 20000000 : 4000000, "/sd", 3);
    if (ready && i == 0) break;
    Serial.printf("#SD_TRY,%d,%s,%ums,heap=%u\n", i + 1, ready ? "ok" : "fail", (unsigned)(millis() - t0),
                  (unsigned)ESP.getFreeHeap());
    if (ready) break;
    SD.end();
    delay(150);
  }
  return ready;
}

bool storeReady() { return ready; }

static bool readFile(const char* path, TripState& st) {
  File f = SD.open(path, FILE_READ);
  if (!f) return false;
  Header h;
  bool ok = f.read((uint8_t*)&h, sizeof(h)) == sizeof(h) && h.size == sizeof(TripState);
  TripState tmp;
  if (ok) ok = f.read((uint8_t*)&tmp, sizeof(tmp)) == sizeof(tmp);
  f.close();
  if (!ok || crc32((const uint8_t*)&tmp, sizeof(tmp)) != h.crc || tmp.magic != TripState().magic) return false;
  st = tmp;
  return true;
}

bool storeLoad(TripState& st) {
  if (!ready) return false;
  if (readFile(PATH, st)) return true;
  return readFile(TMP, st);  // power was cut between write and rename
}

bool storeSave(const TripState& st) {
  if (!ready) return false;
  File f = SD.open(TMP, FILE_WRITE);
  if (!f) return false;
  Header h{sizeof(TripState), crc32((const uint8_t*)&st, sizeof(st))};
  bool ok = f.write((const uint8_t*)&h, sizeof(h)) == sizeof(h) &&
            f.write((const uint8_t*)&st, sizeof(st)) == sizeof(st);
  f.close();
  if (!ok) return false;
  SD.remove(PATH);
  return SD.rename(TMP, PATH);
}

// raw log
static File rawFile;
static char rawName[24] = "-";
static uint32_t rawFlushAt = 0;

bool rawLogOpen() {
  if (!ready) return false;
  Preferences prefs;
  prefs.begin("gauge", false);
  uint32_t n = prefs.getUInt("logn", 0) + 1;
  prefs.putUInt("logn", n);
  prefs.end();
  snprintf(rawName, sizeof(rawName), "/drive_%04u.csv", (unsigned)n);
  rawFile = SD.open(rawName, FILE_WRITE);
  if (!rawFile) return false;
  rawFile.println("t_ms,cmd,name,raw,value");
  return true;
}

void rawLogLine(uint32_t ms, const char* cmd, const char* raw) {
  if (!rawFile) return;
  rawFile.printf("%u,%s,%s,%s,\n", (unsigned)ms, cmd, cmd, raw);
}

void rawLogEvent(uint32_t ms, const char* text) {
  if (!rawFile) return;
  rawFile.printf("#%u,%s\n", (unsigned)ms, text);
}

void rawLogClose() {
  if (rawFile) rawFile.close();
}

void rawLogFlush(bool force) {
  if (rawFile && (force || millis() - rawFlushAt > 1000)) {
    rawFile.flush();  // power can vanish when the ignition goes off
    rawFlushAt = millis();
  }
}

const char* rawLogName() { return rawName; }

// history
bool clockIsSet() { return time(nullptr) > 1700000000; }

void clockIso(char* out, size_t n) {
  if (!clockIsSet()) { if (n) out[0] = 0; return; }
  time_t t = time(nullptr);
  struct tm tm;
  localtime_r(&t, &tm);
  strftime(out, n, "%Y-%m-%dT%H:%M:%S", &tm);
}

void storeAppendCsv(const char* path, const char* header, const char* line) {
  if (!ready) return;
  bool fresh = !SD.exists(path);
  File f = SD.open(path, FILE_APPEND);
  if (!f) return;
  if (fresh) f.println(header);
  f.println(line);
  f.close();
}

void historyTrip(uint32_t no, const Totals& t) {
  char at[24], line[160];
  clockIso(at, sizeof(at));
  snprintf(line, sizeof(line), "%u,%s,%.2f,%.3f,%.2f,%.2f,%.1f,%.3f", (unsigned)no, at, t.km, t.fuelL, t.avg(),
           t.freeKm, t.idleSec / 60.0, t.idleL);
  storeAppendCsv("/trips.csv", "trip,ended_at,km,fuel_l,avg_l100,free_km,idle_min,idle_l", line);
}

void historyTank(uint32_t no, const Totals& t, float levelAfter) {
  char at[24], line[160];
  clockIso(at, sizeof(at));
  snprintf(line, sizeof(line), "%u,%s,%.1f,%.2f,%.2f,%.0f", (unsigned)no, at, t.km, t.fuelL, t.avg(), levelAfter);
  storeAppendCsv("/tanks.csv", "refuel,at,km,fuel_l,avg_l100,level_after_l", line);
}
