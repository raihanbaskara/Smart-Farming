/*
  Penyiram otomatis ESP32 + self-test (scanner) semua sensor
  - Pompa Mini 365 lewat L298N (ENA, IN1, IN2 -> OUT1/OUT2)
  - Soil moisture sensor (AO analog + DO digital)
  - DHT22 (suhu & kelembapan udara)
  - LCD I2C 16x2

  Library (Library Manager):
  - "DHT sensor library" by Adafruit (+ "Adafruit Unified Sensor")
  - "LiquidCrystal I2C" by Frank de Brabander

  Fitur self-test:
  - Otomatis jalan saat booting
  - Ketik 's' di Serial Monitor (115200) untuk menjalankan ulang kapan saja
  - Jika sensor tanah bermasalah, pompa DIKUNCI mati demi keamanan
*/

#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <DHT.h>
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include "web_assets.h"

// ======================================================
// CONFIGURATION
// ======================================================

// ---- Pins (MATCH WITH SCHEMATIC) ----
#define PIN_SOIL_AO  34   // ADC1, safe to use while WiFi is active
#define PIN_SOIL_DO  25   // Digital output from soil moisture sensor
#define PIN_DHT      4
#define PIN_ENA      26
#define PIN_IN1      18
#define PIN_IN2      19
#define PIN_SDA      21
#define PIN_SCL      22
#ifndef LED_BUILTIN
#define LED_BUILTIN  2    // Onboard blue LED on ESP32 DevKit
#endif
#define PIN_LED      LED_BUILTIN

#define DHTTYPE DHT22

// ---- WiFi & Direct ESP32 Web Server Config (No Node-RED) ----
const char* ssid        = "BASKARA";         // Laptop/Router Hotspot SSID
const char* password    = "12345678";        // Hotspot Password
const char* ap_ssid     = "SmartFarm-ESP32"; // Built-in ESP32 WiFi AP (IP: 192.168.4.1)
const char* ap_password = "12345678";        // ESP32 AP WiFi Password
const char* mdns_host   = "smartfarm";       // Accessible via http://smartfarm.local

WebServer server(80);

// ---- I2C LCD addresses to auto-detect ----
const uint8_t ALAMAT_LCD[] = {0x27, 0x3F};

// ---- Soil moisture sensor calibration ----
const int ADC_KERING = 3200;   // ADC value when sensor is in dry air
const int ADC_BASAH  = 1300;   // ADC value when sensor is submerged in water

// ---- Soil sensor validation limits ----
const int ADC_MIN_VALID    = 50;    // Below this is treated as short to GND / no power
const int ADC_MAKS_NOISE   = 500;   // Max-min spread above this means floating pin
const int ADC_MENTOK_ATAS  = 4090;  // Maxed out: disconnected AO wire or bone-dry sensor

// ---- Irrigation & thermal trigger logic (Dynamically adjustable via Web Dashboard) ----
int   batasNyala       = 40;      // Default: pump turns ON when soil < 40%
int   batasMati        = 60;      // Default: pump turns OFF when soil >= 60%
bool  tempTriggerAktif = true;    // true = auto-start pump when temperature >= batasSuhuNyala
float batasSuhuNyala   = 32.0f;   // Default: pump turns ON when temp >= 32.0 C
float batasSuhuMati    = 30.0f;   // Default hysteresis: considered cool again when <= 30.0 C
const unsigned long MAX_POMPA_MS  = 15000; // Safety runtime limit per activation
const unsigned long JEDA_MIN_MS   = 60000; // Minimum cooldown between soil waterings
const unsigned long INTERVAL_BACA = 2000;  // Read sensors every 2 seconds
const unsigned long INTERVAL_LED_MS = 100; // Fast onboard LED blink interval (100 ms)

// ---- Self-test ----
const bool TEST_POMPA_SAAT_BOOT = false;   // true = briefly run pump for 1s during self-test
const unsigned long DURASI_TEST_POMPA_MS = 1000;

// ======================================================
// GLOBAL VARIABLES
// ======================================================

LiquidCrystal_I2C *lcd = nullptr;   // Created after LCD I2C address is found
DHT dht(PIN_DHT, DHTTYPE);

struct StatusPerangkat {
  bool lcd   = false;
  bool dht   = false;
  bool tanah = false;
  bool pompa = false;   // No current feedback; only indicates self-test ran
};
StatusPerangkat status;

struct SampelTanah {
  int rata2;
  int minimum;
  int maksimum;
};

bool pompaNyala = false;
bool manualMode = false;   // true when pump is controlled manually from Web UI
String pompaPemicu = "IDLE"; // "IDLE" | "MANUAL" | "SOIL" | "TEMP"
bool suhuSudahTimeout = false;
bool pendingSelfTest = false;
bool ledNyala = false;
unsigned long waktuMulaiPompa     = 0;
unsigned long waktuSelesaiPompa   = 0;
unsigned long waktuBacaTerakhir   = 0;
unsigned long waktuLedTerakhir    = 0;

float lastSuhu   = 0.0f;
float lastLembap = 0.0f;
int   lastTanah  = 0;

// ======================================================
// LCD (safe to call even if LCD is absent)
// ======================================================

void lcdTulis(uint8_t baris, const char *teks) {
  if (!lcd) return;
  char buf[17];
  snprintf(buf, sizeof(buf), "%-16s", teks);   // Pad with spaces to clear leftover chars
  lcd->setCursor(0, baris);
  lcd->print(buf);
}

void lcdBersihkan() {
  if (lcd) lcd->clear();
}

// ======================================================
// WATER PUMP
// ======================================================

void pompaOn() {
  digitalWrite(PIN_IN1, HIGH);
  digitalWrite(PIN_IN2, LOW);
  digitalWrite(PIN_ENA, HIGH);
  pompaNyala = true;
  waktuMulaiPompa = millis();
}

void pompaOff() {
  digitalWrite(PIN_ENA, LOW);
  digitalWrite(PIN_IN1, LOW);
  digitalWrite(PIN_IN2, LOW);
  if (pompaNyala) waktuSelesaiPompa = millis();
  pompaNyala = false;
}

// ======================================================
// SOIL MOISTURE SENSOR
// ======================================================

SampelTanah bacaTanahMentah(int jumlah) {
  long total = 0;
  int mn = 4095, mx = 0;
  for (int i = 0; i < jumlah; i++) {
    int v = analogRead(PIN_SOIL_AO);
    total += v;
    if (v < mn) mn = v;
    if (v > mx) mx = v;
    delay(5);
  }
  return { (int)(total / jumlah), mn, mx };
}

int adcKePersen(int adc) {
  int persen = map(adc, ADC_KERING, ADC_BASAH, 0, 100);
  return constrain(persen, 0, 100);
}

// Return true if the ADC sample range looks valid
bool sampelTanahValid(const SampelTanah &s) {
  if (s.rata2 < ADC_MIN_VALID) return false;                 // Short to GND / no power
  if ((s.maksimum - s.minimum) > ADC_MAKS_NOISE) return false; // Floating pin
  return true;
}

// ======================================================
// PER-DEVICE SELF-TEST
// ======================================================

// Scan all I2C addresses, print to Serial, return matching LCD address (0 if none)
uint8_t scanI2C() {
  Serial.println("  Scan I2C...");
  uint8_t alamatLcd = 0;
  int jumlah = 0;

  for (uint8_t addr = 1; addr < 127; addr++) {
    Wire.beginTransmission(addr);
    if (Wire.endTransmission() == 0) {
      Serial.printf("    Perangkat ditemukan di 0x%02X\n", addr);
      jumlah++;
      for (uint8_t kandidat : ALAMAT_LCD) {
        if (addr == kandidat && alamatLcd == 0) alamatLcd = addr;
      }
    }
  }
  if (jumlah == 0) Serial.println("    Tidak ada perangkat I2C (cek SDA/SCL/VCC/GND)");
  return alamatLcd;
}

bool tesLCD() {
  Serial.println("[1/4] LCD I2C");
  uint8_t addr = scanI2C();

  if (addr == 0) {
    Serial.println("  HASIL: ERROR - LCD tidak terdeteksi di 0x27 / 0x3F");
    return false;
  }

  if (lcd) { delete lcd; lcd = nullptr; }
  lcd = new LiquidCrystal_I2C(addr, 16, 2);
  lcd->init();
  lcd->backlight();
  Serial.printf("  HASIL: OK (alamat 0x%02X)\n", addr);
  return true;
}

bool tesDHT() {
  Serial.println("[2/4] DHT22");
  for (int percobaan = 1; percobaan <= 3; percobaan++) {
    float t = dht.readTemperature();
    float h = dht.readHumidity();
    if (!isnan(t) && !isnan(h)) {
      Serial.printf("  HASIL: OK (suhu %.1f C, RH %.1f %%)\n", t, h);
      return true;
    }
    Serial.printf("  Percobaan %d gagal, ulangi...\n", percobaan);
    delay(2000);   // DHT22 requires at least ~2s between readings
  }
  Serial.println("  HASIL: ERROR - tidak ada data (cek kabel data, VCC, dan pull-up 10k)");
  return false;
}

bool tesSensorTanah() {
  Serial.println("[3/4] Soil moisture");
  SampelTanah s = bacaTanahMentah(20);
  int doLevel = digitalRead(PIN_SOIL_DO);

  Serial.printf("  AO: rata2=%d min=%d max=%d | DO=%d\n", s.rata2, s.minimum, s.maksimum, doLevel);

  if (s.rata2 < ADC_MIN_VALID) {
    Serial.println("  HASIL: ERROR - nilai ~0 (AO korslet ke GND / sensor tidak dapat VCC)");
    return false;
  }
  if ((s.maksimum - s.minimum) > ADC_MAKS_NOISE) {
    Serial.println("  HASIL: ERROR - nilai tidak stabil (kabel AO kemungkinan lepas / menggantung)");
    return false;
  }
  if (s.rata2 >= ADC_MENTOK_ATAS) {
    Serial.println("  HASIL: OK dengan PERINGATAN - nilai mentok atas (sensor kering total atau AO tidak tersambung)");
    return true;
  }
  Serial.printf("  HASIL: OK (kelembapan tanah %d %%)\n", adcKePersen(s.rata2));
  return true;
}

bool tesPompa() {
  Serial.println("[4/4] Pompa / driver L298N");
  if (!TEST_POMPA_SAAT_BOOT) {
    Serial.println("  HASIL: DILEWATI (TEST_POMPA_SAAT_BOOT = false)");
    return true;
  }
  Serial.println("  Pompa dinyalakan sebentar - dengarkan / lihat apakah berputar");
  pompaOn();
  delay(DURASI_TEST_POMPA_MS);
  pompaOff();
  Serial.println("  HASIL: TEST dijalankan (konfirmasi manual, tidak ada sensor arus)");
  return true;
}

// ======================================================
// MAIN SELF-TEST
// ======================================================

const char *teksStatus(bool ok) { return ok ? "OK" : "ERR"; }

void tampilkanHasilDiLCD() {
  char baris0[17], baris1[17];
  snprintf(baris0, sizeof(baris0), "LCD:%s DHT:%s", teksStatus(status.lcd), teksStatus(status.dht));
  snprintf(baris1, sizeof(baris1), "Tnh:%s Pmp:%s", teksStatus(status.tanah), TEST_POMPA_SAAT_BOOT ? teksStatus(status.pompa) : "--");
  lcdBersihkan();
  lcdTulis(0, baris0);
  lcdTulis(1, baris1);
}

void jalankanSelfTest() {
  pompaOff();   // Ensure pump stays off during self-test

  Serial.println();
  Serial.println("========== SELF-TEST SENSOR ==========");

  status.lcd = tesLCD();
  lcdTulis(0, "Self-test...");

  status.dht   = tesDHT();
  status.tanah = tesSensorTanah();
  status.pompa = tesPompa();

  Serial.println("-------------- RINGKASAN --------------");
  Serial.printf("  LCD I2C       : %s\n", teksStatus(status.lcd));
  Serial.printf("  DHT22         : %s\n", teksStatus(status.dht));
  Serial.printf("  Soil moisture : %s\n", teksStatus(status.tanah));
  Serial.printf("  Pompa/L298N   : %s\n", TEST_POMPA_SAAT_BOOT ? teksStatus(status.pompa) : "dilewati");
  if (!status.tanah) Serial.println("  ! Sensor tanah bermasalah: pompa dikunci MATI sampai lolos test");
  Serial.println("==========================================");
  Serial.println("Ketik 's' untuk ulangi self-test.");

  tampilkanHasilDiLCD();
  delay(3000);
  lcdBersihkan();
}

// ======================================================
// HTTP API & DASHBOARD HANDLERS (Direct via ESP32 WiFi)
// ======================================================

void sendCorsHeaders() {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.sendHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
  server.sendHeader("Access-Control-Allow-Headers", "Content-Type");
  server.sendHeader("Access-Control-Allow-Private-Network", "true");
}

void handleOptions() {
  sendCorsHeaders();
  server.send(204);
}

void handleRoot() {
  sendCorsHeaders();
  server.sendHeader("Content-Encoding", "gzip");
  server.sendHeader("Cache-Control", "no-cache");
  server.send_P(200, "text/html; charset=utf-8", (const char*)INDEX_HTML_GZ, INDEX_HTML_GZ_LEN);
}

void handleChartJs() {
  sendCorsHeaders();
  server.sendHeader("Content-Encoding", "gzip");
  server.sendHeader("Cache-Control", "public, max-age=86400");
  server.send_P(200, "application/javascript", (const char*)CHART_JS_GZ, CHART_JS_GZ_LEN);
}

void handleHeroJpg() {
  sendCorsHeaders();
  server.sendHeader("Cache-Control", "public, max-age=86400");
  server.send_P(200, "image/jpeg", (const char*)HERO_JPG, HERO_JPG_LEN);
}

void handleApiStatus() {
  sendCorsHeaders();
  String staIp = (WiFi.status() == WL_CONNECTED) ? WiFi.localIP().toString() : "Offline";
  String apIp  = WiFi.softAPIP().toString();
  long rssi    = (WiFi.status() == WL_CONNECTED) ? WiFi.RSSI() : 0;
  const char* trig = pompaNyala ? pompaPemicu.c_str() : "IDLE";

  char json[340];
  snprintf(json, sizeof(json),
           "{\"temp\":%.1f,\"humidity\":%.1f,\"soil\":%d,"
           "\"soil_ok\":%s,\"dht_ok\":%s,"
           "\"pump\":\"%s\",\"manual\":%s,\"trigger\":\"%s\","
           "\"th_on\":%d,\"th_off\":%d,"
           "\"temp_en\":%s,\"temp_on\":%.1f,\"temp_off\":%.1f,"
           "\"ip\":\"%s\",\"ap_ip\":\"%s\",\"rssi\":%ld}",
           status.dht ? lastSuhu : 0.0f,
           status.dht ? lastLembap : 0.0f,
           status.tanah ? lastTanah : 0,
           status.tanah ? "true" : "false",
           status.dht ? "true" : "false",
           pompaNyala ? "ON" : "OFF",
           manualMode ? "true" : "false",
           trig,
           batasNyala,
           batasMati,
           tempTriggerAktif ? "true" : "false",
           batasSuhuNyala,
           batasSuhuMati,
           staIp.c_str(),
           apIp.c_str(),
           rssi);
  server.send(200, "application/json", json);
}

void handleApiPump() {
  sendCorsHeaders();
  if (!server.hasArg("state")) {
    server.send(400, "application/json", "{\"ok\":false,\"error\":\"missing state\"}");
    return;
  }
  String state = server.arg("state");
  state.toUpperCase();

  if (state == "ON") {
    manualMode = true;
    suhuSudahTimeout = false;
    pompaPemicu = "MANUAL";
    pompaOn();
    Serial.println(">> WEB WIFI (MODE MANUAL): Pompa DINYALAKAN!");
  } else if (state == "OFF") {
    manualMode = false;
    suhuSudahTimeout = false;
    pompaPemicu = "IDLE";
    pompaOff();
    Serial.println(">> WEB WIFI (MODE OTOMATIS): Pompa DIMATIKAN!");
  } else {
    server.send(400, "application/json", "{\"ok\":false,\"error\":\"invalid state\"}");
    return;
  }

  char json[120];
  snprintf(json, sizeof(json), "{\"ok\":true,\"pump\":\"%s\",\"manual\":%s,\"trigger\":\"%s\"}",
           pompaNyala ? "ON" : "OFF",
           manualMode ? "true" : "false",
           pompaNyala ? pompaPemicu.c_str() : "IDLE");
  server.send(200, "application/json", json);
}

void handleApiThreshold() {
  sendCorsHeaders();
  bool hasSoil = server.hasArg("on") && server.hasArg("off");
  bool hasTemp = server.hasArg("temp_on") || server.hasArg("temp_off") || server.hasArg("temp_en");

  if (!hasSoil && !hasTemp) {
    server.send(400, "application/json", "{\"ok\":false,\"error\":\"missing threshold params\"}");
    return;
  }

  if (hasSoil) {
    int newOn  = server.arg("on").toInt();
    int newOff = server.arg("off").toInt();
    if (newOn >= 0 && newOn <= 100) batasNyala = newOn;
    if (newOff >= batasNyala && newOff <= 100) batasMati = newOff;
  }

  if (server.hasArg("temp_en")) {
    String en = server.arg("temp_en");
    en.toLowerCase();
    tempTriggerAktif = (en == "1" || en == "true" || en == "on");
  }

  if (server.hasArg("temp_on")) {
    float tOn = server.arg("temp_on").toFloat();
    if (tOn >= 20.0f && tOn <= 50.0f) {
      batasSuhuNyala = tOn;
    }
  }

  if (server.hasArg("temp_off")) {
    float tOff = server.arg("temp_off").toFloat();
    if (tOff >= 15.0f && tOff < batasSuhuNyala) {
      batasSuhuMati = tOff;
    }
  } else if (batasSuhuMati >= batasSuhuNyala) {
    batasSuhuMati = batasSuhuNyala - 2.0f;
  }

  // Reset cooldown & evaluate immediately without delay after Web threshold update
  suhuSudahTimeout = false;
  waktuSelesaiPompa = millis() - JEDA_MIN_MS;
  waktuBacaTerakhir = millis() - INTERVAL_BACA;

  if (!manualMode) {
    if (tempTriggerAktif && status.dht && lastSuhu >= batasSuhuNyala) {
      if (!pompaNyala) {
        pompaPemicu = "TEMP";
        pompaOn();
        Serial.printf(">> LANGSUNG ON (Set Web): %.1fC >= %.1fC!\n", lastSuhu, batasSuhuNyala);
      } else if (pompaPemicu == "SOIL") {
        pompaPemicu = "TEMP";
      }
    } else if (pompaNyala && pompaPemicu == "TEMP" && (!tempTriggerAktif || lastSuhu <= batasSuhuMati)) {
      pompaOff();
      pompaPemicu = "IDLE";
    }
  }

  Serial.printf(">> THRESHOLD DIPERBARUI: Tanah <%d%%/>=%d%% | Suhu >=%.1fC/<=%.1fC (%s)\n",
                batasNyala, batasMati, batasSuhuNyala, batasSuhuMati,
                tempTriggerAktif ? "AKTIF" : "NONAKTIF");

  char json[200];
  snprintf(json, sizeof(json),
           "{\"ok\":true,\"th_on\":%d,\"th_off\":%d,\"temp_en\":%s,\"temp_on\":%.1f,\"temp_off\":%.1f,\"pump\":\"%s\",\"trigger\":\"%s\"}",
           batasNyala, batasMati, tempTriggerAktif ? "true" : "false", batasSuhuNyala, batasSuhuMati,
           pompaNyala ? "ON" : "OFF", pompaNyala ? pompaPemicu.c_str() : "IDLE");
  server.send(200, "application/json", json);
}

void handleApiSelfTest() {
  sendCorsHeaders();
  pendingSelfTest = true;
  server.send(200, "application/json", "{\"ok\":true,\"message\":\"Self-test dimulai\"}");
}

// ======================================================
// SETUP & LOOP
// ======================================================

void setup_wifi() {
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(ap_ssid, ap_password);
  WiFi.setAutoReconnect(true);

  Serial.print("Menghubungkan ke WiFi: ");
  Serial.println(ssid);
  WiFi.begin(ssid, password);

  // Wait up to ~10s so startup never blocks if hotspot is offline
  int percobaan = 0;
  while (WiFi.status() != WL_CONNECTED && percobaan < 20) {
    delay(500);
    Serial.print(".");
    percobaan++;
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("WiFi Terhubung! Buka Web di: http://" + WiFi.localIP().toString());
    lcdTulis(0, "WiFi Terhubung!");
    lcdTulis(1, WiFi.localIP().toString().c_str());
  } else {
    Serial.println("Hotspot belum ditemukan, pakai WiFi AP ESP32!");
    lcdTulis(0, "AP:SmartFarm-ESP");
    lcdTulis(1, WiFi.softAPIP().toString().c_str());
  }

  Serial.print("WiFi AP ESP32 Aktif -> SSID: ");
  Serial.print(ap_ssid);
  Serial.print(" | IP: ");
  Serial.println(WiFi.softAPIP());

  if (MDNS.begin(mdns_host)) {
    Serial.printf("mDNS aktif: http://%s.local\n", mdns_host);
  }

  delay(2500);
  lcdBersihkan();
}

void setup_webserver() {
  server.on("/", HTTP_GET, handleRoot);
  server.on("/index.html", HTTP_GET, handleRoot);
  server.on("/chart.js", HTTP_GET, handleChartJs);
  server.on("/hero.jpg", HTTP_GET, handleHeroJpg);
  server.on("/api/status", HTTP_GET, handleApiStatus);
  server.on("/api/pump", HTTP_GET, handleApiPump);
  server.on("/api/threshold", HTTP_GET, handleApiThreshold);
  server.on("/api/selftest", HTTP_GET, handleApiSelfTest);

  server.on("/api/status", HTTP_OPTIONS, handleOptions);
  server.on("/api/pump", HTTP_OPTIONS, handleOptions);
  server.on("/api/threshold", HTTP_OPTIONS, handleOptions);
  server.on("/api/selftest", HTTP_OPTIONS, handleOptions);

  server.onNotFound([]() {
    if (server.method() == HTTP_OPTIONS) {
      handleOptions();
    } else {
      sendCorsHeaders();
      server.send(404, "application/json", "{\"error\":\"Not found\"}");
    }
  });

  server.begin();
  Serial.println("HTTP Web Server ESP32 aktif di port 80!");
}

void setup() {
  Serial.begin(115200);

  pinMode(PIN_ENA, OUTPUT);
  pinMode(PIN_IN1, OUTPUT);
  pinMode(PIN_IN2, OUTPUT);
  pinMode(PIN_SOIL_DO, INPUT);
  pinMode(PIN_LED, OUTPUT);
  digitalWrite(PIN_LED, LOW);
  pompaOff();
  waktuSelesaiPompa = millis() - JEDA_MIN_MS;   // Allow immediate watering on first boot

  analogReadResolution(12);   // 0 - 4095
  Wire.begin(PIN_SDA, PIN_SCL);
  dht.begin();
  delay(1500);                // Allow DHT22 sensor to stabilize

  jalankanSelfTest();

  setup_wifi();
  setup_webserver();
}

void loop() {
  // 1. Handle direct HTTP requests from Web Dashboard (no Node-RED)
  server.handleClient();

  // 2. Run self-test if requested from Web UI or Serial Monitor
  if (pendingSelfTest) {
    pendingSelfTest = false;
    jalankanSelfTest();
  }
  if (Serial.available()) {
    char c = Serial.read();
    if (c == 's' || c == 'S') jalankanSelfTest();
  }

  unsigned long now = millis();

  // 3. Fast onboard ESP32 LED blink (non-blocking millis)
  if (now - waktuLedTerakhir >= INTERVAL_LED_MS) {
    waktuLedTerakhir = now;
    ledNyala = !ledNyala;
    digitalWrite(PIN_LED, ledNyala ? HIGH : LOW);
  }

  // 4. Pump safety cap (max 15s continuous run to prevent overheating or flooding)
  if (pompaNyala && (now - waktuMulaiPompa >= MAX_POMPA_MS)) {
    if (pompaPemicu == "TEMP") suhuSudahTimeout = true;
    pompaOff();
    manualMode = false;
    pompaPemicu = "IDLE";
    Serial.println("Pompa dimatikan: batas waktu aman tercapai (timeout 15 detik)");
  }

  if (now - waktuBacaTerakhir < INTERVAL_BACA) return;
  waktuBacaTerakhir = now;

  // ---- Read sensors ----
  SampelTanah sampel = bacaTanahMentah(10);
  status.tanah = sampelTanahValid(sampel);
  int tanah = adcKePersen(sampel.rata2);

  float suhu   = dht.readTemperature();
  float lembap = dht.readHumidity();
  status.dht = !(isnan(suhu) || isnan(lembap));

  // Cache latest readings for instant /api/status responses
  if (status.tanah) lastTanah = tanah;
  if (status.dht) {
    lastSuhu   = suhu;
    lastLembap = lembap;
  }

  // Clear thermal timeout lock once temperature cools down or feature is disabled
  if (!tempTriggerAktif || (status.dht && suhu <= batasSuhuMati)) {
    suhuSudahTimeout = false;
  }

  // ---- Automatic pump control (Thermal trigger runs immediately, soil trigger uses 60s cooldown) ----
  if (!manualMode) {
    if (!pompaNyala) {
      if (tempTriggerAktif && status.dht && suhu >= batasSuhuNyala && !suhuSudahTimeout) {
        pompaPemicu = "TEMP";
        pompaOn();
        Serial.printf(">> AUTO ON (TANPA DELAY): Suhu %.1fC >= %.1fC!\n", suhu, batasSuhuNyala);
      } else if (status.tanah && tanah < batasNyala && (now - waktuSelesaiPompa >= JEDA_MIN_MS)) {
        pompaPemicu = "SOIL";
        pompaOn();
        Serial.println(">> AUTO ON: Tanah kering di bawah threshold!");
      }
    } else {
      if (pompaPemicu == "SOIL") {
        if (tempTriggerAktif && status.dht && suhu >= batasSuhuNyala && !suhuSudahTimeout) {
          pompaPemicu = "TEMP";
        } else if (!status.tanah || tanah >= batasMati) {
          pompaOff();
          pompaPemicu = "IDLE";
        }
      } else if (pompaPemicu == "TEMP") {
        if (!tempTriggerAktif || !status.dht || suhu <= batasSuhuMati) {
          pompaOff();
          pompaPemicu = "IDLE";
        }
      } else {
        pompaOff();
        pompaPemicu = "IDLE";
      }
    }
  }

  // ---- Serial output ----
  Serial.printf("Tanah: %s | Suhu: %.1fC | RH: %.1f%% | Pompa: %s (%s) | ThTnh: <%d%%/>=%d%% | ThSuhu: >=%.1fC\n",
                status.tanah ? String(tanah).c_str() : "ERR",
                status.dht ? suhu : -1.0f,
                status.dht ? lembap : -1.0f,
                pompaNyala ? "ON" : "OFF",
                pompaNyala ? pompaPemicu.c_str() : "IDLE",
                batasNyala, batasMati, batasSuhuNyala);

  // ---- LCD display ----
  char baris0[17], baris1[17];

  if (status.tanah) {
    snprintf(baris0, sizeof(baris0), "Tanah:%d%% %s", tanah, pompaNyala ? "P:ON" : "P:OFF");
  } else {
    snprintf(baris0, sizeof(baris0), "Tnh:ERR %s", pompaNyala ? "P:ON" : "P:OFF");
  }

  if (status.dht) {
    snprintf(baris1, sizeof(baris1), "%.1fC %.0f%%RH", suhu, lembap);
  } else {
    snprintf(baris1, sizeof(baris1), "DHT22 error");
  }

  lcdTulis(0, baris0);
  lcdTulis(1, baris1);
}
