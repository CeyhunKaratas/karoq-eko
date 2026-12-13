// Karoq eko gösterge: veri toplama (logger) yazılımı v0.1
//
// Ne yapar:
//  1. iCar Pro 2S'i klasik Bluetooth ile bulur (adında vlink/obd/icar/vgate/elm geçen),
//     adresini hatırlar.
//  2. ELM327'yi motor beynine (7E0 -> 7E8, CAN 11 bit 500k) kurar.
//  3. pids.h'deki sorguları öncelik gruplarına göre döngüde sorar.
//  4. Her cevabı HAM haliyle SD karta (/log_NNNN.csv) ve USB seri porta yazar.
//  5. Ekranda bağlantı durumu ve canlı değerleri gösterir.
//
// CSV satırı:  t_ms,cmd,name,raw,value
// '#' ile başlayan satırlar olay/bilgi satırıdır.

#include <Arduino.h>
#include <BluetoothSerial.h>
#include <Preferences.h>
#include <SPI.h>
#include <SD.h>
#include <TFT_eSPI.h>
#include "pids.h"

#define FW_VERSION "0.1"

// ---- CYD donanımı ----
static const int PIN_LED_R = 4, PIN_LED_G = 16, PIN_LED_B = 17;   // aktif LOW
static const int SD_SCK = 18, SD_MISO = 19, SD_MOSI = 23, SD_CS = 5;
// XPT2046 dokunmatik: üçüncü SPI yok, yazılımla (bit-bang) okunur
static const int T_CLK = 25, T_MOSI = 32, T_MISO = 39, T_CS = 33;
// Ham değer -> ekran (yatay). Tahmini kalibrasyon; seri porttaki #TOUCH satırlarıyla düzeltilir.
static const int T_X0 = 200, T_X1 = 3700, T_Y0 = 240, T_Y1 = 3800;
static const int T_Z_MIN = 400;   // basınç eşiği

static const char* BT_LOCAL_NAME = "KaroqLogger";
static const char* BT_NAME_HINTS[] = {"vlink", "obd", "icar", "vgate", "elm"};

BluetoothSerial SerialBT;
Preferences prefs;
TFT_eSPI tft;
SPIClass sdSpi(VSPI);

// ---- durum ----
static bool     sdOk = false;
static File     logFile;
static String   logName = "-";
static uint32_t logRows = 0;
static uint32_t lastFlush = 0;

static String   btName = "-";
static String   btAddr = "-";
static String   elmVersion = "-";
static String   status = "Starting";
static bool     useCount = true;        // "010D1" gibi cevap sayısı eki
static bool     extSessionTried = false;
static bool     extSessionActive = false;
static uint32_t lastTesterPresent = 0;

static bool     btReady = false;
static uint32_t lastEcuOk = 0;
static bool     ecuAlive = false;
static uint32_t errCount = 0;
static float    cycleHz = 0;
static uint32_t lastUi = 0;

// yardımcılar

static void led(bool r, bool g, bool b) {
  digitalWrite(PIN_LED_R, r ? LOW : HIGH);
  digitalWrite(PIN_LED_G, g ? LOW : HIGH);
  digitalWrite(PIN_LED_B, b ? LOW : HIGH);
}

static void logLine(const String& line) {
  Serial.println(line);
  if (sdOk && logFile) {
    logFile.println(line);
    logRows++;
  }
}

static void logEvent(const String& msg) {
  logLine("#" + String(millis()) + "," + msg);
}

static void flushIfDue(bool force = false) {
  if (sdOk && logFile && (force || millis() - lastFlush > 1000)) {
    logFile.flush();   // kontak kapanınca güç aniden gidebilir
    lastFlush = millis();
  }
}

// ekran

static void drawColorTest() {
  tft.fillScreen(TFT_BLACK);
  const uint16_t colors[] = {TFT_RED, TFT_GREEN, TFT_BLUE, TFT_WHITE};
  const char* names[] = {"RED", "GREEN", "BLUE", "WHITE"};
  for (int i = 0; i < 4; i++) {
    tft.fillRect(i * 80, 0, 80, 190, colors[i]);
    tft.setTextColor(i == 3 ? TFT_BLACK : TFT_WHITE, colors[i]);
    tft.setTextDatum(MC_DATUM);
    tft.drawString(names[i], i * 80 + 40, 95, 2);
  }
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.setTextDatum(MC_DATUM);
  tft.drawString("Colour test - Karoq Logger v" FW_VERSION, 160, 205, 2);
  tft.drawString("Do the colours match the labels?", 160, 225, 2);
}

static void drawStatic() {
  tft.fillScreen(TFT_BLACK);
  tft.fillRect(0, 0, 320, 20, 0x2104);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(TFT_WHITE, 0x2104);
  tft.drawString("LOGGER v" FW_VERSION, 4, 2, 2);
  // "BT TARA" düğmesi (dokunma ekranın herhangi bir yerinde de çalışır)
  tft.drawRoundRect(88, 1, 82, 18, 4, TFT_YELLOW);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_YELLOW, 0x2104);
  tft.drawString("BT SCAN", 129, 10, 2);
  tft.setTextDatum(TL_DATUM);
}

static String fmt(float v, int dec) {
  if (isnan(v)) return "--";
  return String(v, dec);
}

static float pidValue(const char* cmd) {
  for (size_t i = 0; i < PID_COUNT; i++)
    if (strcmp(PIDS[i].cmd, cmd) == 0)
      return PIDS[i].hasValue ? PIDS[i].value : NAN;
  return NAN;
}

static bool pidDisabled(const char* cmd) {
  for (size_t i = 0; i < PID_COUNT; i++)
    if (strcmp(PIDS[i].cmd, cmd) == 0) return PIDS[i].disabled;
  return false;
}

// Yakıt debisi hesapları (L/h)
static float mafFuelLh() {
  float maf = pidValue("0110"), lam = pidValue("0134");
  if (isnan(maf) || isnan(lam) || lam < 0.5f) return NAN;
  return maf / (14.5f * lam) / 835.0f * 3600.0f;
}
static float injFuelLh() {
  float q = pidValue("221139"), rpm = pidValue("010C");
  if (isnan(q) || isnan(rpm)) return NAN;
  // 4 silindir, 4 zamanlı: dakikada rpm*2 püskürtme
  return q * rpm * 2.0f * 60.0f / 1e6f / 0.835f;
}

static void drawCell(int col, int row, const char* label, const String& val, uint16_t color = TFT_WHITE) {
  const int x = col * 107 + 4, y = 84 + row * 38;
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(0x8410, TFT_BLACK);
  tft.setTextPadding(100);
  tft.drawString(label, x, y, 1);
  tft.setTextColor(color, TFT_BLACK);
  tft.drawString(val, x, y + 10, 4);
  tft.setTextPadding(0);
}

static String uds(const char* cmd, int dec) {
  if (pidDisabled(cmd)) return "n/a";
  return fmt(pidValue(cmd), dec);
}

static void drawUi() {
  tft.setTextDatum(TL_DATUM);
  tft.setTextPadding(316);

  tft.setTextColor(TFT_WHITE, 0x2104);
  tft.setTextDatum(TR_DATUM);
  tft.setTextPadding(142);
  tft.drawString(status, 316, 2, 2);
  tft.setTextDatum(TL_DATUM);
  tft.setTextPadding(316);

  tft.setTextColor(btReady && SerialBT.connected() ? TFT_GREEN : TFT_RED, TFT_BLACK);
  tft.drawString("BT: " + btName + "  " + btAddr, 4, 24, 2);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.drawString("ELM: " + elmVersion + (extSessionActive ? "  [10 03]" : ""), 4, 42, 2);
  tft.setTextColor(sdOk ? TFT_WHITE : TFT_ORANGE, TFT_BLACK);
  tft.drawString((sdOk ? logName + "  " + String(logRows) + " rows" : String("NO SD CARD - not recording")) +
                 "   " + fmt(cycleHz, 1) + " Hz  err " + String(errCount), 4, 60, 2);
  tft.setTextPadding(0);

  // sütun 1: temel değerler
  drawCell(0, 0, "SPEED km/h",  fmt(pidValue("010D"), 0));
  drawCell(0, 1, "RPM",       fmt(pidValue("010C"), 0));
  drawCell(0, 2, "MAF g/s",   fmt(pidValue("0110"), 1));
  drawCell(0, 3, "LAMBDA",    fmt(pidValue("0134"), 2));
  // sütun 2: aday adresler (rölantide ~0.9 L/h bekleniyor)
  drawCell(1, 0, "22 111A",   uds("22111A", 2), TFT_YELLOW);
  drawCell(1, 1, "22 10A0",   uds("2210A0", 2), TFT_YELLOW);
  drawCell(1, 2, "22 204C",   uds("22204C", 2), TFT_YELLOW);
  drawCell(1, 3, "22 1139 mg",uds("221139", 2), TFT_YELLOW);
  // sütun 3: hesaplananlar
  drawCell(2, 0, "MAF+L L/h", fmt(mafFuelLh(), 2), TFT_CYAN);
  drawCell(2, 1, "INJ L/h",   fmt(injFuelLh(), 2), TFT_CYAN);
  drawCell(2, 2, "COOL C",    fmt(pidValue("0105"), 0));
  drawCell(2, 3, "VOLT",      fmt(pidValue("ATRV"), 1));
}

static void setStatus(const String& s) {
  status = s;
  drawUi();
}

// SD

static void openLog() {
  sdSpi.begin(SD_SCK, SD_MISO, SD_MOSI, SD_CS);
  sdOk = SD.begin(SD_CS, sdSpi, 20000000);
  if (!sdOk) return;
  prefs.begin("logger", false);
  uint32_t n = prefs.getUInt("n", 0) + 1;
  prefs.putUInt("n", n);
  prefs.end();
  char buf[24];
  snprintf(buf, sizeof(buf), "/log_%04u.csv", (unsigned)n);
  logName = String(buf).substring(1);
  logFile = SD.open(buf, FILE_WRITE);
  if (!logFile) { sdOk = false; return; }
  logFile.println("t_ms,cmd,name,raw,value");
  logEvent("FW," FW_VERSION);
  flushIfDue(true);
}

// USB'den dosya aktarımı
// Seri port komutları (satır sonu \n):
//   LS          -> "<<LS>>", her dosya için "ad boyut", "<<END>>"
//   GET ad      -> "<<BEGIN ad boyut>>\n", ham baytlar, "\n<<END>>"

static String serialCmd;

static void dumpFile(String name) {
  name.trim();
  if (!name.startsWith("/")) name = "/" + name;
  flushIfDue(true);
  File f = SD.open(name, FILE_READ);
  if (!f) { Serial.println("<<ERR missing " + name + ">>"); return; }
  Serial.printf("<<BEGIN %s %u>>\n", name.c_str(), (unsigned)f.size());
  uint8_t buf[512];
  while (f.available()) {
    int n = f.read(buf, sizeof(buf));
    if (n <= 0) break;
    Serial.write(buf, n);
  }
  f.close();
  Serial.println("\n<<END>>");
}

static void pollSerial() {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r') continue;
    if (c != '\n') { if (serialCmd.length() < 64) serialCmd += c; continue; }
    String cmd = serialCmd;
    serialCmd = "";
    cmd.trim();
    if (!sdOk) { Serial.println("<<ERR no SD>>"); continue; }
    if (cmd == "LS") {
      flushIfDue(true);
      Serial.println("<<LS>>");
      File root = SD.open("/");
      for (File f = root.openNextFile(); f; f = root.openNextFile()) {
        if (!f.isDirectory()) Serial.printf("%s %u\n", f.name(), (unsigned)f.size());
        f.close();
      }
      root.close();
      Serial.println("<<END>>");
    } else if (cmd.startsWith("GET ")) {
      dumpFile(cmd.substring(4));
    }
  }
}

// ELM327

// Komutu gönderir, '>' istemine kadar okur. Satırları '|' ile birleştirir,
// boşlukları siler, "SEARCHING..." satırını atar.
static String elmCmd(const String& cmd, uint32_t timeoutMs = 1000) {
  while (SerialBT.available()) SerialBT.read();
  SerialBT.print(cmd);
  SerialBT.print('\r');
  String buf;
  uint32_t t0 = millis();
  bool done = false;
  while (millis() - t0 < timeoutMs) {
    while (SerialBT.available()) {
      char c = (char)SerialBT.read();
      if (c == '>') { done = true; break; }
      buf += c;
    }
    if (done) break;
    delay(1);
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
  return r == "TIMEOUT" || r.indexOf("NODATA") >= 0 || r.indexOf("ERROR") >= 0 ||
         r.indexOf("UNABLE") >= 0 || r.indexOf("STOPPED") >= 0 || r == "?" ||
         r.indexOf("BUSINIT") >= 0 || r.length() == 0;
}

static int hexVal(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// Pozitif cevabı bulur: 01xx -> 41xx, 22xxxx -> 62xxxx, 09xx -> 49xx.
// Bulursa veri baytlarını döndürür. Negatif cevapta nrc doldurulur.
static int parseResponse(const char* cmd, const String& raw, uint8_t* data, int maxLen, int* nrc) {
  *nrc = -1;
  int svc = hexVal(cmd[0]) * 16 + hexVal(cmd[1]);
  char prefix[16];
  snprintf(prefix, sizeof(prefix), "%02X%s", svc + 0x40, cmd + 2);
  int idx = raw.indexOf(prefix);
  if (idx < 0) {
    char neg[8];
    snprintf(neg, sizeof(neg), "7F%02X", svc);
    int n = raw.indexOf(neg);
    if (n >= 0 && (int)raw.length() >= n + 6)
      *nrc = hexVal(raw[n + 4]) * 16 + hexVal(raw[n + 5]);
    return -1;
  }
  int p = idx + strlen(prefix), len = 0;
  while (len < maxLen && p + 1 < (int)raw.length()) {
    int h = hexVal(raw[p]), l = hexVal(raw[p + 1]);
    if (h < 0 || l < 0) break;
    data[len++] = h * 16 + l;
    p += 2;
  }
  return len;
}

static bool decode(Decode d, const uint8_t* b, int n, float* out) {
  switch (d) {
    case D_A:       if (n < 1) return false; *out = b[0]; return true;
    case D_U8:      if (n < 1) return false; *out = b[0]; return true;
    case D_A_M40:   if (n < 1) return false; *out = b[0] - 40.0f; return true;
    case D_A_PCT:   if (n < 1) return false; *out = b[0] * 100.0f / 255.0f; return true;
    case D_RPM:     if (n < 2) return false; *out = (b[0] * 256 + b[1]) / 4.0f; return true;
    case D_U16_100: if (n < 2) return false; *out = (b[0] * 256 + b[1]) / 100.0f; return true;
    case D_S16_100: if (n < 2) return false; *out = (int16_t)(b[0] * 256 + b[1]) / 100.0f; return true;
    case D_LAMBDA:  if (n < 2) return false; *out = (b[0] * 256 + b[1]) * 2.0f / 65536.0f; return true;
    default: return false;
  }
}

static void startExtendedSession() {
  extSessionTried = true;
  String r = elmCmd("1003", 1500);
  extSessionActive = r.indexOf("5003") >= 0;
  logEvent(String("EXT_SESSION,") + r + "," + (extSessionActive ? "ok" : "fail"));
  lastTesterPresent = millis();
}

static void query(Pid& p) {
  String req = p.cmd;
  bool isObd = req.startsWith("01") || req.startsWith("22");
  if (useCount && isObd) req += "1";

  uint32_t t = millis();
  String raw = elmCmd(req, 1000);

  bool ok = false;
  float v = NAN;
  int nrc = -1;
  if (req.startsWith("AT")) {
    ok = !isError(raw);
    if (ok) v = raw.toFloat();
  } else if (!isError(raw)) {
    uint8_t data[8];
    int n = parseResponse(p.cmd, raw, data, sizeof(data), &nrc);
    if (n >= 0) {
      ok = true;
      if (!decode(p.dec, data, n, &v)) v = NAN;
    }
  }

  String line = String(t) + "," + p.cmd + "," + p.name + "," + raw + ",";
  if (ok && !isnan(v)) line += String(v, 3);
  logLine(line);

  if (ok) {
    p.everOk = true;
    p.fails = 0;
    if (!isnan(v)) { p.value = v; p.hasValue = true; }
    if (isObd || p.grp == G_FAST) lastEcuOk = millis();
  } else {
    errCount++;
    // 22 servisi oturum istiyorsa (7F 22 7F / 7F 22 11) bir kez 10 03 dene
    if (req.startsWith("22") && (nrc == 0x7F || nrc == 0x11) && !extSessionTried) startExtendedSession();
    if (ecuAlive && ++p.fails >= 4 && !p.everOk) {
      p.disabled = true;
      logEvent(String("DISABLED,") + p.cmd + "," + raw);
    }
  }
}

// Bluetooth

static bool nameMatches(String n) {
  n.toLowerCase();
  for (auto h : BT_NAME_HINTS) if (n.indexOf(h) >= 0) return true;
  return false;
}

// Klasik BT PIN'i bilinmiyor: çalışan PIN kaydedilir, yoksa sırayla denenir.
static const char* BT_PINS[] = {"1234", "0000", "6789"};
static const int BT_PIN_COUNT = 3;

static bool tryConnect(const String& addr) {
  prefs.begin("logger", false);
  int first = prefs.getInt("pin", 0) % BT_PIN_COUNT;
  prefs.end();
  for (int k = 0; k < BT_PIN_COUNT; k++) {
    int pi = (first + k) % BT_PIN_COUNT;
    SerialBT.setPin(BT_PINS[pi]);
    setStatus(String("BT conn. PIN ") + BT_PINS[pi]);
    if (SerialBT.connect(BTAddress(addr))) {
      logEvent(String("BT_PIN_OK,") + BT_PINS[pi]);
      prefs.begin("logger", false);
      prefs.putInt("pin", pi);
      prefs.end();
      return true;
    }
    logEvent(String("BT_PIN_FAIL,") + BT_PINS[pi] + "," + addr);
    delay(500);
  }
  return false;
}

static bool connectAdapter() {
  led(true, false, false);
  prefs.begin("logger", false);
  String saved = prefs.getString("addr", "");
  btName = prefs.getString("name", "-");
  prefs.end();

  if (saved.length()) {
    btAddr = saved;
    if (tryConnect(saved)) return true;
    logEvent("BT_SAVED_FAILED," + saved);
  }

  setStatus("BT scanning");
  BTScanResults* res = SerialBT.discover(10000);
  if (!res || res->getCount() == 0) {
    logEvent("BT_SCAN,0 devices");
    setStatus("No BT devices");
    return false;
  }
  String found, foundName;
  for (int i = 0; i < res->getCount(); i++) {
    BTAdvertisedDevice* d = res->getDevice(i);
    String n = d->haveName() ? String(d->getName().c_str()) : String("?");
    String a = String(d->getAddress().toString().c_str());
    logEvent("BT_SEEN," + n + "," + a);
    if (!found.length() && nameMatches(n)) { found = a; foundName = n; }
  }
  if (!found.length()) {
    setStatus("No OBD adapter");
    return false;
  }
  btName = foundName;
  btAddr = found;
  if (!tryConnect(found)) {
    logEvent("BT_CONNECT_FAILED," + found);
    return false;
  }
  prefs.begin("logger", false);
  prefs.putString("addr", found);
  prefs.putString("name", foundName);
  prefs.end();
  return true;
}

// dokunmatik

static uint16_t tpRead(uint8_t cmd) {
  for (int i = 7; i >= 0; i--) {
    digitalWrite(T_MOSI, (cmd >> i) & 1);
    digitalWrite(T_CLK, HIGH); delayMicroseconds(1);
    digitalWrite(T_CLK, LOW);  delayMicroseconds(1);
  }
  uint16_t v = 0;
  for (int i = 11; i >= 0; i--) {
    digitalWrite(T_CLK, HIGH); delayMicroseconds(1);
    digitalWrite(T_CLK, LOW);  delayMicroseconds(1);
    v |= digitalRead(T_MISO) << i;
  }
  return v;
}

// Basılıysa true; ham ve ekran koordinatlarını doldurur.
static bool tpSample(int* rx, int* ry, int* sx, int* sy) {
  digitalWrite(T_CS, LOW);
  int z = tpRead(0xB0) + 4095 - tpRead(0xC0);
  bool down = z > T_Z_MIN;
  if (down) {
    int ax = 0, ay = 0;
    for (int i = 0; i < 4; i++) { ax += tpRead(0x90); ay += tpRead(0xD0); }
    *rx = ax / 4; *ry = ay / 4;
  }
  tpRead(0x80);   // güç tasarrufu, IRQ açık
  digitalWrite(T_CS, HIGH);
  if (!down) return false;
  *sx = constrain(map(*rx, T_X0, T_X1, 0, 319), 0, 319);
  *sy = constrain(map(*ry, T_Y0, T_Y1, 0, 239), 0, 239);
  return true;
}

static bool     tpWasDown = false;
static uint32_t tpLastChange = 0;
static int      tapX = 0, tapY = 0;

// Yeni bir dokunuş (parmak değdiği an) olduysa true; tapX/tapY'yi doldurur.
static bool pollTap() {
  int rx, ry, sx, sy;
  bool down = tpSample(&rx, &ry, &sx, &sy);
  bool tap = false;
  if (down != tpWasDown && millis() - tpLastChange > 80) {
    tpWasDown = down;
    tpLastChange = millis();
    if (down) {
      tap = true;
      tapX = sx; tapY = sy;
      logEvent("TOUCH," + String(rx) + "," + String(ry) + "," + String(sx) + "," + String(sy));
    }
  }
  return tap;
}

// ms boyunca bekler, dokunulursa erken döner (true).
static bool waitTap(uint32_t ms) {
  uint32_t t0 = millis();
  while (millis() - t0 < ms) {
    pollSerial();
    if (pollTap()) return true;
    delay(20);
  }
  return false;
}

static void drawCross(int x, int y, uint16_t c) {
  tft.drawFastHLine(x - 8, y, 17, c);
  tft.drawFastVLine(x, y - 8, 17, c);
  tft.drawCircle(x, y, 4, c);
}

// Elle tarama: bulunan cihazları listeler, dokunulan cihazı adaptör olarak kaydeder.
static void manualScan() {
  if (SerialBT.connected()) { setStatus("BT already connected"); return; }
  tft.fillScreen(TFT_BLACK);
  tft.setTextDatum(TL_DATUM);
  tft.setTextColor(TFT_YELLOW, TFT_BLACK);
  tft.drawString("BT scanning (10 s)...", 4, 4, 2);
  led(false, false, true);
  BTScanResults* res = SerialBT.discover(10000);
  int n = res ? min((int)res->getCount(), 8) : 0;
  logEvent("BT_MANUAL_SCAN," + String(res ? res->getCount() : 0));

  String names[8], addrs[8];
  tft.fillScreen(TFT_BLACK);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.drawString(n ? "Tap your adapter - 30 s" : "No devices found", 4, 4, 2);
  for (int i = 0; i < n; i++) {
    BTAdvertisedDevice* d = res->getDevice(i);
    names[i] = d->haveName() ? String(d->getName().c_str()) : String("?");
    addrs[i] = String(d->getAddress().toString().c_str());
    logEvent("BT_SEEN," + names[i] + "," + addrs[i]);
    int y = 26 + i * 24;
    tft.drawRect(0, y, 320, 23, 0x4208);
    tft.setTextColor(nameMatches(names[i]) ? TFT_GREEN : TFT_WHITE, TFT_BLACK);
    tft.drawString(names[i].substring(0, 22), 4, y + 4, 2);
    tft.setTextColor(0x8410, TFT_BLACK);
    tft.drawString(addrs[i], 200, y + 6, 1);
  }
  tft.fillRect(0, 220, 320, 20, 0x4208);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_WHITE, 0x4208);
  tft.drawString("CANCEL", 160, 230, 2);
  tft.setTextDatum(TL_DATUM);

  uint32_t t0 = millis();
  while (millis() - t0 < 30000) {
    if (!waitTap(30000 - (millis() - t0))) break;
    drawCross(tapX, tapY, TFT_MAGENTA);   // dokunmatik kalibrasyon kontrolü
    if (tapY >= 218) break;
    int i = (tapY - 26) / 24;
    if (tapY >= 26 && i < n) {
      tft.fillRect(0, 26 + i * 24, 320, 23, TFT_DARKGREEN);
      prefs.begin("logger", false);
      prefs.putString("addr", addrs[i]);
      prefs.putString("name", names[i]);
      prefs.end();
      btName = names[i];
      btAddr = addrs[i];
      logEvent("BT_CHOSEN," + names[i] + "," + addrs[i]);
      delay(600);
      break;
    }
  }
  drawStatic();
  drawUi();
}

// ELM kurulumu

static bool initElm() {
  setStatus("ELM setup");
  elmCmd("ATZ", 2500);
  delay(300);
  const char* init[] = {"ATE0", "ATL0", "ATS0", "ATH0", "ATSP6", "ATSH7E0", "ATCRA7E8", "ATAT1"};
  for (auto c : init) {
    String r = elmCmd(c, 1000);
    logEvent(String("INIT,") + c + "," + r);
  }
  elmVersion = elmCmd("ATI", 1000);
  logEvent("ELM," + elmVersion + "," + btName + "," + btAddr);
  logEvent("PROTO," + elmCmd("ATDPN", 1000));

  // ECU cevap veriyor mu?
  setStatus("Waiting for ECU");
  String r = elmCmd("0100", 3000);
  logEvent("PROBE,0100," + r);
  if (isError(r)) return false;

  // Cevap sayısı eki destekleniyor mu?
  String rc = elmCmd("010D1", 1000);
  useCount = rc.indexOf("410D") >= 0;
  logEvent(String("COUNT_SUFFIX,") + (useCount ? "on," : "off,") + rc);
  return true;
}

// DID taraması
// Aday adreslerin hiçbiri tutmazsa diye: motor rölantideyken (açılışta bir kez)
// 22 1000..12FF aralığının tamamı sorulur, her cevap ham olarak kaydedilir.
// Doğru yakıt debisi adresi sonradan masa başında kayıttan aranır.

static const uint16_t SWEEP_FROM = 0x1000, SWEEP_TO = 0x12FF;
static bool swept = false;

static void didSweep() {
  const int total = SWEEP_TO - SWEEP_FROM + 1;
  logEvent(String("SWEEP_START,") + String(SWEEP_FROM, HEX) + "-" + String(SWEEP_TO, HEX) +
           ",rpm=" + fmt(pidValue("010C"), 0));
  led(false, true, true);
  int pos = 0;
  for (uint32_t did = SWEEP_FROM; did <= SWEEP_TO; did++) {
    char cmd[8];
    snprintf(cmd, sizeof(cmd), "22%04X", (unsigned)did);
    uint32_t t = millis();
    String raw = elmCmd(String(cmd) + (useCount ? "1" : ""), 500);
    uint8_t data[8];
    int nrc;
    if (!isError(raw) && parseResponse(cmd, raw, data, sizeof(data), &nrc) >= 0) pos++;
    logLine(String(t) + "," + cmd + ",sweep," + raw + ",");
    if (!SerialBT.connected()) return;
    if (extSessionActive && millis() - lastTesterPresent > 2000) {
      elmCmd("3E00", 500);
      lastTesterPresent = millis();
    }
    if ((did & 0x0F) == 0) {
      status = "DID " + String(did - SWEEP_FROM) + "/" + String(total) + " +" + String(pos);
      drawUi();
      flushIfDue();
    }
  }
  logEvent("SWEEP_END," + String(pos) + " positive");
  flushIfDue(true);
}

// ana döngü

void setup() {
  pinMode(PIN_LED_R, OUTPUT);
  pinMode(PIN_LED_G, OUTPUT);
  pinMode(PIN_LED_B, OUTPUT);
  led(false, false, false);
  pinMode(T_CLK, OUTPUT);
  pinMode(T_MOSI, OUTPUT);
  pinMode(T_CS, OUTPUT);
  pinMode(T_MISO, INPUT);
  digitalWrite(T_CS, HIGH);
  digitalWrite(T_CLK, LOW);
  Serial.begin(115200);

  tft.init();
  tft.setRotation(1);   // yatay 320x240
#if CYD_INVERT_COLORS
  tft.invertDisplay(true);
#endif
  drawColorTest();
  delay(2500);

  drawStatic();
  openLog();
  drawUi();

  SerialBT.begin(BT_LOCAL_NAME, true);   // master
  SerialBT.setPin("1234");
  btReady = true;
}

void loop() {
  pollSerial();
  if (!SerialBT.connected()) {
    ecuAlive = false;
    if (!connectAdapter()) {
      // 15 sn sonra otomatik yeniden dener; bu arada dokunulursa elle tarama
      if (waitTap(15000)) manualScan();
      return;
    }
    logEvent("BT_CONNECTED," + btName + "," + btAddr);
    led(false, false, true);
    // ECU cevap verene kadar (kontak açılana kadar) kurulumu tekrarla
    while (!initElm()) {
      if (!SerialBT.connected()) return;
      setStatus("No ECU (ignition?)");
      delay(2000);
    }
    lastEcuOk = millis();
    ecuAlive = true;
    setStatus("Recording");
  }

  uint32_t cycleStart = millis();

  // hızlı grup
  for (size_t i = 0; i < PID_COUNT; i++) {
    Pid& p = PIDS[i];
    if (p.grp == G_FAST && !p.disabled) query(p);
    if (!SerialBT.connected()) return;
  }

  // açılışta bir kez, motor çalışır ve araç dururken DID taraması (~1 dk)
  if (!swept && ecuAlive) {
    float rpm = pidValue("010C"), spd = pidValue("010D");
    if (!isnan(rpm) && rpm > 500 && !isnan(spd) && spd < 1) {
      didSweep();
      swept = true;
      if (!SerialBT.connected()) return;
    }
  }

  // zamanı gelen yavaş/periyodik/tek seferlik sorgular (döngü başına en fazla 3)
  int extra = 0;
  uint32_t now = millis();
  for (size_t i = 0; i < PID_COUNT && extra < 3; i++) {
    Pid& p = PIDS[i];
    if (p.grp == G_FAST || p.disabled || (int32_t)(now - p.nextDue) < 0) continue;
    query(p);
    extra++;
    if (p.grp == G_SLOW) p.nextDue = now + SLOW_MS;
    else if (p.grp == G_PERIODIC) p.nextDue = now + PERIODIC_MS;
    else if (p.everOk || p.fails >= 2) p.disabled = true;   // G_ONCE: bitti
  }

  if (extSessionActive && millis() - lastTesterPresent > 2000) {
    elmCmd("3E00", 500);
    lastTesterPresent = millis();
  }

  // ECU canlılık takibi (kontak kapanınca cevaplar kesilir)
  bool alive = millis() - lastEcuOk < 5000;
  if (alive != ecuAlive) {
    ecuAlive = alive;
    logEvent(alive ? "ECU_BACK" : "ECU_LOST");
    flushIfDue(true);
  }
  if (!ecuAlive) delay(1000);

  uint32_t dt = millis() - cycleStart;
  if (dt > 0) cycleHz = cycleHz * 0.8f + (1000.0f / dt) * 0.2f;

  if (ecuAlive) {
    status = "Recording";
    led(false, (millis() / 250) % 2, false);   // yeşil yanıp sönme = kayıt
  } else {
    status = "No ECU";
    led(false, false, true);
  }

  flushIfDue();
  if (pollTap()) drawCross(tapX, tapY, TFT_MAGENTA);   // bağlıyken: sadece dokunmatik testi
  if (millis() - lastUi > 500) {
    drawUi();
    lastUi = millis();
  }
}
