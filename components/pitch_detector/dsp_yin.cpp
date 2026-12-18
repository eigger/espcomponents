#include "dsp_yin.h"

#include <cmath>

namespace esphome {
namespace pitch_detector {
namespace dsp {

static constexpr float OCTAVE_MARGIN = 0.1f;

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
  raw_.assign(tau_max_ + 1, 0.0f);
  return true;
}

YinResult Yin::process(const float *x) {
  YinResult res;
  const size_t w = window_;
  // Difference function d(tau), kept raw for interpolation, and its cumulative mean normalization d'(tau).
  float *d = d_.data();
  float *raw = raw_.data();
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
    raw[tau] = sum;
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

  // Octave-up guard: in noise the true period can sit just above the threshold while its multiple dips below it.
  // If a clearly comparable dip exists near tau/2 or tau/3, the shorter lag is the real period.
  for (size_t div = 2; div <= 3; div++) {
    size_t c = best / div;
    if (c < tau_min_ + 1)
      break;
    size_t j = c - 1;
    for (size_t k = c; k <= c + 1; k++)
      if (d[k] < d[j])
        j = k;
    if (d[j] < threshold_ + OCTAVE_MARGIN && d[j] <= d[best] + OCTAVE_MARGIN) {
      best = j;
      break;
    }
  }

  // Interpolate the minimum with a least-squares parabola on the raw difference function over +-h lags
  // (h grows with tau, so low notes average out noise; h = 1 for tau < 24 is the plain 3-point fit).
  size_t h = best / 12;
  if (h < 1)
    h = 1;
  if (h > best - 1)
    h = best - 1;
  if (h > tau_max_ - best)
    h = tau_max_ - best;
  float tau_f = static_cast<float>(best);
  float n = static_cast<float>(2 * h + 1);
  float sk2 = 0.0f, sk4 = 0.0f, sy = 0.0f, sky = 0.0f, sk2y = 0.0f;
  const float y0 = raw[best];
  for (size_t i = 0; i <= 2 * h; i++) {
    float k = static_cast<float>(i) - static_cast<float>(h);
    float y = raw[best - h + i] - y0;
    float k2 = k * k;
    sk2 += k2;
    sk4 += k2 * k2;
    sy += y;
    sky += k * y;
    sk2y += k2 * y;
  }
  float det = n * sk4 - sk2 * sk2;
  float qa = det > 0.0f ? (n * sk2y - sk2 * sy) / det : 0.0f;
  if (qa > 1e-12f) {
    float shift = -(sky / sk2) / (2.0f * qa);
    if (shift > -static_cast<float>(h) && shift < static_cast<float>(h))
      tau_f += shift;
  }
  float freq = sample_rate_ / tau_f;
  if (freq < min_frequency_ || freq > max_frequency_)
    return res;

  float conf = 1.0f - d[best];
  res.voiced = true;
  res.frequency = freq;
  res.confidence = conf < 0.0f ? 0.0f : (conf > 1.0f ? 1.0f : conf);
  return res;
}

}  // namespace dsp
}  // namespace pitch_detector
}  // namespace esphome
