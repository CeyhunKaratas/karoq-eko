// Screen drawing (320x240, landscape).
#include "ui.h"

#include <Arduino.h>
#include <TFT_eSPI.h>

#include "fonts/FontBig.h"
#include "fonts/FontLabel.h"
#include "fonts/FontSpeed.h"
#include "fonts/FontValue.h"

static TFT_eSPI tft;
static TFT_eSprite sBig(&tft);    // large number
static TFT_eSprite sSpeed(&tft);  // speed
static TFT_eSprite sCell(&tft);   // strip values / small values

// colours
static uint16_t rgb(uint32_t c) { return tft.color565((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF); }

struct Pair { uint16_t bar, txt; };
static Pair cGreen, cWhite, cOrange, cBlue, cGray, cOff;
static uint16_t cMuted, cTrack, cText, cBlack;

static Pair toneColor(Tone t) {
  switch (t) {
    case Tone::Green:  return cGreen;
    case Tone::Orange: return cOrange;
    default:           return cWhite;
  }
}

// layout
static const int W = 320;
static const int BIG_X = 8, BIG_Y = 34, BIG_W = 200, BIG_H = 66, BIG_BASE = 62;
static const int SPD_X = 194, SPD_Y = 36, SPD_W = 110, SPD_H = 40, SPD_BASE = 37;
static const int BAR_X = 16, BAR_Y = 140, BAR_W = 288, BAR_H = 6;
static const int STRIP_Y = 184;
static const int CELL_W = 104, CELL_H = 26, CELL_BASE = 21;
static const int CELL_CX[3] = {54, 160, 266};

// text helpers
static const uint8_t* curFont = nullptr;

static void useFont(const uint8_t* f) {
  if (curFont == f) return;
  if (curFont) tft.unloadFont();
  tft.loadFont(f);
  curFont = f;
}

static void text(const uint8_t* font, const String& s, int x, int y, uint8_t datum, uint16_t fg, uint16_t bg = 0) {
  useFont(font);
  tft.setTextDatum(datum);
  tft.setTextColor(fg, bg ? bg : cBlack);
  tft.drawString(s, x, y);
}

static int textWidth(const uint8_t* font, const String& s) {
  useFont(font);
  return tft.textWidth(s);
}

static String f1(float v) { char b[16]; snprintf(b, sizeof(b), "%.1f", v); return String(b); }
static String f2(float v) { char b[16]; snprintf(b, sizeof(b), "%.2f", v); return String(b); }
static String km(float v) { char b[16]; snprintf(b, sizeof(b), v < 10 ? "%.1f km" : "%.0f km", v); return String(b); }
static String mmss(uint32_t s) { char b[16]; snprintf(b, sizeof(b), "%u:%02u", (unsigned)(s / 60), (unsigned)(s % 60)); return String(b); }

// dynamic parts (sprites)
static void drawBig(const String& s, uint16_t color, bool centered = false) {
  sBig.fillSprite(cBlack);
  sBig.setTextColor(color, cBlack);
  sBig.setTextDatum(centered ? C_BASELINE : L_BASELINE);
  // *_BASELINE datums: y is the text baseline
  sBig.drawString(s, centered ? BIG_W / 2 : 4, BIG_BASE);
  sBig.pushSprite(centered ? (W - BIG_W) / 2 : BIG_X, BIG_Y);
}

static void drawSpeed(int speed) {
  sSpeed.fillSprite(cBlack);
  sSpeed.setTextColor(cText, cBlack);
  sSpeed.setTextDatum(R_BASELINE);
  sSpeed.drawString(String(speed), SPD_W - 4, SPD_BASE);
  sSpeed.pushSprite(SPD_X, SPD_Y);
}

static void drawCell(int i, const String& s) {
  sCell.fillSprite(cBlack);
  sCell.setTextColor(cText, cBlack);
  sCell.setTextDatum(C_BASELINE);
  sCell.drawString(s, CELL_W / 2, CELL_BASE);
  sCell.pushSprite(CELL_CX[i] - CELL_W / 2, STRIP_Y + 6);
}

// static parts
static void topBar(uint16_t c) { tft.fillRect(0, 0, W, 8, c); }

static void speedLabel() { text(FontLabel, "speed", 304, 16, TR_DATUM, cMuted); }

static void stripStatic() {
  tft.drawFastHLine(0, STRIP_Y, W, cTrack);
  const char* labels[3] = {"trip", "distance", "tank avg"};
  for (int i = 0; i < 3; i++) text(FontLabel, labels[i], CELL_CX[i], 236, C_BASELINE, cMuted);
}

static void stripValues(const View& v) {
  drawCell(0, f1(v.tripAvg));
  drawCell(1, km(v.tripKm));
  drawCell(2, f1(v.tankAvg));
}

static void trendLine(int8_t trend) {
  tft.fillRect(170, 82, 140, 20, cBlack);
  if (!trend) return;
  uint16_t c = trend < 0 ? cGreen.txt : cOrange.txt;
  text(FontLabel, trend < 0 ? "avg falling" : "avg rising", 290, 98, R_BASELINE, c);
  if (trend < 0) tft.fillTriangle(294, 88, 304, 88, 299, 96, c);
  else           tft.fillTriangle(294, 96, 304, 96, 299, 88, c);
}

static void bar(float instant, float ref, bool refIsTank, uint16_t c) {
  tft.fillRect(BAR_X - 2, BAR_Y - 6, BAR_W + 4, 18, cBlack);
  tft.fillRoundRect(BAR_X, BAR_Y, BAR_W, BAR_H, 3, cTrack);
  float frac = ref > 0 ? instant / (2 * ref) : 0;
  if (frac > 1) frac = 1;
  if (frac < 0) frac = 0;
  int w = (int)(frac * BAR_W);
  if (w > 0) tft.fillRoundRect(BAR_X, BAR_Y, w, BAR_H, 3, c);
  int mx = BAR_X + BAR_W / 2;
  tft.fillRect(mx - 3, BAR_Y - 5, 6, 16, cBlack);      // outline so the marker shows on a white bar
  tft.fillRect(mx - 1, BAR_Y - 5, 2, 16, cText);
  tft.fillRect(0, 152, W, 18, cBlack);
  String label = String("| = ") + (refIsTank ? "tank avg " : "trip avg ") + f1(ref) + (refIsTank ? "  (first 3 km)" : "");
  text(FontLabel, label, W / 2, 168, C_BASELINE, cMuted);
}

// screens
static Screen lastScreen = Screen::NoLink;
static Tone lastTone = Tone::White;
static bool firstDraw = true;
static char debugText[24] = "";
static bool* wifiShown = nullptr;  // set while the WiFi screen is up
static String fwText;

void uiSetVersion(const char* v) { fwText = String("v") + v; }

static void drawDebug(uint16_t barColor) {
  if (!debugText[0]) return;
  if (curFont) { tft.unloadFont(); curFont = nullptr; }
  tft.setTextFont(1);
  tft.setTextDatum(TR_DATUM);
  tft.setTextColor(TFT_BLACK, barColor);
  tft.drawString(debugText, W - 2, 0);
}

static void staticDrive(const View& v) {
  tft.fillScreen(cBlack);
  topBar(toneColor(v.tone).bar);
  text(FontLabel, "now", 16, 16, TL_DATUM, cMuted);
  text(FontLabel, "L/100 km", 18, 102, TL_DATUM, cMuted);
  speedLabel();
  stripStatic();
}

static void staticCoast() {
  tft.fillScreen(cBlack);
  topBar(cBlue.bar);
  text(FontLabel, "now", 16, 16, TL_DATUM, cMuted);
  text(FontLabel, "fuel cut - coasting", 18, 102, TL_DATUM, cBlue.txt);
  speedLabel();
  stripStatic();
}

static void staticIdleSlow(bool idle) {
  tft.fillScreen(cBlack);
  topBar(cGray.bar);
  text(FontLabel, idle ? "idle" : "slow", 16, 16, TL_DATUM, cMuted);
  text(FontLabel, "L/h", 18, 102, TL_DATUM, cMuted);
  speedLabel();
  stripStatic();
}

static void drawBoot(const View& v) {
  tft.fillScreen(cBlack);
  topBar(cTrack);
  bool cont = v.tripDecided && v.tripContinues;
  text(FontLabel, v.tripSoFar ? "this trip so far" : "last trip", W / 2, 30, TC_DATUM, cMuted);
  drawBig(f1(v.lastAvg), cText, true);
  text(FontLabel, "L/100 km  -  " + km(v.lastKm), W / 2, 104, TC_DATUM, cMuted);
  text(FontValue, f1(v.lastFreeKm) + " km free", W / 2, 128, TC_DATUM, cBlue.txt);
  if (v.newFaults)
    text(FontLabel, String(v.newFaults) + (v.newFaults == 1 ? " new fault code" : " new fault codes"), W / 2, 164, TC_DATUM, cOrange.txt);
  const char* line = !v.tripDecided ? "checking engine temperature..."
                   : v.tripContinues ? "engine warm - trip continues" : "engine cold - new trip";
  text(FontLabel, line, W / 2, 196, TC_DATUM, cont ? cText : cMuted);
  text(FontLabel, fwText, W - 6, 236, R_BASELINE, cMuted);
}

static void drawNoLink(const View& v) {
  tft.fillScreen(cBlack);
  topBar(cOff.bar);
  drawBig("--", cOff.txt, true);
  text(FontLabel, v.link ? "adapter connected" : "no connection to car", W / 2, 116, TC_DATUM, cMuted);
  text(FontLabel, v.link ? "waiting for engine (ignition off?)" : "searching for adapter...", W / 2, 140, TC_DATUM,
       cGray.bar);
  stripStatic();
  stripValues(v);
}

void uiDraw(const View& v) {
  bool wasWifi = wifiShown && *wifiShown;
  if (wasWifi) *wifiShown = false;
  bool full = wasWifi || firstDraw || v.screen != lastScreen || (v.screen == Screen::Drive && v.tone != lastTone);
  firstDraw = false;
  lastScreen = v.screen;
  lastTone = v.tone;

  switch (v.screen) {
    case Screen::Boot: {
      static int bootKey = -1;
      int key = v.tripDecided * 2 + v.tripContinues + v.tripSoFar * 4 + v.newFaults * 8;
      if (full || key != bootKey) drawBoot(v);
      bootKey = key;
      break;
    }

    case Screen::NoLink: {
      static int linkKey = -1;
      if (full || v.link != linkKey) drawNoLink(v);
      linkKey = v.link;
      break;
    }

    case Screen::Drive: {
      if (full) staticDrive(v);
      Pair c = toneColor(v.tone);
      drawBig(f1(v.instant), c.txt);
      drawSpeed(v.speed);
      trendLine(v.trend);
      bar(v.instant, v.ref, v.refIsTank, c.bar);
      stripValues(v);
      break;
    }

    case Screen::Coast:
      if (full) staticCoast();
      drawBig("0.0", cBlue.txt);
      drawSpeed(v.speed);
      tft.fillRect(0, 134, W, 40, cBlack);
      text(FontLabel, "free this trip", 16, 164, L_BASELINE, cMuted);
      text(FontValue, km(v.freeKm), 24 + textWidth(FontLabel, "free this trip"), 165, L_BASELINE, cBlue.txt);
      stripValues(v);
      break;

    case Screen::Idle:
    case Screen::Slow: {
      bool idle = v.screen == Screen::Idle;
      if (full) staticIdleSlow(idle);
      drawBig(f1(v.instant), cGray.txt);
      drawSpeed(v.speed);
      tft.fillRect(0, 134, W, 40, cBlack);
      if (idle) {
        char b[48];
        snprintf(b, sizeof(b), "this stop %s   trip %u min / %s L", mmss(v.stopSec).c_str(),
                 (unsigned)(v.tripIdleSec / 60), f2(v.tripIdleL).c_str());
        text(FontLabel, b, 16, 164, L_BASELINE, cMuted);
      } else {
        text(FontLabel, "L/100 km returns above 10 km/h", 16, 164, L_BASELINE, cMuted);
      }
      stripValues(v);
      break;
    }
  }

  uint16_t barColor = v.screen == Screen::Coast ? cBlue.bar
                    : (v.screen == Screen::Idle || v.screen == Screen::Slow) ? cGray.bar
                    : v.screen == Screen::NoLink ? cOff.bar
                    : v.screen == Screen::Boot ? cTrack
                    : toneColor(v.tone).bar;
  if (debugText[0]) { topBar(barColor); drawDebug(barColor); }
}

void uiWifi(const char* ssid, const char* pass, int clients, int secsLeft) {
  static bool shown = false;
  static int lastKey = -99999;
  if (!shown || firstDraw) {
    tft.fillScreen(cBlack);
    topBar(cBlue.bar);
    text(FontValue, "WiFi on", W / 2, 22, TC_DATUM, cBlue.txt);
    text(FontLabel, "network", 40, 66, TL_DATUM, cMuted);
    text(FontValue, ssid, 40, 84, TL_DATUM, cText);
    text(FontLabel, "password", 40, 116, TL_DATUM, cMuted);
    text(FontValue, pass, 40, 134, TL_DATUM, cText);
    text(FontLabel, "then open  192.168.4.1", 40, 168, TL_DATUM, cMuted);
    text(FontLabel, "tap the screen to close", W / 2, 226, C_BASELINE, cGray.bar);
    text(FontLabel, fwText, W - 6, 24, TR_DATUM, cMuted);
    shown = true;
    firstDraw = false;
    lastKey = -99999;
  }
  int key = clients * 10000 + secsLeft;
  if (key != lastKey) {
    lastKey = key;
    String s = clients ? String(clients) + " phone connected" : String("no phone connected");
    if (secsLeft >= 0) s += "  -  closes in " + mmss(secsLeft);
    tft.fillRect(0, 186, W, 22, cBlack);
    text(FontLabel, s, W / 2, 202, C_BASELINE, clients ? cGreen.txt : cMuted);
  }
  // the gauge must repaint fully when the WiFi screen goes away
  lastScreen = Screen::NoLink;
  firstDraw = false;
  wifiShown = &shown;
}

void uiDebug(const char* t) {
  strncpy(debugText, t, sizeof(debugText) - 1);
  debugText[sizeof(debugText) - 1] = 0;
}

void uiBacklight(uint8_t level) { ledcWrite(0, level); }

void uiBegin(bool backlightOn) {
  tft.init();
  tft.setRotation(3);  // landscape, USB on the left
#if CYD_INVERT_COLORS
  tft.invertDisplay(true);
#endif
  ledcSetup(0, 5000, 8);
  ledcAttachPin(TFT_BL, 0);
  ledcWrite(0, backlightOn ? 255 : 0);

  cGreen  = {rgb(0x1D9E75), rgb(0x5DCAA5)};
  cWhite  = {rgb(0xD3D1C7), rgb(0xF1EFE8)};
  cOrange = {rgb(0xEF9F27), rgb(0xFAC775)};
  cBlue   = {rgb(0x378ADD), rgb(0x85B7EB)};
  cGray   = {rgb(0x5F5E5A), rgb(0xD3D1C7)};
  cOff    = {rgb(0x444441), rgb(0x5F5E5A)};
  cMuted = rgb(0x888780);
  cTrack = rgb(0x2C2C2A);
  cText  = rgb(0xF1EFE8);
  cBlack = rgb(0x0B0B0B);

  // 8-bit sprites: half the RAM, Bluetooth needs it
  sBig.setColorDepth(8);
  sBig.createSprite(BIG_W, BIG_H);
  sBig.loadFont(FontBig);
  sSpeed.setColorDepth(8);
  sSpeed.createSprite(SPD_W, SPD_H);
  sSpeed.loadFont(FontSpeed);
  sCell.setColorDepth(8);
  sCell.createSprite(CELL_W, CELL_H);
  sCell.loadFont(FontValue);

  tft.fillScreen(cBlack);
}

void uiSleep() {
  ledcWrite(0, 0);
  tft.writecommand(0x28);  // display off
  tft.writecommand(0x10);  // sleep in
}
