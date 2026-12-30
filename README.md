# Smart Farming IoT System (AI Greenhouse)

Sistem penyiraman tanaman otomatis berbasis **ESP32** dengan monitoring sensor **DHT22** (suhu & kelembaban udara), sensor **Soil Moisture** (kelembaban tanah), **LCD I2C 16x2**, dan kontrol aktuator **Pompa Air DC via Driver L298N** yang dilengkapi web dashboard responsif (Desktop & Mobile) langsung dari ESP32 tanpa perlu server eksternal.

---

## Desain Prototipe 3D Alat (Kelompok 3)

| Tampak Isometrik | Tampak Depan |
| :---: | :---: |
| ![Desain 3D Isometrik](docs/prototype_3d_isometric.jpg) | ![Desain 3D Tampak Depan](docs/prototype_3d_front.jpg) |

---

## Tampilan Web Dashboard (Versi Mobile)

| Layar Utama & Kontrol Pompa | Sensor & Grafik Tren | Pengaturan Ambang Batas Suhu |
| :---: | :---: | :---: |
| ![Mockup HP Utama](lampiran_ss/mockup_hp_1_utama.png) | ![Mockup HP Sensor dan Grafik](lampiran_ss/mockup_hp_2_sensor_grafik.png) | ![Mockup HP Threshold Suhu](lampiran_ss/mockup_hp_3_threshold_suhu.png) |

---

## Fitur Utama

- **Dual Mode Koneksi WiFi ESP32:** Mendukung koneksi WiFi STA + mDNS (`http://smartfarm.local`) sekaligus Access Point (`http://192.168.4.1`) dengan aset web offline terkompresi (`web_assets.h` dalam `PROGMEM`).
- **Otomatisasi Ganda (Tanah & Suhu):**
  - **Kelembaban Tanah:** Pompa menyala otomatis saat tanah kering (`< th_on`) dan mati saat cukup lembab (`>= th_off`).
  - **Pemicu Suhu Udara:** Opsional menyalakan pompa saat suhu udara melebihi ambang batas (`>= temp_on`) hingga kembali normal (`<= temp_off`).
- **Kontrol & Kalibrasi Real-Time dari Web:** Ubah batas bawah/atas tanah maupun suhu langsung dari web dashboard tanpa re-upload kode, dilengkapi batas keamanan *timeout* pompa 15 detik.
- **Self-Test Hardware Otomatis:** Saat booting (atau ketik `s` di Serial Monitor 115200), sistem memeriksa sensor tanah, DHT22, LCD I2C, dan driver L298N. Jika sensor tanah error, pompa otomatis dikunci mati demi keamanan.
- **UI Responsif Desktop & HP:** Menampilkan *Soil Hydration Index*, status pompa, telemetri node, kartu sensor 2×2, grafik tren kelembaban tanah (Chart.js), dan *floating bottom dock* pada layar HP.

---

## Konfigurasi Pin ESP32

| Komponen | Pin ESP32 | Keterangan |
| :--- | :--- | :--- |
| Soil Moisture (`AO`) | `GPIO 34` | Input analog ADC1 (aman saat WiFi aktif) |
| Soil Moisture (`DO`) | `GPIO 25` | Input digital komparator |
| DHT22 (`DATA`) | `GPIO 4` | Sensor suhu & kelembaban udara |
| L298N (`ENA`, `IN1`, `IN2`) | `GPIO 26`, `18`, `19` | Driver motor pompa air |
| LCD I2C 16x2 (`SDA`, `SCL`) | `GPIO 21`, `22` | Tampilan status lokal |
| LED Indikator | `GPIO 2` (`LED_BUILTIN`) | Indikator status WiFi / sistem |

---

## Struktur Folder

```text
Smart-Farming/
├── esp32/
│   ├── siram_otomatis/
│   │   ├── siram_otomatis.ino   # Firmware utama ESP32 (WiFi, WebServer, mDNS, sensor & pompa)
│   │   └── web_assets.h         # Aset web terkompresi (gzip PROGMEM) untuk mode offline AP
│   └── test_dht22/
│       └── test_dht22.ino       # Sketch uji coba sensor DHT22
├── web/
│   ├── index.html               # Web Dashboard responsif (Tailwind CSS + Chart.js)
│   └── hero.jpg                 # Gambar latar kartu Soil Hydration Index
├── nodered/
│   └── flow_smart_farm.json     # Flow opsional untuk integrasi Node-RED / MQTT
├── docs/
│   ├── prototype_3d_isometric.jpg
│   └── prototype_3d_front.jpg
├── lampiran_ss/                 # Screenshot kode modular, tampilan HP, dan mockup iPhone
└── README.md
```
