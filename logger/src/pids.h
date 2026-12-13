#pragma once
// Sorgu tablosu. Ham cevap her zaman kaydedilir; buradaki çözümleme sadece
// ekranda ve CSV'nin "value" sütununda kolaylık içindir. Formül yanlışsa
// kayıt yine de işe yarar: ham baytlardan yeniden hesaplanır.
//
// Kaynaklar: SAE J1979 (01 servisi), github.com/OBDb/Skoda-Karoq (22 servisi).
// 22 servisi adresleri bu araçta DOĞRULANMAMIŞ adaylardır; testin amacı bu.

#include <Arduino.h>

enum Decode : uint8_t {
  D_NONE,       // sadece ham
  D_A,          // A
  D_A_M40,      // A - 40
  D_A_PCT,      // A * 100 / 255
  D_RPM,        // (256A + B) / 4
  D_U16_100,    // (256A + B) / 100
  D_S16_100,    // signed(256A + B) / 100
  D_LAMBDA,     // (256A + B) * 2 / 65536  (0134 / 0144 eşdeğerlik oranı)
  D_U8,         // A (8 bit)
};

enum Group : uint8_t {
  G_FAST,       // her döngüde
  G_SLOW,       // ~5 sn'de bir
  G_PERIODIC,   // ~30 sn'de bir (sayaçlar: başlangıç/bitiş farkı için)
  G_ONCE,       // bağlantı başında bir kez
};

struct Pid {
  const char* cmd;     // ELM'e gönderilen istek (cevap sayısı eki olmadan)
  const char* name;    // CSV/ekran adı
  Decode dec;
  Group grp;
  // çalışma zamanı durumu
  uint32_t nextDue;
  uint8_t  fails;      // art arda başarısızlık (ECU canlıyken)
  bool     everOk;
  bool     disabled;
  float    value;
  bool     hasValue;
};

// Sıra önemli: FAST olanlar her döngüde bu sırayla sorulur.
static Pid PIDS[] = {
  // ---- hızlı grup: ekonomik sürüş için gereken her şey ----
  {"010D",   "speed_kmh",            D_A,       G_FAST},
  {"010C",   "rpm",                  D_RPM,     G_FAST},
  {"0110",   "maf_gs",               D_U16_100, G_FAST},
  {"0134",   "lambda_o2s1",          D_LAMBDA,  G_FAST},
  {"22111A", "uds_111A_fuel_flow",   D_S16_100, G_FAST},  // 1. aday, L/h
  {"2210A0", "uds_10A0_fuel_flow",   D_S16_100, G_FAST},  // 2. aday
  {"22204C", "uds_204C_fuel_rate",   D_U16_100, G_FAST},  // 3. aday
  {"221139", "uds_1139_inj_qty_mg",  D_S16_100, G_FAST},  // ort. püskürtme mg/strok
  // ---- yavaş grup ----
  {"0104",   "engine_load_pct",      D_A_PCT,   G_SLOW},
  {"0105",   "coolant_c",            D_A_M40,   G_SLOW},
  {"010B",   "map_kpa",              D_A,       G_SLOW},
  {"0111",   "throttle_pct",         D_A_PCT,   G_SLOW},
  {"0144",   "lambda_cmd",           D_LAMBDA,  G_SLOW},
  {"0149",   "pedal_d_pct",          D_A_PCT,   G_SLOW},
  {"015C",   "oil_c",                D_A_M40,   G_SLOW},
  {"015E",   "std_fuel_rate_lh",     D_NONE,    G_SLOW},  // VAG'de genelde yok; denemek bedava
  {"0146",   "ambient_c",            D_A_M40,   G_SLOW},
  {"ATRV",   "elm_voltage",          D_NONE,    G_SLOW},
  // ---- periyodik: sayaçlar (sürüş başı/sonu farkı = ECU'nun kendi yakıt hesabı) ----
  {"221AC1", "uds_1AC1_dpf_fuel_l",  D_U16_100, G_PERIODIC},
  {"22115A", "uds_115A_dpf_fuel_l",  D_S16_100, G_PERIODIC},
  {"221519", "uds_1519_cycle_fuel_l",D_U16_100, G_PERIODIC},
  {"22113F", "uds_113F_fuel_cons_l", D_U16_100, G_PERIODIC},
  {"22100C", "uds_100C_tank_l",      D_U16_100, G_PERIODIC},
  {"222206", "uds_2206_tank_l",      D_U8,      G_PERIODIC},
  {"2224FC", "uds_24FC_tank_l",      D_U16_100, G_PERIODIC},
  {"0131",   "dist_since_clr_km",    D_NONE,    G_PERIODIC},
  // ---- bir kez ----
  {"0902",   "vin_raw",              D_NONE,    G_ONCE},
  {"0100",   "pids_01_20",           D_NONE,    G_ONCE},
  {"0120",   "pids_21_40",           D_NONE,    G_ONCE},
  {"0140",   "pids_41_60",           D_NONE,    G_ONCE},
};
static const size_t PID_COUNT = sizeof(PIDS) / sizeof(PIDS[0]);

static const uint32_t SLOW_MS     = 5000;
static const uint32_t PERIODIC_MS = 30000;
