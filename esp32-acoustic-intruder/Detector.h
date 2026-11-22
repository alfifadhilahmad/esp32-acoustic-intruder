#pragma once
#include <math.h>
#include <stdint.h>
#include "Config.h"

// Dua window BERURUTAN, bukan LTA yang mencakup STA.
// DC mikrofon dihilangkan sebelum energi dihitung.
class Detector {
 public:
  void reset() {
    for (float &x : energy_) x = 0;
    pos_ = count_ = step_ = positive_ = 0;
    sta_ = lta_ = 0;
    dc_ = 0;
    dcReady_ = false;
  }
  bool push(uint16_t raw, float &ratio) {
    if (!dcReady_) { dc_ = raw; dcReady_ = true; }
    dc_ += 0.001f * (float(raw) - dc_);
    const float ac = float(raw) - dc_;
    const float e = ac * ac;
    // pos_: data tertua LTA. transfer: data tertua STA.
    const uint32_t transfer = (pos_ + LTA_SAMPLES) % TOTAL;
    const float moved = energy_[transfer];
    lta_ += double(moved) - energy_[pos_];
    sta_ += double(e) - moved;
    energy_[pos_] = e;
    pos_ = (pos_ + 1) % TOTAL;
    if (count_ < TOTAL) ++count_;
    if (++step_ < STEP_SAMPLES) return false;
    step_ = 0;
    if (count_ < TOTAL) return false;
    const double background = fmax(lta_ / LTA_SAMPLES, 1.0);
    ratio = float(fmax(sta_ / STA_SAMPLES, 0.0) / background);
    return true;
  }
  bool positive(float ratio, float threshold) {
    positive_ = ratio > threshold ? positive_ + 1 : 0;
    return positive_ >= POSITIVE_COUNT;
  }
 private:
  static constexpr uint32_t TOTAL = STA_SAMPLES + LTA_SAMPLES;
  float energy_[TOTAL] = {};
  double sta_ = 0, lta_ = 0;
  float dc_ = 0;
  uint32_t pos_ = 0, count_ = 0, step_ = 0, positive_ = 0;
  bool dcReady_ = false;
};

// Histogram rasio untuk estimasi persentil 99.9% noise latar.
// Ini estimasi kuantisasi, bukan jaminan false alarm ruangan sebenarnya.
class Calibration {
 public:
  void reset() {
    for (auto &x : bins_) x = 0;
    total_ = clipped_ = 0;
  }
  void add(float ratio) {
    uint32_t bin = ratio >= RANGE ? BINS - 1 : uint32_t(fmaxf(ratio, 0) * BINS / RANGE);
    if (ratio >= RANGE) ++clipped_;
    ++bins_[bin]; ++total_;
  }
  bool valid() const { return total_ > 0 && clipped_ <= total_ * FALSE_ALARM_TARGET; }
  float threshold() const {
    const uint32_t target = uint32_t(ceil(double(total_) * (1.0 - FALSE_ALARM_TARGET)));
    uint32_t sum = 0;
    for (uint32_t i = 0; i < BINS; ++i) {
      sum += bins_[i];
      if (sum >= target) return fmaxf(1.05f, (i + 1) * RANGE / BINS);
    }
    return RANGE;
  }
 private:
  static constexpr uint32_t BINS = 4096;
  static constexpr float RANGE = 32.0f;
  uint32_t bins_[BINS] = {}, total_ = 0, clipped_ = 0;
};
