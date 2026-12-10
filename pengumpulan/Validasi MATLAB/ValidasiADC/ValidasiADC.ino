#include <Arduino.h>
#include "esp_adc/adc_continuous.h"
#include "soc/soc_caps.h"
#include "Detector.h"

// Rekaman eksperimen sekali jalan. Komunikasi biner melalui USB Serial.
constexpr uint32_t UART_BAUD = 460800;
constexpr uint32_t TRIAL_SAMPLES = 10 * SAMPLE_HZ;
constexpr uint32_t TRIALS = 5;

adc_continuous_handle_t adc = nullptr;
Detector detector;
Calibration calibration;
alignas(4) uint8_t dmaFrame[1024];
uint16_t txSamples[256];
size_t txCount = 0;
uint32_t frameBytes = 0;
uint32_t frameOffset = 0;
volatile bool adcOverflow = false;
uint32_t captureHash = 2166136261u;

size_t writeCapture(const uint8_t *bytes, size_t length) {
  for (size_t i = 0; i < length; ++i) captureHash = (captureHash ^ bytes[i]) * 16777619u;
  return Serial.write(bytes, length);
}

bool IRAM_ATTR onAdcOverflow(adc_continuous_handle_t,
                            const adc_continuous_evt_data_t *, void *) {
  adcOverflow = true;
  return false;
}

bool startAdc() {
  adc_continuous_handle_cfg_t handle = {};
  handle.max_store_buf_size = 32768;
  handle.conv_frame_size = sizeof(dmaFrame);
  if (adc_continuous_new_handle(&handle, &adc) != ESP_OK) return false;
  adc_digi_pattern_config_t channel = {};
  channel.atten = ADC_ATTEN_DB_12;
  channel.channel = ADC_CHANNEL_6; // GPIO34 pada ESP32 klasik
  channel.unit = ADC_UNIT_1;
  channel.bit_width = SOC_ADC_DIGI_MAX_BITWIDTH;
  adc_continuous_config_t config = {};
  config.sample_freq_hz = SAMPLE_HZ;
  config.conv_mode = ADC_CONV_SINGLE_UNIT_1;
  config.format = ADC_DIGI_OUTPUT_FORMAT_TYPE1;
  config.pattern_num = 1;
  config.adc_pattern = &channel;
  adc_continuous_evt_cbs_t callbacks = {};
  callbacks.on_pool_ovf = onAdcOverflow;
  adcOverflow = false;
  return adc_continuous_config(adc, &config) == ESP_OK &&
         adc_continuous_register_event_callbacks(adc, &callbacks, nullptr) == ESP_OK &&
         adc_continuous_start(adc) == ESP_OK;
}

bool nextSample(uint16_t &raw) {
  for (;;) {
    if (adcOverflow) return false;
    if (frameOffset >= frameBytes) {
      frameOffset = 0;
      if (adc_continuous_read(adc, dmaFrame, sizeof(dmaFrame), &frameBytes, 1000) != ESP_OK ||
          frameBytes == 0 || frameBytes % SOC_ADC_DIGI_RESULT_BYTES != 0) return false;
    }
    const auto *data = reinterpret_cast<const adc_digi_output_data_t *>(dmaFrame + frameOffset);
    frameOffset += SOC_ADC_DIGI_RESULT_BYTES;
    if (data->type1.channel != ADC_CHANNEL_6) continue;
    raw = data->type1.data;
    return true;
  }
}

bool flushSamples() {
  const size_t bytes = txCount * sizeof(txSamples[0]);
  const size_t written = writeCapture(reinterpret_cast<const uint8_t *>(txSamples), bytes);
  txCount = 0;
  return written == bytes;
}

bool capture(uint32_t count, bool background, float threshold, uint32_t &first) {
  detector.reset();
  first = 0; // indeks sampel 1-based, 0 jika tidak ada deteksi
  uint32_t clips = 0;
  uint16_t minimum = 4095, maximum = 0;
  for (uint32_t i = 0; i < count; ++i) {
    uint16_t raw;
    if (!nextSample(raw)) return false;
    if (raw <= 5 || raw >= 4090) ++clips;
    if (raw < minimum) minimum = raw;
    if (raw > maximum) maximum = raw;
    if ((i + 1) % SAMPLE_HZ == 0) {
      if (maximum == minimum || clips > SAMPLE_HZ * 9 / 10) return false;
      clips = 0;
      minimum = 4095;
      maximum = 0;
    }
    float ratio;
    if (detector.push(raw, ratio)) {
      if (background) calibration.add(ratio);
      else if (detector.positive(ratio, threshold) && first == 0) first = i + 1;
    }
    txSamples[txCount++] = raw;
    if (txCount == sizeof(txSamples) / sizeof(txSamples[0]) && !flushSamples()) return false;
  }
  return flushSamples();
}

template<typename T>
void sendValue(T value) {
  writeCapture(reinterpret_cast<const uint8_t *>(&value), sizeof(value));
}

void setup() {
  digitalWrite(PIN_LED_GREEN, LOW);
  pinMode(PIN_LED_GREEN, OUTPUT);
  digitalWrite(PIN_LED_RED, LOW);
  pinMode(PIN_LED_RED, OUTPUT);
  digitalWrite(PIN_BUZZER, HIGH);
  pinMode(PIN_BUZZER, OUTPUT);
  Serial.setTxBufferSize(4096);
  Serial.begin(UART_BAUD);
}

void loop() {
  if (Serial.read() != 'r') {
    delay(10);
    return;
  }
  if (!startAdc()) {
    Serial.print("ADC_INIT_FAILED\n");
    if (adc) {
      adc_continuous_deinit(adc);
      adc = nullptr;
    }
    return;
  }
  frameBytes = frameOffset = txCount = 0;
  calibration.reset();
  bool ok = true;
  for (uint32_t i = 0; i < SAMPLE_HZ && ok; ++i) {
    uint16_t ignored;
    ok = nextSample(ignored);
  }
  if (ok) {
    Serial.print("ACOUSTIC3\n");
    captureHash = 2166136261u;
    uint32_t first;
    ok = capture(CALIBRATION_SECONDS * SAMPLE_HZ, true, 0, first) && calibration.valid();
    const float threshold = ok ? calibration.threshold() : NAN;
    if (isfinite(threshold)) sendValue(threshold);
    for (uint32_t trial = 0; trial < TRIALS && ok; ++trial) {
      ok = capture(TRIAL_SAMPLES, false, threshold, first);
      if (ok) sendValue(first);
    }
    if (ok && !adcOverflow) {
      Serial.write(reinterpret_cast<const uint8_t *>(&captureHash), sizeof(captureHash));
      Serial.print("DONE");
    }
  }
  adc_continuous_stop(adc);
  adc_continuous_deinit(adc);
  adc = nullptr;
}
