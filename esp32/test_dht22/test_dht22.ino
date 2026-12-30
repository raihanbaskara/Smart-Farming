/*
  Kode Test Sensor DHT22 untuk ESP32
  - Pin DATA DHT22 : GPIO 4 (sesuai wiring siram_otomatis)
  - Baud Rate      : 115200

  Library yang dibutuhkan (install via Library Manager Arduino IDE):
  - "DHT sensor library" by Adafruit
  - "Adafruit Unified Sensor" by Adafruit

  Catatan Wiring DHT22:
  - VCC  -> 3.3V (atau 5V jika pakai modul PCB 3-pin)
  - DATA -> GPIO 4 (jika sensor polos 4-pin tanpa PCB, pasang resistor pull-up 10k antara VCC dan DATA)
  - GND  -> GND
*/

#include <DHT.h>

#define PIN_DHT 4
#define DHTTYPE DHT22

const unsigned long INTERVAL_BACA_MS = 2000;  // DHT22 butuh jeda minimal ~2 detik antar pembacaan

DHT dht(PIN_DHT, DHTTYPE);
unsigned long waktuBacaTerakhir = 0;
unsigned long jumlahBaca = 0;

void setup() {
  Serial.begin(115200);
  delay(1000);

  Serial.println();
  Serial.println("========================================");
  Serial.println("       TEST SENSOR DHT22 (ESP32)        ");
  Serial.println("========================================");
  Serial.printf("Pin DATA : GPIO %d\n", PIN_DHT);
  Serial.println("Tipe     : DHT22");
  Serial.println("Menunggu sensor stabil (2 detik)...");

  dht.begin();
  waktuBacaTerakhir = millis();
}

void loop() {
  unsigned long now = millis();
  if (now - waktuBacaTerakhir < INTERVAL_BACA_MS) {
    return;
  }
  waktuBacaTerakhir = now;
  jumlahBaca++;

  float kelembapan = dht.readHumidity();
  float suhuC      = dht.readTemperature();
  float suhuF      = dht.readTemperature(true);

  if (isnan(kelembapan) || isnan(suhuC) || isnan(suhuF)) {
    Serial.printf("[#%lu] ERROR: Gagal membaca DHT22!\n", jumlahBaca);
    Serial.println("  Cek: 1) Kabel DATA di GPIO 4  2) VCC & GND  3) Pull-up 10k (jika sensor 4-pin polos)");
    return;
  }

  float heatIndexC = dht.computeHeatIndex(suhuC, kelembapan, false);

  Serial.printf("[#%lu] OK | Suhu: %.1f C (%.1f F) | Kelembapan: %.1f %% | Heat Index: %.1f C\n",
                jumlahBaca, suhuC, suhuF, kelembapan, heatIndexC);
}
