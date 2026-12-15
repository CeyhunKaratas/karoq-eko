#include "health.h"

#include <Arduino.h>
#include <Preferences.h>

#include "battery.h"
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
static BatteryWatch battery;

static void batteryLine(const char* kind, float v) {
  char at[24], line[80];
  clockIso(at, sizeof(at));
  snprintf(line, sizeof(line), "%s,%s,%s,%.2f", at, rawLogName(), kind, v);
  storeAppendCsv("/battery.csv", "at,log,kind,volts", line);
}

static void batteryStore() {
  BatteryValue b;
  while (battery.next(&b)) batteryLine(b.kind, b.volts);
}

void healthIgnitionOff(uint32_t ms) {
  battery.ignitionOff(ms);
  batteryStore();
}

bool healthRest(const char* raw) {
  float v = atof(raw);
  if (v < 5 || v > BatteryWatch::ENGINE_OFF_MAX_V) return false;
  batteryLine("rest", v);
  return true;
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
    battery.volts(ms, atof(raw));  // "12.4V"
    batteryStore();
  } else if (!strcmp(cmd, "010C")) {
    const char* p = strstr(raw, "410C");
    if (p && strlen(p) >= 8) {
      char h[5] = {p[4], p[5], p[6], p[7], 0};
      battery.rpm(ms, (int)strtol(h, nullptr, 16) / 4);
      batteryStore();
    } else if (strstr(raw, "7F01")) {
      battery.rpmRefused(ms);
    }
  }
}
