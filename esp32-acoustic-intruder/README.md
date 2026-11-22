# ESP32 Acoustic Intruder

Adaptasi hardware paper ke ESP32-WROOM-32. Tidak membutuhkan Arduino Due atau ESP8266 tambahan.
Versi awal: pembacaan mikrofon DMA, kalibrasi noise, deteksi STA/LTA, LED, buzzer, log kejadian SD, dan integrasi Blynk opsional.
Belum merekam audio mentah ke SD dan belum mereplikasi analisis MATLAB / eksperimen paper.
Detektor mendeteksi perubahan aktivitas akustik, bukan mengidentifikasi orang atau memastikan adanya penyusup.

## File

- `esp32-acoustic-intruder.ino`: setup hardware, ADC continuous, task sampling, state sistem, SD, alarm, Blynk.
- `Config.h`: pin dan parameter deteksi.
- `Detector.h`: penghilangan bias DC, energi, window STA/LTA berurutan, kalibrasi histogram.
- `Secrets.example.h`: contoh konfigurasi cloud. Salin menjadi `Secrets.h` hanya jika memakai Blynk.
- `.gitignore`: mengabaikan token lokal dan hasil build.

## Wiring yang disepakati

| Komponen | Pin komponen | ESP32 |
|---|---|---|
| MAX9814 | VCC, GND, OUT, GAIN | 3V3, GND, D34, 3V3 |
| MAX9814 | A/R | Tidak dihubungkan |
| MicroSD | VCC | 5V; VIN hanya setelah terukur sekitar 5V saat USB terpasang |
| MicroSD | GND, SCK, MISO, MOSI, CS | GND, D18, D19, D23, D21 |
| LED hijau | Anoda (+) | D22 lewat resistor 330 ohm |
| LED merah | Anoda (+) | D17 lewat resistor 330 ohm |
| Kedua LED | Katoda (-) | GND |
| Modul buzzer aktif LOW | VCC, GND, I/O | 3V3, GND, D16 |

Semua ground disatukan. Satu resistor untuk setiap LED. Suplai SD 5V hanya untuk modul dengan regulator yang telah ditunjukkan, bukan kartu SD telanjang. Jangan hubungkan 5V ke GPIO ESP32.
Pin D34 / ADC1 memungkinkan sampling mikrofon bersamaan dengan Wi-Fi.

## Persiapan Arduino IDE

1. Pilih Boards Manager: **esp32 by Espressif Systems 3.3.11** (versi yang ditemukan terpasang di komputer ini).
2. Board: **ESP32 Dev Module**, bukan ESP32-S3/C3. Pilih port ESP32.
3. Buka `esp32-acoustic-intruder.ino` dari folder ini; file `.h` harus tetap berada di folder yang sama.
4. Untuk uji awal biarkan `ENABLE_BLYNK 0`. Tidak perlu library eksternal; SPI, SD, WiFi dan ADC tersedia pada core.
5. Siapkan kartu SD FAT32. Jika perlu format, cadangkan isi kartu dahulu; program tidak memformat kartu.
6. Upload. Bila berhenti di Connecting, tahan BOOT hingga proses penulisan mulai, kemudian lepaskan.
7. Serial Monitor **115200 baud**.

## Alur dan penggunaan

`BOOT -> SETTLING 1 s -> CALIBRATING 100 s -> READY/DISARMED -> ARMED -> alarm -> monitoring`

- Saat kalibrasi, ruangan harus mewakili noise normal, tanpa percakapan/tepukan pengujian. Hindari menutup/menyentuh mikrofon.
- LED hijau berkedip selama kalibrasi/fault; hijau mati saat READY tetapi disarmed; hijau menyala saat armed. Status fault harus dibaca di Serial.
- Tunggu `READY`, lalu kirim karakter **a** di Serial Monitor untuk mengaktifkan monitoring.
- **d**: disarm dan matikan alarm.
- **c**: disarm dan ulangi kalibrasi 100 detik.
- **t**: tes LED merah + buzzer 1.5 detik, hanya setelah READY; tidak membuat event intruder.
- Coba suara kunci, langkah, percakapan atau pintu. Catat deteksi dan false alarm sebenarnya; jangan menganggap hasil paper otomatis berlaku.
- Saat deteksi, LED merah dan buzzer aktif 1.5 detik. Detektor mengabaikan suara selama alarm + 2 detik untuk menghindari umpan balik; window kemudian diisi ulang.
- Jeda antar-event minimal 30 detik. Ada interval tanpa monitoring saat alarm dan pengisian ulang window; jangan mengklaim pemantauan tanpa jeda.
- Letakkan buzzer jauh dari mikrofon. Angka `clip` yang tinggi menandakan input mendekati batas ADC; cek wiring, suplai, gain dan lingkungan.
- `rawMin`, `rawMax`, `rawMean` menampilkan rentang dan rata-rata ADC per 20000 sampel yang tidak sedang diabaikan karena buzzer. Jika lebih dari 90% sampel mentok atau bacaan benar-benar konstan selama 3 interval berturut-turut, sistem masuk FAULT dan tidak menerima kalibrasi itu. Pemeriksaan ini tambahan diagnostik, bukan algoritma paper; tidak membuktikan mikrofon sehat jika lolos.
- Telemetri raw tetap berjalan pada FAULT sinyal. Setelah memperbaiki kabel dengan USB dicabut, nyalakan ulang dan ulangi kalibrasi. Jika hanya kondisi ruangan yang berubah, tekan c.
- Jika buffer ADC overflow, sistem disarm dan masuk FAULT. Tekan c untuk mengulang. Jika berulang, periksa beban task/board/versi core dan jangan memakai hasil deteksi sebagai data eksperimen valid.
- `lost` harus 0. Nilai di atas 0 berarti antrean komunikasi task kehilangan pesan; selidiki hambatan SD/jaringan sebelum pengambilan data.

## Parameter

- Paper: 14 kHz; implementasi ini **20 kHz**, menyesuaikan batas ADC continuous ESP32 klasik.
- STA 43 ms = 860 sampel; LTA 215 ms = 4300 sampel; step 3 ms = 60 sampel.
- LTA berada tepat sebelum STA; energi dihitung setelah bias DC mikrofon dihilangkan.
- Perlu 10 keputusan positif berturut-turut. Eta diperkirakan dari persentil 99.9% rasio noise (target false-positive per keputusan 0.001).
- Histogram 4096 bin pada rentang 0..32; ambang memakai tepi atas bin. Ini pendekatan kuantisasi, berbeda dari prosedur estimasi paper; kalibrasi gagal bila terlalu banyak data melampaui rentang.
- Target per keputusan bukan jaminan false-alarm per event. AGC MAX9814, perubahan ruangan dan bias ADC memengaruhi hasil; ulangi kalibrasi jika kondisi berubah.
- Sampling menggunakan DMA, bukan delay/analogRead di loop. Pembacaan berjalan pada task terpisah dari SD/Blynk. Laju aktual perlu diverifikasi pada perangkat.

## SD

`/events.csv` mencatat uptime sejak boot, jenis kejadian, state, armed, rasio dan eta.
Data boot berikutnya ditambahkan pada file yang sama; uptime kembali nol saat reset.
Bukan timestamp kalender, bukan WAV/audio mentah. Kegagalan SD dilaporkan; deteksi tetap berjalan tanpa log SD.

## Blynk (setelah uji offline)

1. Install library **Blynk** melalui Library Manager.
2. Buat template ESP32 dengan koneksi Wi-Fi dan satu device.
3. Salin `Secrets.example.h` menjadi `Secrets.h`, isi Template ID, Template Name, Auth Token, SSID dan password sendiri.
4. Set `ENABLE_BLYNK 1` di Config.h, lalu upload ulang. Gunakan Wi-Fi 2.4 GHz.
5. Buat datastream:

| Virtual pin | Jenis / rentang | Fungsi |
|---|---|---|
| V0 | Integer 0..1, switch | Arm/disarm |
| V1 | Integer 0..255, LED | READY (bukan indikator koneksi cloud) |
| V2 | Integer 0..255, LED | Alarm sedang aktif |
| V3 | Double 0..100 | Rasio STA/LTA |
| V4 | Double 0..32 | Eta hasil kalibrasi |

6. Buat event code **intruder_detected**, aktifkan notifikasi push dan penerimanya di Blynk.
7. Saat tersambung/reconnect, switch V0 mengikuti state board; tidak otomatis armed dari nilai lama cloud.

Notifikasi hanya dikirim jika Blynk terhubung saat event terjadi. Event offline tetap dicatat ke SD jika SD berfungsi, tetapi tidak dikirim ulang.
Blynk membatasi event per hari; cooldown 30 detik tidak menjamin tidak mencapai kuota. Gunakan mode offline saat banyak tes.
Kalibrasi dan alarm lokal tetap berfungsi tanpa Wi-Fi. Jangan membagikan Secrets.h.

## Validasi sebelum dipakai sebagai hasil tubes

Validasi lokal 14 November 2026: build offline (`ENABLE_BLYNK 0`) berhasil dengan
Arduino CLI, target `esp32:esp32:esp32`, core 3.3.11, termasuk pembaruan diagnostik ADC.
Flash 341318 byte (26%), global RAM 59856 byte (18%). Build Blynk belum diuji karena library dan konfigurasi
akun belum disiapkan. Belum di-upload atau diuji pada perangkat fisik.

- Compile offline dan compile Blynk setelah library/Secrets tersedia.
- Tes masing-masing LED dan buzzer dengan t setelah READY.
- Verifikasi SD OK dan baca events.csv setelah suplai dimatikan.
- Uji ruangan sepi dan contoh suara pada jarak yang dicatat; periksa clip, lost dan FAULT.
- Verifikasi arming/disarming dan notifikasi Blynk di HP.
- Tambahkan perekaman ADC mentah, analisis dataset dan evaluasi kuantitatif bila targetnya mereplikasi eksperimen paper.

## Referensi

- Paper lokal: `../Real-Time Detection of Intruders Using an Acoustic Sensor.pdf`, bagian 2.2, 2.3 dan 3.2.
- ADC DMA: https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-reference/peripherals/adc/adc_continuous.html
- SPI: https://docs.espressif.com/projects/arduino-esp32/en/latest/api/spi.html
- Blynk events: https://docs.blynk.io/en/getting-started/events-tutorial
