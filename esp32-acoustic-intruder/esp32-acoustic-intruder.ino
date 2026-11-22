// Arduino IDE: ESP32 Dev Module, esp32 by Espressif Systems 3.3.11.
#include "Config.h"
#include <Arduino.h>
#include <SPI.h>
#include <SD.h>
#include <atomic>
#include "esp_adc/adc_continuous.h"
#include "soc/soc_caps.h"
#include "Detector.h"
#if ENABLE_BLYNK
#include <WiFi.h>
#include <BlynkSimpleEsp32.h>
#endif

enum RunState { SETTLING, CALIBRATING, READY, FAULT };
struct Message {
  uint8_t type;
  float ratio, threshold;
  uint32_t progress, clips, rawMin, rawMax, rawMean;
};
enum MessageType { TELEMETRY, CALIBRATED, DETECTED, ADC_FAILED };
QueueHandle_t messages;
adc_continuous_handle_t adcHandle = nullptr;
std::atomic<int> state{SETTLING};
std::atomic<bool> armed{false}, recalibrate{false};
std::atomic<uint32_t> muteUntil{0}, lostMessages{0};
std::atomic<float> eta{0};
std::atomic<uint32_t> diagnosticMin{0}, diagnosticMax{0}, diagnosticMean{0};
bool sdOK = false, alarmActive = false;
uint32_t alarmStarted = 0, lastReconnect = 0;
float latestRatio = 0;
const char *stateName(int s) {
  switch(s) {
    case SETTLING: return "SETTLING";
    case CALIBRATING: return "CALIBRATING";
    case READY: return "READY";
    default: return "FAULT";
  }
}
void sendMessage(uint8_t type, float ratio, uint32_t progress, uint32_t clips) {
  Message m{type, ratio, eta.load(), progress, clips,
            diagnosticMin.load(), diagnosticMax.load(), diagnosticMean.load()};
  if (xQueueSend(messages, &m, 0) != pdTRUE) ++lostMessages;
}
void logSD(const char *event, float ratio) {
  if (!sdOK) return;
  File f = SD.open("/events.csv", FILE_APPEND);
  if (!f) { sdOK = false; Serial.println("SD: gagal buka events.csv"); return; }
  const int currentState = state.load();
  const size_t written = f.printf("%lu,%s,%s,%d,%.4f,%.4f\n",
      (unsigned long)millis(), event, stateName(currentState), armed.load(), ratio, eta.load());
  f.close();
  if (!written) { sdOK = false; Serial.println("SD: gagal tulis"); }
}
void setArmed(bool enabled) {
  if (enabled && state.load() != READY) {
    Serial.println("Belum READY. Tunggu kalibrasi / tekan c jika FAULT.");
    return;
  }
  armed = enabled;
  if (!enabled) {
    digitalWrite(PIN_BUZZER, HIGH);
    digitalWrite(PIN_LED_RED, LOW);
    alarmActive = false;
  }
  Serial.println(enabled ? "ARMED: monitoring aktif" : "DISARMED");
  logSD(enabled ? "ARM" : "DISARM", latestRatio);
}
#if ENABLE_BLYNK
BLYNK_WRITE(V0) { setArmed(param.asInt() != 0); Blynk.virtualWrite(V0, armed.load()); }
BLYNK_CONNECTED() { Blynk.virtualWrite(V0, armed.load()); }
#endif

bool startADC() {
  adc_continuous_handle_cfg_t handleCfg = {};
  handleCfg.max_store_buf_size = 32768;
  handleCfg.conv_frame_size = 1024;
  if (adc_continuous_new_handle(&handleCfg, &adcHandle) != ESP_OK) return false;
  adc_digi_pattern_config_t pattern = {};
  pattern.atten = ADC_ATTEN_DB_12;
  pattern.channel = ADC_CHANNEL_6; // GPIO34 / ADC1_CH6
  pattern.unit = ADC_UNIT_1;
  pattern.bit_width = SOC_ADC_DIGI_MAX_BITWIDTH;
  adc_continuous_config_t cfg = {};
  cfg.sample_freq_hz = SAMPLE_HZ;
  cfg.conv_mode = ADC_CONV_SINGLE_UNIT_1;
  cfg.format = ADC_DIGI_OUTPUT_FORMAT_TYPE1;
  cfg.pattern_num = 1;
  cfg.adc_pattern = &pattern;
  return adc_continuous_config(adcHandle, &cfg) == ESP_OK &&
         adc_continuous_start(adcHandle) == ESP_OK;
}

void acquisitionTask(void *) {
  static Detector detector;
  static Calibration calibration;
  alignas(4) uint8_t buffer[1024];
  uint32_t samples = 0, telemetrySamples = 0, clips = 0;
  uint32_t rawMin = 4095, rawMax = 0, rawSum = 0, badSeconds = 0;
  uint32_t lastDetection = 0;
  float observedRatio = 0;
  bool hasDetected = false, wasMuted = false;
  detector.reset(); calibration.reset();
  for (;;) {
    if (recalibrate.exchange(false)) {
      // Drain stale data before starting a new background measurement.
      adc_continuous_stop(adcHandle);
      adc_continuous_flush_pool(adcHandle);
      if (adc_continuous_start(adcHandle) != ESP_OK) state = FAULT;
      else state = SETTLING;
      armed = false; samples = telemetrySamples = clips = 0;
      detector.reset(); calibration.reset();
      eta = 0; hasDetected = false; wasMuted = false;
      observedRatio = 0;
      rawMin = 4095; rawMax = rawSum = badSeconds = 0;
    }
    uint32_t bytes = 0;
    esp_err_t err = adc_continuous_read(adcHandle, buffer, sizeof(buffer), &bytes, 100);
    if (err == ESP_ERR_TIMEOUT) { vTaskDelay(1); continue; }
    if (err != ESP_OK) {
      if (state.exchange(FAULT) != FAULT) sendMessage(ADC_FAILED, 0, 0, 0);
      armed = false;
      vTaskDelay(pdMS_TO_TICKS(10)); continue;
    }
    for (uint32_t i = 0; i + SOC_ADC_DIGI_RESULT_BYTES <= bytes; i += SOC_ADC_DIGI_RESULT_BYTES) {
      auto *data = reinterpret_cast<adc_digi_output_data_t *>(&buffer[i]);
      if (data->type1.channel != ADC_CHANNEL_6) continue;
      const uint16_t raw = data->type1.data;
      const uint32_t now = millis();
      const bool muted = int32_t(muteUntil.load() - now) > 0;
      if (muted) { wasMuted = true; continue; }
      if (wasMuted) { detector.reset(); wasMuted = false; }
      // Diagnostics continue even in FAULT, so wiring changes are observable.
      if (raw <= 5 || raw >= 4090) ++clips;
      rawMin = raw < rawMin ? raw : rawMin;
      rawMax = raw > rawMax ? raw : rawMax;
      rawSum += raw;
      if (++telemetrySamples >= SAMPLE_HZ) {
        diagnosticMin = rawMin; diagnosticMax = rawMax;
        diagnosticMean = rawSum / SAMPLE_HZ;
        const bool invalidSignal = clips > SAMPLE_HZ * 9 / 10 || rawMin == rawMax;
        badSeconds = invalidSignal ? badSeconds + 1 : 0;
        if (badSeconds >= 3 && state.exchange(FAULT) != FAULT) {
          armed = false;
          sendMessage(ADC_FAILED, observedRatio, 0, clips);
        }
        sendMessage(TELEMETRY, observedRatio,
          state.load() == CALIBRATING ? samples / SAMPLE_HZ : 0, clips);
        telemetrySamples = clips = rawSum = rawMax = 0; rawMin = 4095;
      }
      if (state.load() == FAULT) continue;
      ++samples;
      float ratio = 0;
      const bool decision = detector.push(raw, ratio);
      if (decision) observedRatio = ratio;
      if (state.load() == SETTLING && samples >= SAMPLE_HZ) {
        state = CALIBRATING; samples = 0; detector.reset();
      } else if (state.load() == CALIBRATING) {
        if (decision) calibration.add(ratio);
        if (samples >= SAMPLE_HZ * CALIBRATION_SECONDS) {
          if (!calibration.valid()) {
            state = FAULT; sendMessage(ADC_FAILED, 0, 100, clips);
          } else {
            eta = calibration.threshold(); state = READY;
            detector.reset(); sendMessage(CALIBRATED, 0, 100, clips);
          }
        }
      } else if (state.load() == READY && decision) {
        const bool positive = detector.positive(armed.load() ? ratio : 0, eta.load());
        if (armed.load() && positive && (!hasDetected || uint32_t(now - lastDetection) >= COOLDOWN_MS)) {
          hasDetected = true; lastDetection = now;
          muteUntil = now + ALARM_MS + SETTLE_MS;
          sendMessage(DETECTED, ratio, 100, clips);
        }
      }
    }
    vTaskDelay(1);
  }
}

void beginAlarm() {
  alarmStarted = millis(); alarmActive = true;
  muteUntil = alarmStarted + ALARM_MS + SETTLE_MS;
  digitalWrite(PIN_LED_RED, HIGH);
  digitalWrite(PIN_BUZZER, LOW);
}
void setup() {
  // Set OFF before configuring output to reduce startup chirp.
  digitalWrite(PIN_BUZZER, HIGH); pinMode(PIN_BUZZER, OUTPUT);
  pinMode(PIN_LED_GREEN, OUTPUT); pinMode(PIN_LED_RED, OUTPUT);
  Serial.begin(115200);
  delay(300);
  Serial.println("\nESP32 Acoustic Intruder | a arm, d disarm, c calibrate, t test alarm");
  SPI.begin(PIN_SD_SCK, PIN_SD_MISO, PIN_SD_MOSI, PIN_SD_CS);
  sdOK = SD.begin(PIN_SD_CS, SPI, 4000000);
  Serial.println(sdOK ? "SD OK" : "SD GAGAL: sistem lanjut, pencatatan SD tidak tersedia");
  if (sdOK && !SD.exists("/events.csv")) {
    File f = SD.open("/events.csv", FILE_WRITE);
    if (f) { f.println("uptime_ms,event,state,armed,ratio,threshold"); f.close(); }
  }
  logSD("BOOT", 0);
  messages = xQueueCreate(32, sizeof(Message));
  if (!messages || !startADC()) {
    state = FAULT;
    Serial.println("ADC INIT GAGAL. Cek board/core, lalu reset.");
    return;
  }
  if (xTaskCreatePinnedToCore(acquisitionTask, "AcousticADC", 6144, nullptr, 2, nullptr, 1) != pdPASS) {
    state = FAULT; Serial.println("Gagal membuat task ADC"); return;
  }
#if ENABLE_BLYNK
  WiFi.mode(WIFI_STA); WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Blynk.config(BLYNK_AUTH_TOKEN);
#endif
  Serial.println("Diamkan ruangan selama settling 1 s + kalibrasi 100 s. Setelah READY, tekan a.");
}
void loop() {
  const uint32_t now = millis();
  if (Serial.available()) {
    switch (Serial.read()) {
      case 'a': setArmed(true); break;
      case 'd': setArmed(false); break;
      case 'c': setArmed(false); recalibrate = true; Serial.println("Kalibrasi ulang diminta"); break;
      case 't':
        if (state.load() == READY) beginAlarm();
        else Serial.println("Tunggu READY sebelum tes buzzer agar kalibrasi tidak tercemar.");
        break;
    }
  }
  if (alarmActive && uint32_t(now - alarmStarted) >= ALARM_MS) {
    digitalWrite(PIN_BUZZER, HIGH); digitalWrite(PIN_LED_RED, LOW); alarmActive = false;
  }
  if (state.load() == FAULT && alarmActive) {
    digitalWrite(PIN_BUZZER, HIGH); digitalWrite(PIN_LED_RED, LOW); alarmActive = false;
  }
  digitalWrite(PIN_LED_GREEN, state.load() == READY ? (armed.load() ? HIGH : LOW) : ((now / 300) % 2));
  Message m;
  while (messages && xQueueReceive(messages, &m, 0) == pdTRUE) {
    if (m.type == DETECTED) {
      if (!armed.load() || state.load() != READY) continue;
      beginAlarm();
      Serial.printf("EVENT: aktivitas akustik mencurigakan, ratio %.3f\n", m.ratio);
      logSD("DETECTED", m.ratio);
#if ENABLE_BLYNK
      if (Blynk.connected()) Blynk.logEvent("intruder_detected", "Aktivitas akustik mencurigakan terdeteksi");
      else Serial.println("Blynk offline: event tidak terkirim, tidak diantrikan ulang.");
#endif
    } else if (m.type == CALIBRATED) {
      Serial.printf("READY, eta=%.4f. Tekan a untuk monitoring.\n", m.threshold);
      logSD("CALIBRATED", 0);
    } else if (m.type == ADC_FAILED) {
      Serial.println("FAULT: sinyal mikrofon mentok/datar, ADC kehilangan data, atau kalibrasi tidak valid. Cek rawMin/rawMax, OUT->D34, VCC->3V3, GND. Sesudah diperbaiki tekan c.");
      logSD("FAULT", 0);
    } else {
      latestRatio = m.ratio;
      Serial.printf("%s arm=%d cal=%lu/%lu ratio=%.3f eta=%.3f clip=%lu rawMin=%lu rawMax=%lu rawMean=%lu lost=%lu\n",
          stateName(state.load()), armed.load(), (unsigned long)m.progress,
          (unsigned long)CALIBRATION_SECONDS, m.ratio, eta.load(),
          (unsigned long)m.clips, (unsigned long)m.rawMin, (unsigned long)m.rawMax,
          (unsigned long)m.rawMean, (unsigned long)lostMessages.load());
#if ENABLE_BLYNK
      if (Blynk.connected()) {
        Blynk.virtualWrite(V1, state.load() == READY ? 255 : 0);
        Blynk.virtualWrite(V2, alarmActive ? 255 : 0);
        Blynk.virtualWrite(V3, latestRatio); Blynk.virtualWrite(V4, eta.load());
      }
#endif
    }
  }
#if ENABLE_BLYNK
  if (WiFi.status() == WL_CONNECTED) {
    if (Blynk.connected()) Blynk.run();
    else if (uint32_t(now - lastReconnect) >= 10000) {
      lastReconnect = now; Blynk.connect(100);
    }
  }
#endif
  delay(1);
}
