// Bluetooth/ELM327 code is taken from logger/.
#include "obd.h"

#include <Arduino.h>
#include <BluetoothSerial.h>
#include <Preferences.h>

#include "config_secrets.h"

static BluetoothSerial bt;
static QueueHandle_t queue;
static volatile LinkState state = LinkState::SearchingAdapter;
static volatile bool paused = false;  // WiFi is on: leave the radio to it

// Adapter address/name come from secrets.h (see secrets.example.h)
static const char* DEFAULT_ADDR = SECRET_ADAPTER_ADDR;
static const char* DEFAULT_NAME = SECRET_ADAPTER_NAME;
static const char* PINS[] = {"1234", "0000", "6789"};
static char adapterName[32] = "";

// Fast loop: everything the eco screen needs. Slow: every SLOW_MS.
static const char* FAST[] = {"22111A", "010D", "010C"};
static const char* SLOW[] = {"0105", "22100C", "ATRV"};
static const uint32_t SLOW_MS = 5000;
static const uint32_t ECU_TIMEOUT_MS = 5000;

static bool useCount = true;
static bool extSession = false;
static uint32_t lastTesterPresent = 0;
static bool dtcDone = false;   // engine fault codes read once per power-up
static int rpm = -1;

// queue
static void push(const char* cmd, const String& raw) {
  ObdAnswer a;
  a.ms = millis();
  strncpy(a.cmd, cmd, sizeof(a.cmd) - 1);
  a.cmd[sizeof(a.cmd) - 1] = 0;
  strncpy(a.raw, raw.c_str(), sizeof(a.raw) - 1);
  a.raw[sizeof(a.raw) - 1] = 0;
  xQueueSend(queue, &a, 0);  // drop if the main loop is behind
}

static void event(const String& msg) { push("#", msg); }

bool obdNext(ObdAnswer* out) { return queue && xQueueReceive(queue, out, 0) == pdTRUE; }
LinkState obdState() { return state; }
const char* obdAdapterName() { return adapterName; }

// ELM
static String elm(const String& cmd, uint32_t timeoutMs = 1000) {
  while (bt.available()) bt.read();
  bt.print(cmd);
  bt.print('\r');
  String buf;
  uint32_t t0 = millis();
  bool done = false;
  while (millis() - t0 < timeoutMs) {
    while (bt.available()) {
      char c = (char)bt.read();
      if (c == '>') { done = true; break; }
      buf += c;
    }
    if (done) break;
    vTaskDelay(1);
  }
  if (!done) return "TIMEOUT";
  String out;
  int start = 0;
  while (start <= (int)buf.length()) {
    int end = buf.indexOf('\r', start);
    if (end < 0) end = buf.length();
    String line = buf.substring(start, end);
    line.replace(" ", "");
    line.replace("\n", "");
    line.trim();
    line.toUpperCase();
    if (line.length() && !line.startsWith("SEARCHING")) {
      if (out.length()) out += '|';
      out += line;
    }
    start = end + 1;
  }
  return out;
}

static bool isError(const String& r) {
  return r == "TIMEOUT" || r.indexOf("NODATA") >= 0 || r.indexOf("ERROR") >= 0 || r.indexOf("UNABLE") >= 0 ||
         r.indexOf("STOPPED") >= 0 || r == "?" || r.indexOf("BUSINIT") >= 0 || r.length() == 0;
}

// positive answer for cmd present? (01xx -> 41xx, 22xxxx -> 62xxxx)
static bool positive(const char* cmd, const String& r) {
  if (cmd[0] == 'A') return !isError(r);
  char p[12];
  snprintf(p, sizeof(p), "%c%c%s", cmd[0] == '0' ? '4' : '6', cmd[1], cmd + 2);
  return r.indexOf(p) >= 0;
}

// connect
static bool connectAdapter() {
  Preferences prefs;
  prefs.begin("gauge", true);
  String addr = prefs.getString("addr", DEFAULT_ADDR);
  String name = prefs.getString("name", DEFAULT_NAME);
  int first = prefs.getInt("pin", 0) % 3;
  prefs.end();
  strncpy(adapterName, name.c_str(), sizeof(adapterName) - 1);

  for (int k = 0; k < 3; k++) {
    int pi = (first + k) % 3;
    bt.setPin(PINS[pi]);
    bool ok = addr.length() ? bt.connect(BTAddress(addr)) : bt.connect(name);
    if (ok) {
      event("BT_CONNECTED," + name + "," + addr + ",pin " + PINS[pi]);
      if (pi != first) {
        prefs.begin("gauge", false);
        prefs.putInt("pin", pi);
        prefs.end();
      }
      return true;
    }
  }
  event("BT_FAIL," + (addr.length() ? addr : name));
  return false;
}

static bool initElm() {
  elm("ATZ", 2500);
  vTaskDelay(pdMS_TO_TICKS(300));
  const char* init[] = {"ATE0", "ATL0", "ATS0", "ATH0", "ATSP6", "ATSH7E0", "ATCRA7E8", "ATAT1"};
  for (auto c : init) elm(c);
  String r = elm("0100", 3000);
  if (isError(r)) return false;
  useCount = elm("010D1").indexOf("410D") >= 0;
  // 22 service: if it asks for a session (7F 22 7F / 7F 22 11), open the extended one
  String f = elm(String("22111A") + (useCount ? "1" : ""));
  extSession = false;
  if (f.indexOf("7F227F") >= 0 || f.indexOf("7F2211") >= 0) {
    extSession = elm("1003", 1500).indexOf("5003") >= 0;
    lastTesterPresent = millis();
  }
  event(String("ECU_OK,count=") + useCount + ",ext=" + extSession);
  return true;
}

// task
static void query(const char* cmd) {
  String req = cmd;
  if (useCount && (req.startsWith("01") || req.startsWith("22"))) req += "1";
  push(cmd, elm(req));
}

static void task(void*) {
  bt.begin("KaroqGauge", true);  // master
  for (;;) {
    state = LinkState::SearchingAdapter;
    if (paused) {
      if (bt.connected()) { bt.disconnect(); event("BT_PAUSED"); }
      vTaskDelay(pdMS_TO_TICKS(300));
      continue;
    }
    if (!bt.connected() && !connectAdapter()) {
      vTaskDelay(pdMS_TO_TICKS(3000));
      continue;
    }
    state = LinkState::WaitingEcu;
    while (bt.connected() && !paused && !initElm()) vTaskDelay(pdMS_TO_TICKS(2000));
    if (!bt.connected() || paused) continue;

    if (!dtcDone) {
      // stored, pending, permanent codes; DTC behind the freeze frame. Read only, never cleared.
      const char* dtc[] = {"03", "07", "0A", "020200"};
      for (auto c : dtc) push(c, elm(c, 2500));
      dtcDone = true;
    }
    state = LinkState::Running;
    uint32_t lastOk = millis(), lastSlow = 0;
    int slowIdx = 0;
    while (bt.connected() && !paused) {
      for (auto c : FAST) {
        String req = c;
        if (useCount) req += "1";
        String r = elm(req);
        push(c, r);
        if (positive(c, r)) {
          lastOk = millis();
          int i = r.indexOf("410C");
          if (c[3] == 'C' && i >= 0 && r.length() >= (unsigned)i + 8)
            rpm = (int)strtol(r.substring(i + 4, i + 8).c_str(), nullptr, 16) / 4;
        }
      }
      if (rpm >= 0 && rpm < 400) push("ATRV", elm("ATRV"));  // engine off / cranking: battery every pass
      if (millis() - lastSlow > SLOW_MS / 3) {  // one slow query per pass, each every ~SLOW_MS
        lastSlow = millis();
        query(SLOW[slowIdx]);
        slowIdx = (slowIdx + 1) % 3;
      }
      if (extSession && millis() - lastTesterPresent > 2000) {
        elm("3E00", 500);
        lastTesterPresent = millis();
      }
      if (millis() - lastOk > ECU_TIMEOUT_MS) {  // ignition off: ECU stopped answering
        event("ECU_LOST");
        state = LinkState::WaitingEcu;
        while (bt.connected() && !paused && !initElm()) vTaskDelay(pdMS_TO_TICKS(2000));
        if (!bt.connected() || paused) break;
        event("ECU_BACK");
        state = LinkState::Running;
        lastOk = millis();
      }
    }
    if (!paused) event("BT_LOST");
  }
}

void obdPause(bool p) { paused = p; }

void obdBegin() {
  queue = xQueueCreate(48, sizeof(ObdAnswer));
  xTaskCreatePinnedToCore(task, "obd", 8192, nullptr, 1, nullptr, 0);
}
