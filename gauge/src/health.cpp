#include "health.h"

#include <Arduino.h>
#include <Preferences.h>

#include "dtc_parse.h"
#include "store.h"

// fault codes
struct Kind { const char* svc; const char* name; const char* key; String codes; bool read; };
static Kind kinds[3] = {{"03", "stored", "dtc_s", "", false},
                        {"07", "pending", "dtc_p", "", false},
                        {"0A", "permanent", "dtc_a", "", false}};
static uint8_t unseen = 0;
static String nowText = "not read";

static bool hasCode(const String& list, const char* code) {
  return (" " + list + " ").indexOf(String(" ") + code + " ") >= 0;
}

static void faultLine(const char* kind, const char* code, const char* ev) {
  char at[24], line[80];
  clockIso(at, sizeof(at));
  snprintf(line, sizeof(line), "%s,%s,%s,%s", at, kind, code, ev);
  storeAppendCsv("/faults.csv", "at,kind,code,event", line);
}

static void updateNowText() {
  nowText = "";
  for (auto& k : kinds) {
    if (nowText.length()) nowText += " | ";
    nowText += String(k.name) + ": " + (!k.read ? "not read" : k.codes.length() ? k.codes : "-");
  }
}

static void feedDtc(Kind& k, const char* raw) {
  char codes[16][6];
  int n = dtcDecode(k.svc, raw, codes, 16);
  if (n < 0) return;  // no valid answer: keep what we knew
  String list;
  for (int i = 0; i < n; i++) {
    if (hasCode(list, codes[i])) continue;
    if (list.length()) list += ' ';
    list += codes[i];
  }
  Preferences prefs;
  prefs.begin("gauge", false);
  String before = prefs.getString(k.key, "");
  // new codes
  int start = 0;
  while (start < (int)list.length()) {
    int sp = list.indexOf(' ', start);
    if (sp < 0) sp = list.length();
    String c = list.substring(start, sp);
    if (!hasCode(before, c.c_str())) {
      faultLine(k.name, c.c_str(), "new");
      if (k.svc[1] != '7') unseen++;  // pending codes are not announced (they may vanish again)
    }
    start = sp + 1;
  }
  // codes that went away
  start = 0;
  while (start < (int)before.length()) {
    int sp = before.indexOf(' ', start);
    if (sp < 0) sp = before.length();
    String c = before.substring(start, sp);
    if (c.length() && !hasCode(list, c.c_str())) faultLine(k.name, c.c_str(), "gone");
    start = sp + 1;
  }
  prefs.putString(k.key, list);
  prefs.putUChar("dtc_unseen", unseen);
  prefs.end();
  k.codes = list;
  k.read = true;
  updateNowText();
}

uint8_t healthNewFaults() { return unseen; }

void healthNewFaultsShown() {
  if (!unseen) return;
  unseen = 0;
  Preferences prefs;
  prefs.begin("gauge", false);
  prefs.putUChar("dtc_unseen", 0);
  prefs.end();
}

const char* healthFaultsNow() { return nowText.c_str(); }

// battery
// rest: last voltage before the engine starts; crank: lowest value from 3 s before to 2 s after
// the start; charge: average 60-120 s after the start.
static float restV = 0, crankMin = 0, chargeSum = 0;
static int chargeN = 0;
static uint32_t startMs = 0;
static bool written = false;
static int rpmNow = -1;
struct VS { uint32_t ms; float v; };
static VS ring[24];
static int ringHead = 0, ringCount = 0;

static void batteryWrite() {
  if (written || restV <= 0) return;
  char at[24], line[100];
  clockIso(at, sizeof(at));
  char crank[12] = "", charge[12] = "";
  if (crankMin > 0) snprintf(crank, sizeof(crank), "%.2f", crankMin);
  if (chargeN) snprintf(charge, sizeof(charge), "%.2f", chargeSum / chargeN);
  snprintf(line, sizeof(line), "%s,%.2f,%s,%s", at, restV, crank, charge);
  storeAppendCsv("/battery.csv", "at,rest_v,crank_min_v,charge_v", line);
  written = true;
}

static void feedVolts(uint32_t ms, float v) {
  if (v < 5 || v > 20) return;
  if (!startMs) {
    if (rpmNow < 400) restV = v;  // engine not running yet
    ring[ringHead] = {ms, v};
    ringHead = (ringHead + 1) % 24;
    if (ringCount < 24) ringCount++;
    return;
  }
  if (ms - startMs <= 2000 && (crankMin == 0 || v < crankMin)) crankMin = v;
  if (ms - startMs >= 60000 && ms - startMs <= 120000) { chargeSum += v; chargeN++; }
  if (ms - startMs > 120000 && chargeN) batteryWrite();
}

static void feedRpm(uint32_t ms, int rpm) {
  rpmNow = rpm;
  if (startMs || rpm < 400) return;
  startMs = ms;
  // the voltage dip happened just before the engine reached 400 rpm
  for (int i = 0; i < ringCount; i++)
    if (startMs - ring[i].ms <= 3000 && (crankMin == 0 || ring[i].v < crankMin)) crankMin = ring[i].v;
  // rest voltage: before the dip, take the highest of the older samples
  float rest = 0;
  for (int i = 0; i < ringCount; i++)
    if (startMs - ring[i].ms > 3000 && ring[i].v > rest) rest = ring[i].v;
  if (rest > 0) restV = rest;
}

void healthIgnitionOff(uint32_t) {
  batteryWrite();
  // next ignition cycle (USB power may stay on): measure again
  restV = crankMin = chargeSum = 0;
  chargeN = 0;
  startMs = 0;
  written = false;
  ringCount = ringHead = 0;
}

// feed
void healthBegin() {
  Preferences prefs;
  prefs.begin("gauge", true);
  unseen = prefs.getUChar("dtc_unseen", 0);
  for (auto& k : kinds) {  // last known lists (the page in WiFi mode shows them)
    k.read = prefs.isKey(k.key);
    k.codes = prefs.getString(k.key, "");
  }
  prefs.end();
  updateNowText();
}

void healthFeed(uint32_t ms, const char* cmd, const char* raw) {
  for (auto& k : kinds)
    if (!strcmp(cmd, k.svc)) { feedDtc(k, raw); return; }
  if (!strcmp(cmd, "ATRV")) {
    float v = atof(raw);  // "12.4V"
    feedVolts(ms, v);
  } else if (!strcmp(cmd, "010C")) {
    const char* p = strstr(raw, "410C");
    if (p && strlen(p) >= 8) {
      char h[5] = {p[4], p[5], p[6], p[7], 0};
      feedRpm(ms, (int)strtol(h, nullptr, 16) / 4);
    }
  }
}
