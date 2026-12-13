// Karoq eco gauge
//
// Core 0: obd task (Bluetooth + ELM327 queries) -> queue
// Core 1: this loop: queue -> trip engine, faults/battery, raw log (SD); screen, touch, state saving
//
// Power modes (the USB socket keeps power for a while after the ignition goes off):
//   normal   Bluetooth to the adapter, gauge on screen
//   WiFi     ignition off (or long press while standing): restart without Bluetooth, access point
//            "Karoq-Eko" for 3 min, longer while a phone is connected. Tap closes it.
//            Bluetooth and WiFi do not fit in memory together, hence the restart.
//   sleep    after the WiFi window that followed ignition off, or after 5 min without the car.
//            Wakes on touch (normal mode) or on a timer to look for the car with the screen dark
//            (probe); if the engine ECU answers, the gauge comes on.
//
// Desk testing: logger CSV lines on USB serial are replayed (tools/replay_to_board.py).
//   #BOOT   simulate a power-up       #RESET  forget the stored trip state
//   #SLEEP  go to sleep now           #WIFI   open WiFi now

#include <Arduino.h>
#include <driver/gpio.h>
#include <esp_bt.h>
#include <esp_sleep.h>

#include "health.h"
#include "obd.h"
#include "obd_parse.h"
#include "store.h"
#include "touch.h"
#include "trip.h"
#include "ui.h"
#include "web.h"

#define FW_VERSION "1.0"

static const int PIN_LED_R = 4, PIN_LED_G = 16, PIN_LED_B = 17;  // active LOW
static const int PIN_BL = 21;
static const gpio_num_t PIN_TOUCH_IRQ = GPIO_NUM_36;              // XPT2046 PENIRQ, low while touched
static const uint32_t BOOT_MIN_MS = 3000;   // summary is shown at least this long
static const uint32_t BOOT_MAX_MS = 10000;  // ...and until the coolant decided the trip, at most this long
static const uint32_t SAVE_MS = 5000;
static const uint32_t WIFI_MS = 3 * 60 * 1000;    // WiFi window after the ignition goes off
static const uint32_t NO_CAR_MS = 5 * 60 * 1000;  // normal mode without the engine ECU: sleep
static const uint32_t PROBE_MS = 40000;           // timer wake: look for the car this long

// state kept across restarts / sleep
enum Mode : uint32_t { M_NORMAL = 0, M_WIFI_IGN = 1, M_WIFI_MANUAL = 2, M_PROBE = 3 };
struct Rtc { uint32_t magic; uint32_t mode; uint32_t sleeps; };
static const uint32_t RTC_MAGIC = 0x4B524F51;
RTC_NOINIT_ATTR static Rtc rtc;

static TripEngine engine;
static Mode mode = M_NORMAL;
static bool gaugeOn = false;      // screen + raw log + trip engine running (not probing)
static uint32_t bootAt = 0;
static uint32_t wifiUntil = 0;
static uint32_t lastCarMs = 0;    // last time the ECU was answering
static bool wasRunning = false;
static int lastSpeed = 0;
static uint32_t seenTripNo = 0, seenRefuels = 0;
static uint8_t bootFaults = 0;    // new fault codes on this boot summary
static String rx;

// Replay mode follows the clock of the replayed log instead of millis().
static bool replay = false;
static double replayT = 0;
static uint32_t replayAt = 0;

static double now() { return replay ? replayT + (millis() - replayAt) / 1000.0 : millis() / 1000.0; }

static void led(bool r, bool g, bool b) {
  digitalWrite(PIN_LED_R, r ? LOW : HIGH);
  digitalWrite(PIN_LED_G, g ? LOW : HIGH);
  digitalWrite(PIN_LED_B, b ? LOW : HIGH);
}

static void saveState() {
  if (!storeSave(engine.state())) Serial.println("#SAVE_FAIL");
}

static void powerUp(const char* why) {
  TripState st;
  bool loaded = storeLoad(st);
  engine.begin(st, now());
  bootAt = millis();
  seenTripNo = engine.state().tripNo;
  seenRefuels = engine.state().refuels;
  bootFaults = healthNewFaults();
  Serial.printf("#POWERUP,%s,state=%s,trip=%u,km=%.2f\n", why, loaded ? "loaded" : "new",
                (unsigned)engine.state().tripNo, engine.state().trip.km);
}

// mode changes
static void restartInto(Mode m, const char* why) {
  Serial.printf("#RESTART,%u,%s\n", (unsigned)m, why);
  rawLogEvent(millis(), why);
  if (gaugeOn) saveState();
  rawLogClose();
  rtc = {RTC_MAGIC, m, 0};
  delay(50);
  ESP.restart();
}

static void goSleep(const char* why) {
  uint32_t sleeps = rtc.magic == RTC_MAGIC && mode == M_PROBE ? rtc.sleeps + 1 : 0;
  // look for the car every 30 s for 10 min, every 2 min for 2 h, then every 10 min
  uint32_t sec = sleeps < 20 ? 30 : sleeps < 80 ? 120 : 600;
  Serial.printf("#SLEEP,%s,next look in %u s\n", why, (unsigned)sec);
  rawLogEvent(millis(), "SLEEP");
  if (gaugeOn) saveState();
  rawLogClose();
  Serial.flush();
  rtc = {RTC_MAGIC, M_PROBE, sleeps};

  uiSleep();
  digitalWrite(PIN_BL, LOW);
  led(false, false, false);
  const gpio_num_t hold[] = {(gpio_num_t)PIN_BL, (gpio_num_t)PIN_LED_R, (gpio_num_t)PIN_LED_G,
                             (gpio_num_t)PIN_LED_B};
  for (auto p : hold) gpio_hold_en(p);  // keep backlight and LEDs off while asleep
  gpio_deep_sleep_hold_en();
  esp_sleep_enable_timer_wakeup((uint64_t)sec * 1000000ULL);
  esp_sleep_enable_ext0_wakeup(PIN_TOUCH_IRQ, 0);
  esp_deep_sleep_start();
}

static void wifiOpen(bool ignition) { restartInto(ignition ? M_WIFI_IGN : M_WIFI_MANUAL, "WIFI_ON"); }

// The car answered while probing (or the screen was touched): switch the gauge on.
static void gaugeStart(const char* why) {
  if (gaugeOn) return;
  gaugeOn = true;
  uiBacklight(255);
  powerUp(why);
  if (rawLogOpen()) Serial.printf("#RAWLOG,%s\n", rawLogName());
  rawLogEvent(millis(), "FW," FW_VERSION);
  rtc.sleeps = 0;
}

// inputs
static void handleSerialLine(String& line) {
  line.trim();
  if (!line.length()) return;
  if (line == "#BOOT") { saveState(); replay = true; powerUp("replay"); return; }
  if (line == "#RESET") { storeSave(TripState()); powerUp("reset"); return; }
  if (line == "#SLEEP") { goSleep("serial"); return; }
  if (line == "#WIFI") { if (!webActive()) wifiOpen(false); return; }
  if (line[0] == '#') return;
  int c1 = line.indexOf(','), c2 = line.indexOf(',', c1 + 1), c3 = line.indexOf(',', c2 + 1);
  if (c1 < 0 || c2 < 0 || c3 < 0) return;
  int c4 = line.indexOf(',', c3 + 1);
  replayT = line.substring(0, c1).toDouble() / 1000.0;
  replayAt = millis();
  replay = true;
  String cmd = line.substring(c1 + 1, c2);
  String raw = line.substring(c3 + 1, c4 < 0 ? line.length() : c4);
  obdFeed(engine, replayT, cmd.c_str(), raw.c_str());
}

static void ignitionOff(uint32_t ms) {
  healthIgnitionOff(ms);
  saveState();
  rawLogFlush(true);
  // only when standing: an adapter hiccup while driving must not open WiFi
  if (wasRunning && lastSpeed == 0) wifiOpen(true);
}

static void handleObd() {
  ObdAnswer a;
  int n = 0;
  while (n++ < 32 && obdNext(&a)) {
    if (a.cmd[0] == '#') {
      if (!gaugeOn && !strncmp(a.raw, "ECU_OK", 6)) gaugeStart("wake");  // probing found the car
      rawLogEvent(a.ms, a.raw);
      Serial.printf("#%u,%s\n", (unsigned)a.ms, a.raw);
      if (gaugeOn && (!strncmp(a.raw, "ECU_LOST", 8) || !strncmp(a.raw, "BT_LOST", 7))) ignitionOff(a.ms);
      continue;
    }
    if (!gaugeOn) continue;
    rawLogLine(a.ms, a.cmd, a.raw);
    healthFeed(a.ms, a.cmd, a.raw);
    if (!replay) obdFeed(engine, a.ms / 1000.0, a.cmd, a.raw);
  }
}

// A trip ended or the tank was refilled: one line in the history files.
static void history() {
  const TripState& st = engine.state();
  if (st.tripNo != seenTripNo) {
    if (st.lastTrip.km > 0.1) historyTrip(st.tripNo - 1, st.lastTrip);
    seenTripNo = st.tripNo;
  }
  if (st.refuels != seenRefuels) {
    historyTank(st.refuels, st.lastTank, st.tankLevel);
    seenRefuels = st.refuels;
  }
}

static bool bootScreen(const View& live) {
  uint32_t up = millis() - bootAt;
  if (up < BOOT_MIN_MS) return true;
  if (up >= BOOT_MAX_MS || engine.tripDecided()) return false;
  return live.speed == 0;  // the car is moving: go straight to the drive screen
}

// setup
void setup() {
  // undo the pin holds of the sleep
  const gpio_num_t hold[] = {(gpio_num_t)PIN_BL, (gpio_num_t)PIN_LED_R, (gpio_num_t)PIN_LED_G,
                             (gpio_num_t)PIN_LED_B};
  for (auto p : hold) gpio_hold_dis(p);
  gpio_deep_sleep_hold_dis();
  pinMode(PIN_LED_R, OUTPUT); pinMode(PIN_LED_G, OUTPUT); pinMode(PIN_LED_B, OUTPUT);
  led(false, false, false);
  Serial.setRxBufferSize(4096);
  Serial.begin(115200);

  esp_sleep_wakeup_cause_t wake = esp_sleep_get_wakeup_cause();
  bool rtcOk = rtc.magic == RTC_MAGIC && esp_reset_reason() != ESP_RST_POWERON;
  mode = rtcOk ? (Mode)rtc.mode : M_NORMAL;
  if (wake == ESP_SLEEP_WAKEUP_EXT0) mode = M_NORMAL;  // touched: show the gauge
  uint32_t sleeps = rtcOk ? rtc.sleeps : 0;
  rtc = {RTC_MAGIC, M_NORMAL, sleeps};  // a crash in any mode comes back in normal mode
  Serial.printf("#FW,%s,mode=%u,wake=%d,sleeps=%u\n", FW_VERSION, (unsigned)mode, (int)wake, (unsigned)sleeps);

  uiBegin(mode != M_PROBE);
  touchBegin();
  if (!storeBegin()) Serial.println("#SD_FAIL");
  healthBegin();

  if (mode == M_WIFI_IGN || mode == M_WIFI_MANUAL) {
    powerUp("wifi");
    esp_bt_controller_mem_release(ESP_BT_MODE_BTDM);  // Bluetooth is not used until the next restart
    webStart(&engine.state(), FW_VERSION);
    wifiUntil = millis() + WIFI_MS;
    Serial.printf("#WIFI_READY,heap=%u\n", (unsigned)ESP.getFreeHeap());
    return;
  }
  if (mode == M_NORMAL) gaugeStart("power");
  lastCarMs = millis();
  obdBegin();
}

// loop
static void loopWifi(TouchEvent te) {
  static uint32_t lastUi = 0;
  if (te == TouchEvent::Tap) restartInto(M_NORMAL, "WIFI_OFF tap");
  bool held = webClients() > 0 || webBusy();
  if (held) wifiUntil = millis() + WIFI_MS;  // phone on it: keep open
  if ((int32_t)(millis() - wifiUntil) > 0) {
    if (mode == M_WIFI_IGN) goSleep("wifi window over");
    restartInto(M_NORMAL, "WIFI_OFF timeout");
  }
  if (millis() - lastUi > 500) {
    lastUi = millis();
    int left = held ? -1 : max(0, (int)((int32_t)(wifiUntil - millis()) / 1000));
    uiWifi(WIFI_SSID, WIFI_PASS, webClients(), left);
    led(false, false, true);
  }
}

static void loopProbe() {
  if (obdState() == LinkState::Running) {
    Serial.println("#PROBE_FOUND_CAR");
    gaugeStart("wake");
  } else if (millis() > PROBE_MS) {
    goSleep("probe: no car");
  }
}

static void loopGauge(TouchEvent te) {
  static uint32_t lastUi = 0, lastSave = 0;
  history();
  LinkState ls = obdState();
  if (ls == LinkState::Running) { wasRunning = true; lastCarMs = millis(); }
  if (replay) lastCarMs = millis();

  if (te == TouchEvent::LongPress && lastSpeed == 0) wifiOpen(false);
  if (millis() - lastCarMs > NO_CAR_MS) goSleep("no car");

  if (millis() - lastUi > 200) {
    lastUi = millis();
    double t = now();
    View v = engine.view(t, false);
    if (ls == LinkState::Running || replay) lastSpeed = v.speed;
    if (bootScreen(v)) {
      v = engine.view(t, true);
      bootFaults = max(bootFaults, healthNewFaults());
      v.newFaults = bootFaults;
    } else if (bootFaults) {
      healthNewFaultsShown();  // they were on the summary
      bootFaults = 0;
    }
    v.link = ls == LinkState::WaitingEcu ? 1 : 0;
    uiDraw(v);
    // LED: red = no adapter, blue = adapter but no engine, green = live data
    if (replay) led(false, false, false);
    else led(ls == LinkState::SearchingAdapter, ls == LinkState::Running, ls == LinkState::WaitingEcu);
  }
  if (millis() - lastSave > SAVE_MS) {
    lastSave = millis();
    saveState();
  }
}

void loop() {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\n') { handleSerialLine(rx); rx = ""; }
    else if (rx.length() < 200) rx += c;
  }
  TouchEvent te = touchPoll();

  if (webActive()) {
    webLoop();
    loopWifi(te);
    return;
  }
  handleObd();
  rawLogFlush();
  if (!gaugeOn) {
    if (te != TouchEvent::None) gaugeStart("touch");
    else loopProbe();
    return;
  }
  loopGauge(te);
}
