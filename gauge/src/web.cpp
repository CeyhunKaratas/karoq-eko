#include "web.h"

#include <Arduino.h>
#include <DNSServer.h>
#include <SD.h>
#include <Update.h>
#include <WebServer.h>
#include <WiFi.h>
#include <sys/time.h>
#include <vector>

#include "health.h"
#include "store.h"

static WebServer server(80);
static DNSServer dns;
static bool active = false;
static const TripState* state = nullptr;
static const char* fw = "";
static uint32_t lastRequest = 0;
static bool updating = false;
static String updateResult;

bool webActive() { return active; }
int webClients() { return active ? WiFi.softAPgetStationNum() : 0; }
bool webBusy() { return active && (updating || millis() - lastRequest < 10000); }

// page
static const char PAGE[] PROGMEM = R"HTML(<!DOCTYPE html>
<html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Karoq-Eko</title><style>
body{font-family:system-ui,sans-serif;margin:0;background:#111;color:#eee}
main{max-width:640px;margin:auto;padding:12px}
h1{font-size:20px;margin:8px 0}h2{font-size:16px;margin:20px 0 6px;color:#9cf}
.cards{display:grid;grid-template-columns:1fr 1fr;gap:8px}
.card{background:#222;border-radius:8px;padding:10px}.card b{font-size:22px;display:block}
small{color:#999}table{border-collapse:collapse;width:100%;font-size:13px}
td,th{padding:4px 6px;border-bottom:1px solid #333;text-align:right}th{color:#999;font-weight:normal}
td:first-child,th:first-child{text-align:left}
a.btn,button{display:inline-block;background:#2a6;color:#fff;border:0;border-radius:6px;padding:10px 14px;
margin:4px 4px 4px 0;text-decoration:none;font-size:15px}
a.btn.gray{background:#444}#up{margin-top:6px}
</style></head><body><main>
<h1>Karoq-Eko <small id="fw"></small></h1>
<div class="cards">
<div class="card"><small>this trip</small><b id="trip">-</b><small id="tripx"></small></div>
<div class="card"><small>last trip</small><b id="last">-</b><small id="lastx"></small></div>
<div class="card"><small>this tank</small><b id="tank">-</b><small id="tankx"></small></div>
<div class="card"><small>previous tank</small><b id="ptank">-</b><small id="ptankx"></small></div>
</div>
<h2>Trips</h2><table id="trips"></table>
<h2>Tanks</h2><table id="tanks"></table>
<h2>Fault codes <small>(engine, read only)</small></h2><p id="fnow"><small>-</small></p>
<table id="faults"></table>
<h2>Battery</h2><table id="battery"></table>
<h2>Download</h2>
<a class="btn" href="/package.zip">Data package</a>
<a class="btn gray" href="/package.zip?raw=1">With raw drive logs</a>
<div id="files"></div>
<h2>Firmware update</h2>
<form id="upf"><input type="file" id="bin" accept=".bin"><br><button id="up">Upload</button></form>
<p id="ups"></p>
</main><script>
const $=id=>document.getElementById(id);
fetch('/time?epoch='+Math.floor(Date.now()/1000)+'&tz='+new Date().getTimezoneOffset());
const avg=t=>t.km>0.05?(t.fuel/t.km*100).toFixed(1)+' L/100':'-';
const ex=t=>t.km.toFixed(1)+' km · '+t.fuel.toFixed(2)+' L · free '+t.free.toFixed(1)+' km';
fetch('/summary.json').then(r=>r.json()).then(s=>{
 $('fw').textContent='v'+s.fw;
 for(const[k,t]of[['trip',s.trip],['last',s.last_trip],['tank',s.tank],['ptank',s.last_tank]]){
  $(k).textContent=avg(t);$(k+'x').textContent=ex(t);}
 $('fnow').innerHTML='<small>last read: '+s.faults_now+'</small>';
 $('files').innerHTML='<p><small>SD: '+s.sd_used_mb+' / '+s.sd_total_mb+' MB · '+s.raw_logs+' raw logs</small></p>';
});
function table(id,url,cols,keep){fetch(url).then(r=>r.ok?r.text():'').then(t=>{
 const rows=t.trim().split('\n').filter(x=>x);if(rows.length<2){$(id).innerHTML='<tr><td><small>none yet</small></td></tr>';return;}
 const h=rows[0].split(',');const body=rows.slice(1).filter(r=>!keep||keep(r.split(',')));const idx=cols.map(c=>h.indexOf(c));
 let html='<tr>'+cols.map(c=>'<th>'+c+'</th>').join('')+'</tr>';
 for(const r of body.reverse().slice(0,30)){const v=r.split(',');html+='<tr>'+idx.map(i=>'<td>'+(v[i]||'').replace('T',' ').slice(0,16)+'</td>').join('')+'</tr>';}
 $(id).innerHTML=html;});}
table('trips','/file?name=/trips.csv',['ended_at','km','avg_l100','free_km','idle_min'],v=>+v[2]>=1);
table('tanks','/file?name=/tanks.csv',['at','km','fuel_l','avg_l100']);
table('faults','/file?name=/faults.csv',['at','kind','code','event']);
table('battery','/file?name=/battery.csv',['at','rest_v','crank_min_v','charge_v']);
$('upf').onsubmit=e=>{e.preventDefault();const f=$('bin').files[0];if(!f)return;
 const x=new XMLHttpRequest();x.open('POST','/update');
 x.upload.onprogress=p=>$('ups').textContent='uploading '+Math.round(p.loaded/p.total*100)+' %';
 x.onload=()=>$('ups').textContent=x.responseText;x.onerror=()=>$('ups').textContent='failed';
 const d=new FormData();d.append('fw',f,f.name);x.send(d);};
</script></body></html>)HTML";

// summary
static void totalsJson(String& o, const char* name, const Totals& t) {
  char b[200];
  snprintf(b, sizeof(b), "\"%s\":{\"km\":%.2f,\"fuel\":%.3f,\"free\":%.2f,\"idle_min\":%.1f,\"idle_l\":%.3f}", name,
           t.km, t.fuelL, t.freeKm, t.idleSec / 60.0, t.idleL);
  o += b;
}

static int countRawLogs(uint64_t* bytes) {
  int n = 0;
  File root = SD.open("/");
  for (File f = root.openNextFile(); f; f = root.openNextFile()) {
    String nm = f.name();
    if (!f.isDirectory() && (nm.startsWith("drive_") || nm.startsWith("log_"))) {
      n++;
      if (bytes) *bytes += f.size();
    }
  }
  return n;
}

static String summaryJson() {
  String o = "{";
  char at[24], b[160];
  clockIso(at, sizeof(at));
  snprintf(b, sizeof(b), "\"fw\":\"%s\",\"generated_at\":\"%s\",\"uptime_s\":%lu,", fw, at, millis() / 1000);
  o += b;
  if (state) {
    snprintf(b, sizeof(b), "\"trip_no\":%u,\"refuels\":%u,\"tank_level_l\":%.1f,\"prev_tank_avg\":%.2f,",
             (unsigned)state->tripNo, (unsigned)state->refuels, state->tankLevel, state->prevTankAvg);
    o += b;
    totalsJson(o, "trip", state->trip); o += ',';
    totalsJson(o, "last_trip", state->lastTrip); o += ',';
    totalsJson(o, "tank", state->tank); o += ',';
    totalsJson(o, "last_tank", state->lastTank); o += ',';
  }
  int raws = countRawLogs(nullptr);
  snprintf(b, sizeof(b), "\"raw_logs\":%d,\"current_raw_log\":\"%s\",\"sd_total_mb\":%llu,\"sd_used_mb\":%llu,",
           raws, rawLogName(), SD.totalBytes() >> 20, SD.usedBytes() >> 20);
  o += b;
  o += "\"faults_now\":\"" + String(healthFaultsNow()) + "\",";
  o += "\"ecu\":null,\"vin\":null}";  // not read yet
  return o;
}

// zip (stored, streamed)
// Files are stored without compression; sizes and CRC follow each file in a data descriptor,
// so nothing has to be read twice. Central directory at the end.
static uint32_t crcTable[256];
static void crcInit() {
  for (uint32_t i = 0; i < 256; i++) {
    uint32_t c = i;
    for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320 ^ (c >> 1) : c >> 1;
    crcTable[i] = c;
  }
}
static uint32_t crcUpdate(uint32_t crc, const uint8_t* d, size_t n) {
  crc = ~crc;
  while (n--) crc = crcTable[(crc ^ *d++) & 0xFF] ^ (crc >> 8);
  return ~crc;
}

struct ZipEntry { String name; uint32_t crc, size, offset; };

class ZipStream {
 public:
  void addBytes(const String& name, const uint8_t* data, size_t n) {
    begin(name);
    put(data, n);
    cur_.crc = crcUpdate(0, data, n);
    cur_.size = n;
    finish();
  }
  void addFile(const String& name, const char* path, uint32_t want) {
    File f = SD.open(path);
    begin(name);
    static uint8_t buf[2048];
    uint32_t crc = 0, size = 0;
    while (size < want) {
      int n = f ? f.read(buf, min((uint32_t)sizeof(buf), want - size)) : 0;
      if (n <= 0) {  // file shorter than announced: pad so the zip stays valid
        n = min((uint32_t)sizeof(buf), want - size);
        memset(buf, ' ', n);
      }
      crc = crcUpdate(crc, buf, n);
      size += n;
      put(buf, n);
    }
    if (f) f.close();
    cur_.crc = crc;
    cur_.size = size;
    finish();
  }
  void end() {
    uint32_t cdStart = pos_, cdSize = 0;
    for (auto& e : entries_) {
      uint8_t h[46] = {0};
      le32(h, 0x02014b50); le16(h + 4, 20); le16(h + 6, 20); le16(h + 8, 0x0808);
      le32(h + 16, e.crc); le32(h + 20, e.size); le32(h + 24, e.size); le16(h + 28, e.name.length());
      le32(h + 42, e.offset);
      put(h, 46);
      put((const uint8_t*)e.name.c_str(), e.name.length());
      cdSize += 46 + e.name.length();
    }
    uint8_t z[22] = {0};
    le32(z, 0x06054b50); le16(z + 8, entries_.size()); le16(z + 10, entries_.size());
    le32(z + 12, cdSize); le32(z + 16, cdStart);
    put(z, 22);
    flush();
  }

 private:
  void begin(const String& name) {
    cur_ = {name, 0, 0, pos_};
    uint8_t h[30] = {0};
    // bit 3: sizes in the data descriptor; bit 11: UTF-8 names
    le32(h, 0x04034b50); le16(h + 4, 20); le16(h + 6, 0x0808); le16(h + 26, name.length());
    put(h, 30);
    put((const uint8_t*)name.c_str(), name.length());
  }
  void finish() {
    uint8_t d[16];
    le32(d, 0x08074b50); le32(d + 4, cur_.crc); le32(d + 8, cur_.size); le32(d + 12, cur_.size);
    put(d, 16);
    entries_.push_back(cur_);
  }
  void put(const uint8_t* d, size_t n) {
    pos_ += n;
    while (n) {
      size_t k = min(n, sizeof(out_) - outLen_);
      memcpy(out_ + outLen_, d, k);
      outLen_ += k; d += k; n -= k;
      if (outLen_ == sizeof(out_)) flush();
    }
  }
  void flush() {
    if (outLen_) server.sendContent((const char*)out_, outLen_);
    outLen_ = 0;
    lastRequest = millis();
  }
  static void le16(uint8_t* p, uint16_t v) { p[0] = v; p[1] = v >> 8; }
  static void le32(uint8_t* p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

  std::vector<ZipEntry> entries_;
  ZipEntry cur_;
  uint32_t pos_ = 0;
  uint8_t out_[1460];
  size_t outLen_ = 0;
};

struct PackItem { String name, path; uint32_t size; };

static void handlePackage() {
  bool raw = server.arg("raw") == "1";
  String sum = summaryJson();
  std::vector<PackItem> items;
  auto addPath = [&](const String& name, const String& path) {
    File f = SD.open(path);
    if (f && !f.isDirectory()) items.push_back({name, path, (uint32_t)f.size()});
  };
  const char* plain[] = {"trips.csv", "tanks.csv", "faults.csv", "battery.csv"};
  for (auto n : plain) addPath(n, String("/") + n);
  File dir = SD.open("/research");
  if (dir && dir.isDirectory())
    for (File f = dir.openNextFile(); f; f = dir.openNextFile())
      if (!f.isDirectory()) items.push_back({String("research/") + f.name(), f.path(), (uint32_t)f.size()});
  if (raw) {
    File root = SD.open("/");
    for (File f = root.openNextFile(); f; f = root.openNextFile()) {
      String nm = f.name();
      if (!f.isDirectory() && (nm.startsWith("drive_") || nm.startsWith("log_")))
        items.push_back({"raw/" + nm, f.path(), (uint32_t)f.size()});
    }
  }
  // stored zip: the size is known in advance -> plain Content-Length, no chunked transfer
  auto entrySize = [](const String& n, uint32_t sz) { return 30 + n.length() + sz + 16 + 46 + n.length(); };
  uint32_t total = 22 + entrySize("summary.json", sum.length());
  for (auto& it : items) total += entrySize(it.name, it.size);

  char at[24], disp[80];
  clockIso(at, sizeof(at));
  String stamp = at[0] ? String(at).substring(0, 10) : String("nodate");
  snprintf(disp, sizeof(disp), "attachment; filename=\"karoq-eko_%s%s.zip\"", stamp.c_str(), raw ? "_raw" : "");
  server.sendHeader("Content-Disposition", disp);
  server.setContentLength(total);
  server.send(200, "application/zip", "");

  ZipStream z;
  z.addBytes("summary.json", (const uint8_t*)sum.c_str(), sum.length());
  for (auto& it : items) z.addFile(it.name, it.path.c_str(), it.size);
  z.end();
}

// handlers
static void handleFile() {
  String name = server.arg("name");
  if (!name.startsWith("/") || name.indexOf("..") >= 0 || !SD.exists(name)) {
    server.send(404, "text/plain", "not found");
    return;
  }
  File f = SD.open(name);
  server.streamFile(f, name.endsWith(".csv") ? "text/csv" : "application/octet-stream");
  f.close();
}

static void handleTime() {
  time_t epoch = (time_t)server.arg("epoch").toInt();
  if (epoch > 1700000000 && !clockIsSet()) {
    // tz: JavaScript getTimezoneOffset() (minutes, UTC - local)
    int tz = server.arg("tz").toInt();
    char tzs[16];
    snprintf(tzs, sizeof(tzs), "UTC%+d:%02d", tz / 60, abs(tz % 60));
    setenv("TZ", tzs, 1);
    tzset();
    timeval tv{epoch, 0};
    settimeofday(&tv, nullptr);
  }
  server.send(200, "text/plain", clockIsSet() ? "ok" : "no");
}

static void handleUpdateDone() {
  server.sendHeader("Connection", "close");
  server.send(200, "text/plain", updateResult);
  if (!Update.hasError() && updateResult.startsWith("OK")) {
    delay(500);
    ESP.restart();
  }
}

static void handleUpdateUpload() {
  HTTPUpload& up = server.upload();
  lastRequest = millis();
  if (up.status == UPLOAD_FILE_START) {
    updating = true;
    updateResult = "";
    if (!Update.begin(UPDATE_SIZE_UNKNOWN)) updateResult = String("ERROR begin: ") + Update.errorString();
  } else if (up.status == UPLOAD_FILE_WRITE) {
    if (!Update.hasError() && Update.write(up.buf, up.currentSize) != up.currentSize)
      updateResult = String("ERROR write: ") + Update.errorString();
  } else if (up.status == UPLOAD_FILE_END) {
    if (Update.end(true)) updateResult = "OK, " + String(up.totalSize) + " bytes. Restarting...";
    else updateResult = String("ERROR end: ") + Update.errorString();
    updating = false;
  } else if (up.status == UPLOAD_FILE_ABORTED) {
    Update.abort();
    updateResult = "ERROR aborted";
    updating = false;
  }
}

// start / stop
void webStart(const TripState* st, const char* fwVersion) {
  if (active) return;
  state = st;
  fw = fwVersion;
  crcInit();
  WiFi.mode(WIFI_AP);
  WiFi.softAP(WIFI_SSID, WIFI_PASS);
  dns.start(53, "*", WiFi.softAPIP());  // any address opens the page (captive portal)

  server.on("/", [] { lastRequest = millis(); server.send_P(200, "text/html", PAGE); });
  server.on("/summary.json", [] { lastRequest = millis(); server.send(200, "application/json", summaryJson()); });
  server.on("/package.zip", [] { lastRequest = millis(); handlePackage(); });
  server.on("/file", [] { lastRequest = millis(); handleFile(); });
  server.on("/time", [] { lastRequest = millis(); handleTime(); });
  server.on("/update", HTTP_POST, handleUpdateDone, handleUpdateUpload);
  // Connectivity checks of phones: answer "online", otherwise iOS/Android drop the network
  // (no internet) or show it in a mini browser that cannot download files.
  auto apple = [] { server.send(200, "text/html", "<HTML><HEAD><TITLE>Success</TITLE></HEAD><BODY>Success</BODY></HTML>"); };
  server.on("/hotspot-detect.html", apple);
  server.on("/library/test/success.html", apple);
  server.on("/generate_204", [] { server.send(204, "text/plain", ""); });
  server.on("/gen_204", [] { server.send(204, "text/plain", ""); });
  server.on("/connecttest.txt", [] { server.send(200, "text/plain", "Microsoft Connect Test"); });
  server.on("/ncsi.txt", [] { server.send(200, "text/plain", "Microsoft NCSI"); });
  server.onNotFound([] {
    server.sendHeader("Location", "http://192.168.4.1/");
    server.send(302, "text/plain", "");
  });
  server.begin();
  active = true;
  lastRequest = 0;
}

void webStop() {
  if (!active) return;
  server.stop();
  dns.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_OFF);
  active = false;
}

void webLoop() {
  if (!active) return;
  dns.processNextRequest();
  server.handleClient();
}
