#include "dsp_yin.h"

#include <cmath>

namespace esphome {
namespace pitch_detector {
namespace dsp {

bool Yin::init(const YinConfig &config) {
  if (config.sample_rate < 4000.0f || config.min_frequency <= 0.0f || config.min_frequency >= config.max_frequency ||
      config.threshold <= 0.0f || config.threshold >= 1.0f)
    return false;
  sample_rate_ = config.sample_rate;
  min_frequency_ = config.min_frequency;
  max_frequency_ = config.max_frequency;
  threshold_ = config.threshold;
  if (sample_rate_ <= 8000.0f && max_frequency_ > YIN_MAX_FREQUENCY_8K)
    max_frequency_ = YIN_MAX_FREQUENCY_8K;
  if (max_frequency_ <= min_frequency_)
    return false;

  // Frame = 64 ms rounded up to a power of two (1024 @16 kHz, 512 @8 kHz); integration window W = N/2.
  size_t n = 64;
  while (static_cast<float>(n) < 0.064f * sample_rate_)
    n <<= 1;
  frame_size_ = n;
  window_ = n / 2;

  // tau range; +2 so the descent and the parabolic interpolation have a neighbour at the top end.
  tau_min_ = static_cast<size_t>(sample_rate_ / max_frequency_);
  if (tau_min_ < 2)
    tau_min_ = 2;
  tau_max_ = static_cast<size_t>(sample_rate_ / min_frequency_) + 2;
  if (tau_max_ > frame_size_ - window_)
    tau_max_ = frame_size_ - window_;  // x[j + tau] must stay inside the frame
  if (tau_max_ <= tau_min_ + 2)
    return false;
  d_.assign(tau_max_ + 1, 0.0f);
  return true;
}

YinResult Yin::process(const float *x) {
  YinResult res;
  const size_t w = window_;
  float *d = d_.data();

  // Difference function fused with the cumulative mean normalization.
  d[0] = 1.0f;
  float running = 0.0f;
  for (size_t tau = 1; tau <= tau_max_; tau++) {
    float sum = 0.0f;
    const float *a = x;
    const float *b = x + tau;
    for (size_t j = 0; j < w; j++) {
      float diff = a[j] - b[j];
      sum += diff * diff;
    }
    running += sum;
    d[tau] = running > 1e-12f ? sum * static_cast<float>(tau) / running : 1.0f;
  }

  // First dip below the threshold, then walk down to its local minimum.
  size_t best = 0;
  for (size_t tau = tau_min_; tau < tau_max_; tau++) {
    if (d[tau] < threshold_) {
      while (tau + 1 < tau_max_ && d[tau + 1] < d[tau])
        tau++;
      best = tau;
      break;
    }
  }
  if (best == 0)
    return res;

  // Parabolic interpolation around the minimum.
  float tau_f = static_cast<float>(best);
  float s0 = d[best - 1], s1 = d[best], s2 = d[best + 1];
  float denom = s0 - 2.0f * s1 + s2;
  if (denom > 1e-9f) {
    float shift = 0.5f * (s0 - s2) / denom;
    if (shift > -1.0f && shift < 1.0f)
      tau_f += shift;
  }
  float freq = sample_rate_ / tau_f;
  if (freq < min_frequency_ || freq > max_frequency_)
    return res;

  float conf = 1.0f - s1;
  res.voiced = true;
  res.frequency = freq;
  res.confidence = conf < 0.0f ? 0.0f : (conf > 1.0f ? 1.0f : conf);
  return res;
}

}  // namespace dsp
}  // namespace pitch_detector
}  // namespace esphome
