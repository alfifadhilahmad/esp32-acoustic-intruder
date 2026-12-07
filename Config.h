#pragma once
#include <stdint.h>

// Label D34 di board = GPIO 34 di program.
constexpr uint8_t PIN_MIC = 34;
constexpr uint8_t PIN_SD_SCK = 18, PIN_SD_MISO = 19;
constexpr uint8_t PIN_SD_MOSI = 23, PIN_SD_CS = 21;
constexpr uint8_t PIN_LED_GREEN = 22, PIN_LED_RED = 17;
constexpr uint8_t PIN_BUZZER = 16; // Modul aktif LOW, VCC 3V3.
// Nada pembawa untuk uji buzzer: 2 kHz, terpisah dari irama 2 Hz.
constexpr uint32_t BUZZER_TONE_HZ = 2000;

// ESP32 klasik: ADC continuous memakai minimal 20 ksample/s.
// Adaptasi paper (14 kHz): durasi window dipertahankan.
constexpr uint32_t SAMPLE_HZ = 20000;
constexpr uint32_t STA_SAMPLES = 860;  // 0.043 s
constexpr uint32_t LTA_SAMPLES = 4300; // 0.215 s, sebelum window STA
constexpr uint32_t STEP_SAMPLES = 60;  // 0.003 s
constexpr uint32_t POSITIVE_COUNT = 10;
constexpr uint32_t CALIBRATION_SECONDS = 100;
constexpr float FALSE_ALARM_TARGET = 0.001f;
constexpr uint32_t ALARM_MS = 1500;
// Pola buzzer aktif LOW: 2 bunyi/detik, 250 ms ON + 250 ms OFF.
constexpr uint32_t BUZZER_PERIOD_MS = 500;
constexpr uint32_t BUZZER_ON_MS = 250;
constexpr uint32_t SETTLE_MS = 2000; // Abaikan suara buzzer dan gema.
constexpr uint32_t COOLDOWN_MS = 5000; // Minimal 5 detik antar-deteksi.

// Awali pengujian offline. Aktifkan setelah hardware lolos uji.
#define ENABLE_BLYNK 1
#if ENABLE_BLYNK
#include "Secrets.h"
#endif
