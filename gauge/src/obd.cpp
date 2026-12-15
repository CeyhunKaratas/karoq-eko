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
// 221AC1: the ECU's own fuel counter (L), only logged, to check the fuel-flow sum against
static const char* SLOW[] = {"0105", "22100C", "ATRV", "221AC1"};
static const int SLOW_N = sizeof(SLOW) / sizeof(SLOW[0]);
static const uint32_t SLOW_MS = 5000;
static const uint32_t ECU_TIMEOUT_MS = 5000;

static bool useCount = true;
static bool udsCount = true;   // the same for the 22 queries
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
  bt.print(cmd + "\r");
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
// Known adapter first (saved one, or the one from secrets.h). If it does not answer,
// scan for anything that looks like an OBD adapter and remember the one that works.
static const char* NAME_HINTS[] = {"obd", "elm", "vlink", "v-link", "icar", "vgate", "obdii"};

static bool looksLikeAdapter(String n) {
  n.toLowerCase();
  for (auto h : NAME_HINTS) if (n.indexOf(h) >= 0) return true;
  return false;
}

// SPP events of a connection attempt, written to the raw log: shows where it stops
static void sppTrace(esp_spp_cb_event_t e, esp_spp_cb_param_t* p) {
  switch (e) {
    case ESP_SPP_DISCOVERY_COMP_EVT:
      event(String("SPP_SDP,status=") + p->disc_comp.status + ",ch=" + p->disc_comp.scn_num +
            (p->disc_comp.scn_num ? "," + String(p->disc_comp.scn[0]) : ""));
      break;
    case ESP_SPP_CL_INIT_EVT: event(String("SPP_CL_INIT,status=") + p->cl_init.status); break;
    case ESP_SPP_OPEN_EVT: event(String("SPP_OPEN,status=") + p->open.status); break;
    case ESP_SPP_CLOSE_EVT: event(String("SPP_CLOSE,status=") + p->close.status); break;
    default: break;
  }
}

static String heapInfo() {
  return String("heap=") + ESP.getFreeHeap() + ",block=" + ESP.getMaxAllocHeap();
}

static volatile int authResult = -1;  // -1 no pairing happened, 0 failed, 1 ok
static bool unpaired = false;           // stale pairing removed once per power-up

static bool tryPins(const String& addr, const String& name) {
  Preferences prefs;
  prefs.begin("gauge", true);
  int first = prefs.getInt("pin", 0) % 3;
  prefs.end();
  for (int k = 0; k < 3; k++) {
    int pi = (first + k) % 3;
    bt.setPin(PINS[pi]);
    authResult = -1;
    uint32_t t0 = millis();
    bool ok = addr.length() ? bt.connect(BTAddress(addr)) : bt.connect(name);
    if (ok) {
      event("BT_CONNECTED," + name + "," + addr + ",pin " + PINS[pi]);
      prefs.begin("gauge", false);
      prefs.putInt("pin", pi);
      prefs.end();
      strncpy(adapterName, name.c_str(), sizeof(adapterName) - 1);
      return true;
    }
    // closed = the adapter answered and refused; otherwise no answer in time
    event(String("BT_TRY,pin ") + PINS[pi] + ",auth=" + authResult + (bt.isClosed() ? ",closed" : ",timeout") +
          "," + (millis() - t0) + "ms," + heapInfo());
    if (authResult < 0 && !bt.isClosed()) break;  // nobody there: other PINs will not help
  }
  return false;
}

static bool tryAdapter(const String& addr, const String& name) {
  if (tryPins(addr, name)) return true;
  bool present = false;
  if (addr.length()) {
    // skip the service lookup: ELM327 clones serve SPP on channel 1
    BTAddress a(addr);
    uint32_t t0 = millis();
    authResult = -1;
    if (bt.connect(*a.getNative(), 1)) {
      event("BT_CONNECTED," + name + "," + addr + ",ch1");
      strncpy(adapterName, name.c_str(), sizeof(adapterName) - 1);
      return true;
    }
    present = millis() - t0 < 4500;  // a refusal comes quickly, an absent adapter takes ~5.1 s
    event(String("BT_TRY,ch1,auth=") + authResult + (bt.isClosed() ? ",closed" : ",timeout") + "," +
          (millis() - t0) + "ms");
  }
  if (present && !unpaired) {
    // the adapter may have forgotten us while we still hold the old link key: pair again
    unpaired = true;
    BTAddress a(addr);
    bool removed = bt.unpairDevice(*a.getNative());
    event(String("BT_UNPAIR,") + addr + "," + (removed ? "ok" : "fail"));
    vTaskDelay(pdMS_TO_TICKS(500));
    if (tryPins(addr, name)) return true;
  }
  event("BT_FAIL," + (addr.length() ? addr : name));
  return false;
}

static bool connectAdapter() {
  Preferences prefs;
  prefs.begin("gauge", true);
  String addr = prefs.getString("addr", DEFAULT_ADDR);
  String name = prefs.getString("name", DEFAULT_NAME);
  prefs.end();
  strncpy(adapterName, name.c_str(), sizeof(adapterName) - 1);
  if ((addr.length() || name.length()) && tryAdapter(addr, name)) return true;
  if (paused) return false;

  BTScanResults* res = bt.discover(10000);
  int n = res ? res->getCount() : 0;
  event("BT_SCAN," + String(n));
  for (int i = 0; i < n && !paused; i++) {
    BTAdvertisedDevice* d = res->getDevice(i);
    String dn = d->haveName() ? String(d->getName().c_str()) : String("");
    String da = String(d->getAddress().toString().c_str());
    event("BT_SEEN," + dn + "," + da);
    if (!looksLikeAdapter(dn) || da.equalsIgnoreCase(addr)) continue;
    if (tryAdapter(da, dn)) {
      prefs.begin("gauge", false);
      prefs.putString("addr", da);
      prefs.putString("name", dn);
      prefs.remove("init");
      prefs.remove("uds");
      prefs.end();
      return true;
    }
  }
  return false;
}

// Start-up variants: ELM327 clones do not all accept the same commands.
//  0: CAN 11/500 with an answer filter   1: the same without the filter, longest wait
//  2: the adapter finds the protocol itself
static const int INIT_MODES = 3;
static int initMode = 0;
static bool initModeKnown = false;  // this adapter has worked with initMode
static uint8_t initLogged = 0;      // answers are logged once per mode and connection
static bool udsGaveUp = false;      // no way to ask the 22 queries found on this connection

static void loadInitMode() {
  Preferences prefs;
  prefs.begin("gauge", true);
  int m = prefs.getInt("init", -1);
  prefs.end();
  initModeKnown = m >= 0 && m < INIT_MODES;
  initMode = initModeKnown ? m : 0;
  initLogged = 0;
  udsGaveUp = false;
}

static String initCmd(const char* cmd, uint32_t timeoutMs, bool log) {
  String r = elm(cmd, timeoutMs);
  if (log) event(String("INIT,") + initMode + "," + cmd + "=" + r);
  return r;
}

// Some clones answer the standard queries but none of the 22 ones (fuel flow, tank level). Try other ways
// to address the engine; every answer is logged. Once per connection when nothing helps.
static const char* HEADERS[] = {"", "ATSH 7E0", "ATSH 00 07 E0", "ATSH0007E0"};
static const int HEADER_N = sizeof(HEADERS) / sizeof(HEADERS[0]);

static String udsCmd(const char* cmd) {
  String r = elm(cmd, 2000);
  event(String("UDS,") + cmd + "=" + r);
  return r;
}

static bool findUds() {
  Preferences prefs;
  prefs.begin("gauge", true);
  int first = prefs.getInt("uds", 0);
  prefs.end();
  if (first < 0 || first >= HEADER_N) first = 0;
  for (int k = 0; k < HEADER_N; k++) {
    int i = (first + k) % HEADER_N;
    if (HEADERS[i][0]) udsCmd(HEADERS[i]);
    if (!positive("22111A", udsCmd("22111A")) || !positive("010C", udsCmd("010C"))) continue;
    udsCount = useCount && positive("22111A", udsCmd("22111A1"));
    if (i != first) {
      prefs.begin("gauge", false);
      prefs.putInt("uds", i);
      prefs.end();
    }
    event(String("UDS_OK,") + i + ",count=" + udsCount);
    return true;
  }
  // which control units answer: shows whether the header was applied at all
  for (auto c : {"ATDPN", "ATH1", "0100", "22111A", "ATH0", "ATSH7E0"}) udsCmd(c);
  udsGaveUp = true;
  event("UDS_FAIL");
  return false;
}

static bool initElm() {
  bool log = !(initLogged & (1 << initMode));
  initLogged |= 1 << initMode;
  initCmd("ATZ", 2500, log);
  vTaskDelay(pdMS_TO_TICKS(300));
  if (log) initCmd("ATI", 1000, log);
  for (auto c : {"ATE0", "ATL0", "ATS0", "ATH0"}) initCmd(c, 1000, log);
  if (initMode == 2) {
    initCmd("ATSP0", 1000, log);
  } else {
    initCmd("ATSP6", 1000, log);
    initCmd("ATSH7E0", 1000, log);
    if (initMode == 0) initCmd("ATCRA7E8", 1000, log);
  }
  initCmd(initMode == 1 ? "ATSTFF" : "ATAT1", 1000, log);
  String r = initCmd("0100", initMode == 2 ? 10000 : 3000, log);
  if (r.indexOf("4100") < 0) {
    if (!initModeKnown) initMode = (initMode + 1) % INIT_MODES;
    return false;
  }
  if (initMode == 2) initCmd("ATSH7E0", 1000, log);  // protocol found: now talk to the engine only
  if (!initModeKnown) {
    initModeKnown = true;
    Preferences prefs;
    prefs.begin("gauge", false);
    prefs.putInt("init", initMode);
    prefs.end();
  }
  useCount = elm("010D1").indexOf("410D") >= 0;
  // 22 service: if it asks for a session (7F 22 7F / 7F 22 11), open the extended one
  String f = elm(String("22111A") + (useCount ? "1" : ""));
  udsCount = useCount;
  extSession = false;
  if (f.indexOf("NODATA") >= 0 && !udsGaveUp) findUds();
  if (f.indexOf("7F227F") >= 0 || f.indexOf("7F2211") >= 0) {
    extSession = elm("1003", 1500).indexOf("5003") >= 0;
    lastTesterPresent = millis();
  }
  event(String("ECU_OK,count=") + useCount + ",ext=" + extSession + ",init=" + initMode);
  return true;
}

// Until the ECU answers. The adapter measures the battery without it.
static void waitEcu() {
  while (bt.connected() && !paused && !initElm()) {
    push("ATRV", elm("ATRV"));
    vTaskDelay(pdMS_TO_TICKS(2000));
  }
}

// task
static void query(const char* cmd) {
  String req = cmd;
  if (req.startsWith("22") ? udsCount : useCount && req.startsWith("01")) req += "1";
  push(cmd, elm(req));
}

static void task(void*) {
  bt.begin("KaroqGauge", true);  // master
  bt.onAuthComplete([](boolean ok) { authResult = ok ? 1 : 0; });
  bt.register_callback(sppTrace);
  event("BT_BEGIN," + heapInfo());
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
    loadInitMode();
    waitEcu();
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
        if (c[0] == '2' ? udsCount : useCount) req += "1";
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
      if (millis() - lastSlow > SLOW_MS / SLOW_N) {  // one slow query per pass, each every ~SLOW_MS
        lastSlow = millis();
        query(SLOW[slowIdx]);
        slowIdx = (slowIdx + 1) % SLOW_N;
      }
      if (extSession && millis() - lastTesterPresent > 2000) {
        elm("3E00", 500);
        lastTesterPresent = millis();
      }
      if (millis() - lastOk > ECU_TIMEOUT_MS) {  // ignition off: ECU stopped answering
        event("ECU_LOST");
        state = LinkState::WaitingEcu;
        waitEcu();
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

void obdSetAdapter(const String& addr, const String& name) {
  Preferences prefs;
  prefs.begin("gauge", false);
  if (addr.length()) {
    prefs.putString("addr", addr);
    prefs.putString("name", name);
  } else {
    prefs.remove("addr");
    prefs.remove("name");
  }
  prefs.remove("init");
  prefs.remove("uds");
  prefs.end();
  event("ADAPTER_SET," + (addr.length() ? addr : String("default")));
}

void obdBegin() {
  queue = xQueueCreate(24, sizeof(ObdAnswer));
  xTaskCreatePinnedToCore(task, "obd", 8192, nullptr, 1, nullptr, 0);
}
